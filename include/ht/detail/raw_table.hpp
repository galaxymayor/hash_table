#pragma once
// RawTable: the SwissTable-style engine under FlatSet and FlatMap. Internal header: the public classes forward to it
// and carry the documentation. See docs/SPEC.md section 5 for the design.
//
// Layout of one allocation:  [ control bytes: capacity + Width ][ padding ][ slots: capacity * sizeof(Slot) ]
//   capacity = 2^k - 1 (>= Width - 1) is the number of slots. control[capacity] is SENTINEL; control[capacity + 1 + i]
//   mirrors control[i] for i < Width - 1, so a group load at any position 0..capacity never wraps. Positions are taken
//   modulo 2^k = capacity + 1, which makes the sentinel position an extra slot that is never full.
// An empty table owns no memory: its control pointer is a static group {SENTINEL, EMPTY...} and its slot pointer is
// null, so lookups need no special case.

#include "ht/concepts.hpp"
#include "ht/detail/config.hpp"
#include "ht/detail/group.hpp"
#include "ht/load_policy.hpp"
#include "ht/probe.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace ht::detail {

// Policy requirements (see FlatSet / FlatMap for the two implementations):
//   key_type, value_type, slot_type, reference (iterator reference), const_reference;
//   static const key_type& key(const slot_type*);  static reference element(slot_type*);
//   static const_reference element(const slot_type*);
//   static void construct(A&, slot_type*, Args&&...);  destroy(A&, slot_type*);
//   static void transfer(A&, slot_type* to, slot_type* from);      // move-construct `to`, destroy `from`
//   static void copy_construct(A&, slot_type* to, const slot_type* from);
//   static constexpr bool nothrow_transfer;   // transfer cannot throw (otherwise rehash copies, keeping the old table)
//   static constexpr bool trivially_destructible;  // destroying elements is a no-op
template <class Policy, class Hash, class KeyEq, class Alloc, class Probe, class Width, class Load>
class RawTable {
public:
    using key_type = typename Policy::key_type;
    using value_type = typename Policy::value_type;
    using slot_type = typename Policy::slot_type;
    using allocator_type = Alloc;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using hasher = Hash;
    using key_equal = KeyEq;

    static constexpr std::size_t kWidth = Width::value;
    static_assert(ProbeStrategy<Probe, kWidth>, "Probe must be a probing strategy");
    static constexpr std::size_t kNpos = static_cast<std::size_t>(-1);

private:
    using G = Group<kWidth, resolve_backend_t<typename Width::backend_type>>;
    using Sequence = typename Probe::template Sequence<kWidth>;
    using AllocTraits = std::allocator_traits<Alloc>;

    static constexpr std::size_t kBlockAlign = std::max<std::size_t>(alignof(slot_type), 16);
    struct alignas(kBlockAlign) Block {
        unsigned char bytes[kBlockAlign];
    };
    using BlockAlloc = typename AllocTraits::template rebind_alloc<Block>;
    using BlockTraits = std::allocator_traits<BlockAlloc>;
    static_assert(std::is_pointer_v<typename BlockTraits::pointer>, "allocators with fancy pointers are not supported");

public:
    // Forward iterator over the full slots.
    template <bool IsConst>
    class Iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = typename RawTable::value_type;
        using difference_type = std::ptrdiff_t;
        using reference = std::conditional_t<IsConst, typename Policy::const_reference, typename Policy::reference>;
        using pointer = std::add_pointer_t<std::remove_reference_t<reference>>;

        Iterator() = default;
        template <bool OtherConst>
            requires(IsConst && !OtherConst)
        Iterator(const Iterator<OtherConst>& other) noexcept : control_(other.control_), slot_(other.slot_) {}

        reference operator*() const noexcept { return Policy::element(slot_); }
        pointer operator->() const noexcept { return std::addressof(**this); }
        Iterator& operator++() noexcept {
            ++control_;
            ++slot_;
            skip_unoccupied();
            return *this;
        }
        Iterator operator++(int) noexcept {
            Iterator copy = *this;
            ++*this;
            return copy;
        }
        friend bool operator==(const Iterator& a, const Iterator& b) noexcept { return a.control_ == b.control_; }

    private:
        friend class RawTable;
        template <bool>
        friend class Iterator;
        Iterator(const std::int8_t* control, slot_type* slot) noexcept : control_(control), slot_(slot) {}

        // Advances to the next full slot, or to the sentinel (the end).
        void skip_unoccupied() noexcept {
            if (detail::is_full(*control_)) { return; }  // common case: the next slot is occupied
            while (true) {
                const unsigned skipped = static_cast<unsigned>(std::countr_one(G::match_empty_or_deleted(control_).bits()));
                control_ += skipped;
                slot_ += skipped;
                if (skipped < kWidth) { return; }
            }
        }

        const std::int8_t* control_ = nullptr;
        slot_type* slot_ = nullptr;
    };
    using iterator = Iterator<false>;
    using const_iterator = Iterator<true>;

    RawTable() = default;

    explicit RawTable(std::size_t min_elements, const Hash& hash, const KeyEq& equal, const Alloc& alloc)
        : hash_(hash), equal_(equal), alloc_(alloc) {
        if (min_elements > 0) { reserve(min_elements); }
    }

    RawTable(const RawTable& other) : RawTable(other, AllocTraits::select_on_container_copy_construction(other.alloc_)) {}

    RawTable(const RawTable& other, const Alloc& alloc) : hash_(other.hash_), equal_(other.equal_), alloc_(alloc) {
        copy_from(other);
    }

    RawTable(RawTable&& other) noexcept(std::is_nothrow_move_constructible_v<Hash> &&
                                         std::is_nothrow_move_constructible_v<KeyEq> &&
                                         std::is_nothrow_move_constructible_v<Alloc>)
        : hash_(std::move(other.hash_)), equal_(std::move(other.equal_)), alloc_(std::move(other.alloc_)) {
        steal(other);
    }

    RawTable(RawTable&& other, const Alloc& alloc)
        : hash_(std::move(other.hash_)), equal_(std::move(other.equal_)), alloc_(alloc) {
        if (AllocTraits::is_always_equal::value || alloc_ == other.alloc_) {
            steal(other);
        } else {
            move_elements_from(other);
        }
    }

    RawTable& operator=(const RawTable& other) {
        if (this == &other) { return *this; }
        if constexpr (AllocTraits::propagate_on_container_copy_assignment::value) {
            RawTable copy(other, other.alloc_);
            swap_all(copy);
        } else {
            RawTable copy(other, alloc_);
            swap_all(copy);
        }
        return *this;
    }

    RawTable& operator=(RawTable&& other) noexcept(AllocTraits::propagate_on_container_move_assignment::value ||
                                                   AllocTraits::is_always_equal::value) {
        if (this == &other) { return *this; }
        if constexpr (AllocTraits::propagate_on_container_move_assignment::value) {
            release();
            alloc_ = std::move(other.alloc_);
            hash_ = std::move(other.hash_);
            equal_ = std::move(other.equal_);
            steal(other);
        } else if (AllocTraits::is_always_equal::value || alloc_ == other.alloc_) {
            release();
            hash_ = std::move(other.hash_);
            equal_ = std::move(other.equal_);
            steal(other);
        } else {
            clear();
            hash_ = std::move(other.hash_);
            equal_ = std::move(other.equal_);
            move_elements_from(other);
        }
        return *this;
    }

    ~RawTable() { release(); }

    // --- observers -------------------------------------------------------------------------------------------------
    allocator_type get_allocator() const noexcept { return alloc_; }
    hasher hash_function() const { return hash_; }
    key_equal key_eq() const { return equal_; }
    bool empty() const noexcept { return size_ == 0; }
    std::size_t size() const noexcept { return size_; }
    // Elements the table can hold before it next rehashes (live elements plus the room left).
    std::size_t capacity() const noexcept { return size_ + growth_left_; }
    std::size_t slot_count() const noexcept { return capacity_; }
    std::size_t max_size() const noexcept {
        return std::min<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max() / sizeof(slot_type), kMaxCapacity);
    }
    static constexpr double max_load_factor() noexcept {
        return static_cast<double>(Load::max_size(1023)) / 1023.0;
    }
    double load_factor() const noexcept {
        return capacity_ == 0 ? 0.0 : static_cast<double>(size_) / static_cast<double>(capacity_);
    }

    // --- iteration -------------------------------------------------------------------------------------------------
    iterator begin() noexcept {
        iterator it(ctrl_, slots_);
        it.skip_unoccupied();
        return it;
    }
    const_iterator begin() const noexcept {
        const_iterator it(ctrl_, slots_);
        it.skip_unoccupied();
        return it;
    }
    iterator end() noexcept { return iterator(ctrl_ + capacity_, slots_ + capacity_); }
    const_iterator end() const noexcept { return const_iterator(ctrl_ + capacity_, slots_ + capacity_); }

    // --- lookup ----------------------------------------------------------------------------------------------------
    template <class K>
    std::size_t hash_of(const K& key) const {
        return static_cast<std::size_t>(hash_(key));
    }

    // Index of the slot holding `key`, or kNpos.
    template <class K>
    std::size_t find_index(const K& key, std::size_t hash) const {
        const std::int8_t h2v = h2(hash);
        Sequence sequence(h1(hash), capacity_);
        // The slots are a separate array from the control bytes: start fetching the slot line for the first probe
        // position now, so that its cache miss overlaps with the control-byte miss.
        HT_PREFETCH(slots_ + sequence.offset());
        while (true) {
            const std::int8_t* group = ctrl_ + sequence.offset();
            for (unsigned i : G::match(group, h2v)) {
                const std::size_t index = (sequence.offset() + i) & capacity_;
                if (HT_LIKELY(equal_(key, Policy::key(slots_ + index)))) { return index; }
            }
            if (HT_LIKELY(G::match_empty(group))) { return kNpos; }
            sequence.next();
        }
    }

    iterator iterator_at(std::size_t index) noexcept {
        return index == kNpos ? end() : iterator(ctrl_ + index, slots_ + index);
    }
    const_iterator iterator_at(std::size_t index) const noexcept {
        return index == kNpos ? end() : const_iterator(ctrl_ + index, slots_ + index);
    }
    std::size_t index_of(const_iterator it) const noexcept { return static_cast<std::size_t>(it.control_ - ctrl_); }

    slot_type* slot_at(std::size_t index) noexcept { return slots_ + index; }
    const slot_type* slot_at(std::size_t index) const noexcept { return slots_ + index; }

    // --- insertion -------------------------------------------------------------------------------------------------
    // Finds `key`, or inserts an element built by `construct(allocator&, slot_type*)` (which must construct an element
    // whose key equals `key`). Returns the slot index and whether it was inserted. If `construct` throws the table is unchanged
    // (apart from a possible rehash).
    template <class K, class Construct>
    std::pair<std::size_t, bool> find_or_insert(const K& key, Construct&& construct) {
        const std::size_t hash = hash_of(key);
        const std::int8_t h2v = h2(hash);
        std::size_t target = kNpos;
        Sequence sequence(h1(hash), capacity_);
        while (true) {
            const std::int8_t* group = ctrl_ + sequence.offset();
            for (unsigned i : G::match(group, h2v)) {
                const std::size_t index = (sequence.offset() + i) & capacity_;
                if (HT_LIKELY(equal_(key, Policy::key(slots_ + index)))) { return {index, false}; }
            }
            if (target == kNpos) {
                if (const BitMask free_slots = G::match_empty_or_deleted(group)) {
                    target = (sequence.offset() + free_slots.lowest()) & capacity_;
                }
            }
            if (HT_LIKELY(G::match_empty(group))) { break; }
            sequence.next();
        }
        if (HT_UNLIKELY(growth_left_ == 0 && ctrl_[target] != kDeleted)) {
            make_room();
            target = find_first_non_full(hash);
        }
        construct(alloc_, slots_ + target);
        commit_insert(target, h2v);
        return {target, true};
    }

    // --- erasure ---------------------------------------------------------------------------------------------------
    // Destroys the element in slot `index` and marks the slot EMPTY if no probe sequence can have passed through it,
    // otherwise DELETED (a tombstone).
    void erase_at(std::size_t index) {
        Policy::destroy(alloc_, slots_ + index);
        --size_;
        const std::size_t before = (index - kWidth) & capacity_;
        const BitMask empty_before = G::match_empty(ctrl_ + before);
        const BitMask empty_after = G::match_empty(ctrl_ + index);
        const bool never_full = empty_before && empty_after &&
                                empty_after.trailing_zeros(kWidth) + empty_before.leading_zeros(kWidth) < kWidth;
        set_ctrl(index, never_full ? kEmpty : kDeleted);
        growth_left_ += never_full ? 1 : 0;
    }

    iterator erase(const_iterator position) {
        iterator next(position.control_, slots_ + (position.control_ - ctrl_));
        ++next;
        erase_at(index_of(position));
        return next;
    }

    void clear() noexcept {
        if (capacity_ == 0) { return; }
        destroy_elements();
        std::memset(ctrl_, static_cast<unsigned char>(kEmpty), capacity_ + kWidth);
        ctrl_[capacity_] = kSentinel;
        size_ = 0;
        growth_left_ = Load::max_size(capacity_);
    }

    // --- capacity --------------------------------------------------------------------------------------------------
    // Makes room for `count` elements in total without a further rehash.
    void reserve(std::size_t count) {
        if (count > size_ + growth_left_) { resize(capacity_for(count)); }
    }

    // Reduces the slot count to the smallest that holds the current elements.
    void shrink_to_fit() {
        if (size_ == 0) {
            release();
            return;
        }
        const std::size_t wanted = capacity_for(size_);
        if (wanted < capacity_) { resize(wanted); }
    }

    void swap(RawTable& other) noexcept(AllocTraits::propagate_on_container_swap::value ||
                                        AllocTraits::is_always_equal::value) {
        using std::swap;
        if constexpr (AllocTraits::propagate_on_container_swap::value) {
            swap(alloc_, other.alloc_);
        } else {
            HT_ASSERT(AllocTraits::is_always_equal::value || alloc_ == other.alloc_);
        }
        swap(hash_, other.hash_);
        swap(equal_, other.equal_);
        swap(ctrl_, other.ctrl_);
        swap(slots_, other.slots_);
        swap(size_, other.size_);
        swap(capacity_, other.capacity_);
        swap(growth_left_, other.growth_left_);
    }

private:
    static constexpr std::size_t kMinCapacity = kWidth - 1;
    static constexpr std::size_t kMaxCapacity = std::numeric_limits<std::size_t>::max() / 4;

    static constexpr std::size_t h1(std::size_t hash) noexcept { return hash >> 7; }
    static constexpr std::int8_t h2(std::size_t hash) noexcept { return static_cast<std::int8_t>(hash & 0x7f); }

    // The control bytes of a table with no slots: {SENTINEL, EMPTY, EMPTY, ...}. Never written.
    static std::int8_t* empty_ctrl() noexcept {
        return const_cast<std::int8_t*>(detail::kEmptyGroup.data());
    }

    // The smallest capacity (2^k - 1) of at least kMinCapacity that holds `count` elements.
    static std::size_t capacity_for(std::size_t count) {
        std::size_t capacity = kMinCapacity;
        while (Load::max_size(capacity) < count) {
            if (capacity > kMaxCapacity) { throw std::length_error("ht: table too large"); }
            capacity = capacity * 2 + 1;
        }
        return capacity;
    }

    // Sets control byte `index` and the mirror of it in the cloned tail.
    void set_ctrl(std::size_t index, std::int8_t value) noexcept {
        ctrl_[index] = value;
        ctrl_[((index - (kWidth - 1)) & capacity_) + ((kWidth - 1) & capacity_)] = value;
    }

    // The first EMPTY or DELETED slot on the probe sequence of `hash`. Requires a table with room.
    std::size_t find_first_non_full(std::size_t hash) const noexcept {
        Sequence sequence(h1(hash), capacity_);
        while (true) {
            if (const BitMask free_slots = G::match_empty_or_deleted(ctrl_ + sequence.offset())) {
                return (sequence.offset() + free_slots.lowest()) & capacity_;
            }
            sequence.next();
        }
    }

    void commit_insert(std::size_t index, std::int8_t h2value) noexcept {
        growth_left_ -= ctrl_[index] == kEmpty ? 1 : 0;
        set_ctrl(index, h2value);
        ++size_;
    }

    // Called when the table has no room for another EMPTY slot to be used: grow, or purge tombstones in place.
    void make_room() {
        if (capacity_ == 0) {
            resize(kMinCapacity);
        } else if (capacity_ > kWidth && Load::prefer_in_place(capacity_, size_)) {
            purge_tombstones();
        } else {
            if (capacity_ > kMaxCapacity) { throw std::length_error("ht: table too large"); }
            resize(capacity_ * 2 + 1);
        }
    }

    void allocate_arrays(std::size_t capacity, std::int8_t*& ctrl, slot_type*& slots) {
        const std::size_t slot_offset = (capacity + kWidth + alignof(slot_type) - 1) / alignof(slot_type) * alignof(slot_type);
        if (capacity > (std::numeric_limits<std::size_t>::max() - slot_offset - kBlockAlign) / sizeof(slot_type)) {
            throw std::length_error("ht: table too large");
        }
        const std::size_t total = slot_offset + capacity * sizeof(slot_type);
        BlockAlloc block_alloc(alloc_);
        Block* block = BlockTraits::allocate(block_alloc, (total + kBlockAlign - 1) / kBlockAlign);
        auto* raw = reinterpret_cast<unsigned char*>(block);
        ctrl = reinterpret_cast<std::int8_t*>(raw);
        slots = reinterpret_cast<slot_type*>(raw + slot_offset);
        std::memset(ctrl, static_cast<unsigned char>(kEmpty), capacity + kWidth);
        ctrl[capacity] = kSentinel;
    }

    void deallocate_arrays(std::int8_t* ctrl, std::size_t capacity) noexcept {
        const std::size_t slot_offset = (capacity + kWidth + alignof(slot_type) - 1) / alignof(slot_type) * alignof(slot_type);
        const std::size_t total = slot_offset + capacity * sizeof(slot_type);
        BlockAlloc block_alloc(alloc_);
        BlockTraits::deallocate(block_alloc, reinterpret_cast<Block*>(ctrl), (total + kBlockAlign - 1) / kBlockAlign);
    }

    // Destroys every element (but keeps the memory).
    void destroy_elements() noexcept {
        if constexpr (!Policy::trivially_destructible) {
            for (std::size_t i = 0; i < capacity_; ++i) {
                if (is_full(ctrl_[i])) { Policy::destroy(alloc_, slots_ + i); }
            }
        }
    }

    // Destroys the elements, frees the memory and returns to the empty-table state.
    void release() noexcept {
        if (capacity_ != 0) {
            destroy_elements();
            deallocate_arrays(ctrl_, capacity_);
        }
        ctrl_ = empty_ctrl();
        slots_ = nullptr;
        size_ = 0;
        capacity_ = 0;
        growth_left_ = 0;
    }

    // Takes over the storage of `other` (which must have an equal allocator), leaving it empty.
    void steal(RawTable& other) noexcept {
        ctrl_ = std::exchange(other.ctrl_, empty_ctrl());
        slots_ = std::exchange(other.slots_, nullptr);
        size_ = std::exchange(other.size_, 0);
        capacity_ = std::exchange(other.capacity_, 0);
        growth_left_ = std::exchange(other.growth_left_, 0);
    }

    void swap_all(RawTable& other) noexcept {
        std::swap(ctrl_, other.ctrl_);
        std::swap(slots_, other.slots_);
        std::swap(size_, other.size_);
        std::swap(capacity_, other.capacity_);
        std::swap(growth_left_, other.growth_left_);
        std::swap(hash_, other.hash_);
        std::swap(equal_, other.equal_);
        if constexpr (AllocTraits::propagate_on_container_copy_assignment::value) {
            std::swap(alloc_, other.alloc_);
        }
    }

    // Copies the elements of `other` to the same positions (no hashing). *this must be empty.
    void copy_from(const RawTable& other) {
        if (other.capacity_ == 0) { return; }
        allocate_arrays(other.capacity_, ctrl_, slots_);
        std::memcpy(ctrl_, other.ctrl_, other.capacity_ + kWidth);
        capacity_ = other.capacity_;
        std::size_t done = 0;
        try {
            for (; done < capacity_; ++done) {
                if (is_full(ctrl_[done])) { Policy::copy_construct(alloc_, slots_ + done, other.slots_ + done); }
            }
        } catch (...) {
            for (std::size_t i = 0; i < done; ++i) {
                if (is_full(ctrl_[i])) { Policy::destroy(alloc_, slots_ + i); }
            }
            deallocate_arrays(ctrl_, capacity_);
            ctrl_ = empty_ctrl();
            slots_ = nullptr;
            capacity_ = 0;
            throw;
        }
        size_ = other.size_;
        growth_left_ = other.growth_left_;
    }

    // Moves every element of `other` into *this one by one (allocators differ), then empties `other`.
    void move_elements_from(RawTable& other) {
        reserve(other.size_);
        for (std::size_t i = 0; i < other.capacity_; ++i) {
            if (!is_full(other.ctrl_[i])) { continue; }
            slot_type* source = other.slots_ + i;
            find_or_insert(Policy::key(source), [source](Alloc& alloc, slot_type* slot) {
                Policy::transfer(alloc, slot, source);
            });
            other.ctrl_[i] = kDeleted;  // the element is gone; keep `other` destructible
        }
        other.size_ = 0;
        other.release();
    }

    // Rebuilds the table with `new_capacity` slots. Elements move to new slots by hash; the strong guarantee holds
    // when elements may throw while moving (they are copied instead). The hasher must not throw for stored keys.
    void resize(std::size_t new_capacity) {
        std::int8_t* const old_ctrl = ctrl_;
        slot_type* const old_slots = slots_;
        const std::size_t old_capacity = capacity_;

        std::int8_t* new_ctrl;
        slot_type* new_slots;
        allocate_arrays(new_capacity, new_ctrl, new_slots);
        ctrl_ = new_ctrl;
        slots_ = new_slots;
        capacity_ = new_capacity;
        growth_left_ = Load::max_size(new_capacity) - size_;

        if constexpr (Policy::nothrow_transfer) {
            for (std::size_t i = 0; i < old_capacity; ++i) {
                if (!is_full(old_ctrl[i])) { continue; }
                const std::size_t hash = hash_of(Policy::key(old_slots + i));
                const std::size_t target = find_first_non_full(hash);
                set_ctrl(target, h2(hash));
                Policy::transfer(alloc_, slots_ + target, old_slots + i);
            }
        } else {
            std::size_t done = 0;
            try {
                for (; done < old_capacity; ++done) {
                    if (!is_full(old_ctrl[done])) { continue; }
                    const std::size_t hash = hash_of(Policy::key(old_slots + done));
                    const std::size_t target = find_first_non_full(hash);
                    Policy::copy_construct(alloc_, slots_ + target, old_slots + done);
                    set_ctrl(target, h2(hash));
                }
            } catch (...) {
                destroy_elements();  // the copies made so far
                deallocate_arrays(new_ctrl, new_capacity);
                ctrl_ = old_ctrl;
                slots_ = old_slots;
                capacity_ = old_capacity;
                growth_left_ = old_capacity == 0 ? 0 : Load::max_size(old_capacity) - size_;
                throw;
            }
            for (std::size_t i = 0; i < old_capacity; ++i) {
                if (is_full(old_ctrl[i])) { Policy::destroy(alloc_, old_slots + i); }
            }
        }
        if (old_capacity != 0) { deallocate_arrays(old_ctrl, old_capacity); }
    }

    // Rehashes in place to remove tombstones, without allocating. Elements that are already in their best group stay.
    void purge_tombstones() {
        if constexpr (!Policy::nothrow_transfer) {
            resize(capacity_);  // elements may throw when moved: rebuild by copying into fresh memory instead
            return;
        } else {
            // FULL -> DELETED (to be placed again), DELETED -> EMPTY, EMPTY stays.
            for (std::size_t i = 0; i < capacity_; ++i) { ctrl_[i] = ctrl_[i] < 0 ? kEmpty : kDeleted; }
            std::memcpy(ctrl_ + capacity_ + 1, ctrl_, kWidth - 1);

            alignas(slot_type) unsigned char scratch[sizeof(slot_type)];
            slot_type* const tmp = reinterpret_cast<slot_type*>(scratch);
            for (std::size_t i = 0; i != capacity_; ++i) {
                if (ctrl_[i] != kDeleted) { continue; }
                const std::size_t hash = hash_of(Policy::key(slots_ + i));
                const std::size_t target = find_first_non_full(hash);
                const std::size_t start = h1(hash) & capacity_;
                const auto probe_group = [&](std::size_t position) { return ((position - start) & capacity_) / kWidth; };
                if (probe_group(target) == probe_group(i)) {
                    set_ctrl(i, h2(hash));  // already within the first group a lookup would read: stay
                } else if (ctrl_[target] == kEmpty) {
                    set_ctrl(target, h2(hash));
                    Policy::transfer(alloc_, slots_ + target, slots_ + i);
                    set_ctrl(i, kEmpty);
                } else {
                    // The target holds another element that still has to be placed: swap, then place that one.
                    set_ctrl(target, h2(hash));
                    Policy::transfer(alloc_, tmp, slots_ + target);
                    Policy::transfer(alloc_, slots_ + target, slots_ + i);
                    Policy::transfer(alloc_, slots_ + i, tmp);
                    --i;
                }
            }
            growth_left_ = Load::max_size(capacity_) - size_;
        }
    }

    // Empty members come first: MSVC overlaps an empty [[msvc::no_unique_address]] member with the first member and
    // value-initializing it writes a byte there, so anything declared before it would be corrupted.
    HT_NO_UNIQUE_ADDRESS Hash hash_{};
    HT_NO_UNIQUE_ADDRESS KeyEq equal_{};
    HT_NO_UNIQUE_ADDRESS Alloc alloc_;  // no `{}`: a table of a non-default-constructible allocator has no default constructor
    std::int8_t* ctrl_ = empty_ctrl();
    slot_type* slots_ = nullptr;
    std::size_t size_ = 0;
    std::size_t capacity_ = 0;
    std::size_t growth_left_ = 0;
};

}  // namespace ht::detail

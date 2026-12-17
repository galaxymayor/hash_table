#pragma once
// ht::IndexTable: a SwissTable-style hash table that stores only indices. The keys live elsewhere (typically in a
// std::vector the caller owns); the table never sees them. Every operation that must compare keys takes a predicate
// over indices, and every operation that may rehash takes a function that returns the hash of the key at an index.
// See docs/SPEC.md section 7.2. The control-byte layout, probing and tombstone rules are those of FlatMap
// (docs/SPEC.md section 5); only the slot payload differs.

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
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace ht {

// A hash table of indices of type `Index` (an unsigned integer: 16, 32 or 64 bits are the useful choices). Each slot
// is one `Index` plus one control byte holding 7 bits of the key's hash, so most mismatches are rejected without
// touching the caller's storage. The table does not know what the indices refer to: the caller guarantees that
// `find`'s predicate compares the key at an index, that `hash_of(i)` returns the same hash the key had when it was
// inserted, and that an index is inserted at most once. An exception from a predicate or from `hash_of` leaves the
// table unchanged, because a rebuild never modifies the old arrays until it has succeeded.
//   Width, Probe, Load   as for FlatSet
// Time: O(1) expected per find or insert; see each member (n = stored indices)
// Space: O(n); sizeof(Index) + 1 bytes per slot, and slots / maximum load slots in total
template <class Index = std::uint32_t, class Width = GroupWidth<16>, class Probe = probe::Triangular,
          class Load = DefaultLoadPolicy<Width::value>, class Alloc = std::allocator<Index>>
class IndexTable {
    static_assert(std::is_unsigned_v<Index> && !std::is_same_v<Index, bool>, "Index must be an unsigned integer type");
    static constexpr std::size_t kWidth = Width::value;
    static_assert(ProbeStrategy<Probe, kWidth>, "Probe must be a probing strategy");
    using G = detail::Group<kWidth, detail::resolve_backend_t<typename Width::backend_type>>;
    using Sequence = typename Probe::template Sequence<kWidth>;
    using AllocTraits = std::allocator_traits<Alloc>;
    static constexpr std::size_t kBlockAlign = 16;
    struct alignas(kBlockAlign) Block {
        unsigned char bytes[kBlockAlign];
    };
    using BlockAlloc = typename AllocTraits::template rebind_alloc<Block>;
    using BlockTraits = std::allocator_traits<BlockAlloc>;
    static_assert(std::is_pointer_v<typename BlockTraits::pointer>, "allocators with fancy pointers are not supported");

public:
    using index_type = Index;
    using size_type = std::size_t;
    using allocator_type = Alloc;

    // Time: O(1)
    IndexTable() = default;
    // Time: O(1)
    explicit IndexTable(const Alloc& alloc) : alloc_(alloc) {}
    // Copies the slots without rehashing. Time: O(slot count)  Space: O(slot count)
    IndexTable(const IndexTable& other) : IndexTable(other, AllocTraits::select_on_container_copy_construction(other.alloc_)) {}
    // Time: O(slot count)
    IndexTable(const IndexTable& other, const Alloc& alloc) : alloc_(alloc) { copy_from(other); }
    // Takes the storage; `other` is left empty. Time: O(1)
    IndexTable(IndexTable&& other) noexcept : alloc_(std::move(other.alloc_)) { steal(other); }
    // Time: O(slot count)
    IndexTable& operator=(const IndexTable& other) {
        if (this == &other) { return *this; }
        IndexTable copy(other, AllocTraits::propagate_on_container_copy_assignment::value ? other.alloc_ : alloc_);
        swap_all(copy);
        return *this;
    }
    // Time: O(1) if the allocators allow stealing, otherwise O(slot count)
    IndexTable& operator=(IndexTable&& other) noexcept(AllocTraits::propagate_on_container_move_assignment::value ||
                                                       AllocTraits::is_always_equal::value) {
        if (this == &other) { return *this; }
        if constexpr (AllocTraits::propagate_on_container_move_assignment::value) {
            release();
            alloc_ = std::move(other.alloc_);
            steal(other);
        } else if (AllocTraits::is_always_equal::value || alloc_ == other.alloc_) {
            release();
            steal(other);
        } else {
            IndexTable copy(other, alloc_);
            swap_all(copy);
            other.release();
        }
        return *this;
    }
    // Time: O(1)
    ~IndexTable() { release(); }

    // Time: O(1)
    allocator_type get_allocator() const noexcept { return alloc_; }
    // Time: O(1)
    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
    // The number of stored indices. Time: O(1)
    size_type size() const noexcept { return size_; }
    // The number of indices the table holds before it next rehashes. Time: O(1)
    size_type capacity() const noexcept { return size_ + growth_left_; }
    // The number of slots (a power of two minus one; 0 before the first insertion). Time: O(1)
    size_type slot_count() const noexcept { return capacity_; }
    // Time: O(1)
    double load_factor() const noexcept { return capacity_ == 0 ? 0.0 : static_cast<double>(size_) / static_cast<double>(capacity_); }
    // The largest index value the table can hold. Time: O(1)
    static constexpr Index max_index() noexcept { return std::numeric_limits<Index>::max(); }

    // The stored index whose key `matches(index)` among those whose hash is `hash`, or nullopt.
    // Time: O(1) expected probes, plus one predicate call per 7-bit tag match
    template <class Matches>
    std::optional<Index> find(std::size_t hash, Matches&& matches) const {
        const std::int8_t tag = h2(hash);
        Sequence sequence(h1(hash), capacity_);
        while (true) {
            const std::int8_t* group = ctrl_ + sequence.offset();
            for (unsigned i : G::match(group, tag)) {
                const Index candidate = slots_[(sequence.offset() + i) & capacity_];
                if (matches(candidate)) { return candidate; }
            }
            if (G::match_empty(group)) { return std::nullopt; }
            sequence.next();
        }
    }

    // Stores `index`, whose key hashes to `hash` and is not in the table. `hash_of(i)` must return the hash of the key
    // at each stored index i; it is called when the table grows or purges tombstones. Strong guarantee.
    // Time: O(1) expected, amortized; O(n * cost of hash_of) when the table rebuilds
    template <class HashOf>
    void insert(std::size_t hash, Index index, HashOf&& hash_of) {
        std::size_t target = find_first_non_full(ctrl_, capacity_, hash);
        if (HT_UNLIKELY(growth_left_ == 0 && ctrl_[target] != detail::kDeleted)) {
            make_room(hash_of);
            target = find_first_non_full(ctrl_, capacity_, hash);
        }
        growth_left_ -= ctrl_[target] == detail::kEmpty ? 1 : 0;
        slots_[target] = index;
        set_ctrl(ctrl_, capacity_, target, h2(hash));
        ++size_;
    }

    // Removes `index`, whose key hashes to `hash`. Returns false if it is not stored. No key comparison is needed:
    // the slot is found by tag and index value.
    // Time: O(1) expected
    bool erase(std::size_t hash, Index index) noexcept {
        const std::size_t slot = locate(hash, index);
        if (slot == kNpos) { return false; }
        erase_slot(slot);
        return true;
    }

    // Changes the stored index `from` to `to` for the key that hashes to `hash`. Used when an element moves in the
    // caller's storage. Returns false if `from` is not stored. `to` must not already be stored.
    // Time: O(1) expected
    bool rewrite(std::size_t hash, Index from, Index to) noexcept {
        const std::size_t slot = locate(hash, from);
        if (slot == kNpos) { return false; }
        slots_[slot] = to;
        return true;
    }

    // Subtracts one from every stored index greater than `threshold`: the caller removed the element at `threshold`
    // from the middle of its storage and shifted the later ones down. Time: O(slot count)
    void decrement_above(Index threshold) noexcept {
        for (std::size_t i = 0; i < capacity_; ++i) {
            if (detail::is_full(ctrl_[i]) && slots_[i] > threshold) { --slots_[i]; }
        }
    }

    // Removes every index, keeping the allocation. Time: O(slot count)
    void clear() noexcept {
        if (capacity_ == 0) { return; }
        std::memset(ctrl_, static_cast<unsigned char>(detail::kEmpty), capacity_ + kWidth);
        ctrl_[capacity_] = detail::kSentinel;
        size_ = 0;
        growth_left_ = Load::max_size(capacity_);
    }

    // Makes room for `count` indices in total. Strong guarantee.
    // Time: O(n * cost of hash_of) if it rebuilds, O(1) otherwise
    template <class HashOf>
    void reserve(std::size_t count, HashOf&& hash_of) {
        if (count > size_ + growth_left_) { rebuild(capacity_for(count), hash_of); }
    }

    // Reduces the slot count to the smallest that holds the stored indices. Strong guarantee.
    // Time: O(n * cost of hash_of)
    template <class HashOf>
    void shrink_to_fit(HashOf&& hash_of) {
        if (size_ == 0) {
            release();
            return;
        }
        const std::size_t wanted = capacity_for(size_);
        if (wanted < capacity_) { rebuild(wanted, hash_of); }
    }

    // Time: O(1)
    void swap(IndexTable& other) noexcept {
        using std::swap;
        if constexpr (AllocTraits::propagate_on_container_swap::value) { swap(alloc_, other.alloc_); }
        swap(ctrl_, other.ctrl_);
        swap(slots_, other.slots_);
        swap(size_, other.size_);
        swap(capacity_, other.capacity_);
        swap(growth_left_, other.growth_left_);
    }
    // Time: O(1)
    friend void swap(IndexTable& a, IndexTable& b) noexcept { a.swap(b); }

    // Calls `visit(index)` for every stored index, in unspecified order. Time: O(slot count)
    template <class Visit>
    void for_each(Visit&& visit) const {
        for (std::size_t i = 0; i < capacity_; ++i) {
            if (detail::is_full(ctrl_[i])) { visit(slots_[i]); }
        }
    }

private:
    static constexpr std::size_t kNpos = static_cast<std::size_t>(-1);
    static constexpr std::size_t kMinCapacity = kWidth - 1;
    static constexpr std::size_t kMaxCapacity = std::numeric_limits<std::size_t>::max() / 4;

    static constexpr std::size_t h1(std::size_t hash) noexcept { return hash >> 7; }
    static constexpr std::int8_t h2(std::size_t hash) noexcept { return static_cast<std::int8_t>(hash & 0x7f); }

    static std::int8_t* empty_ctrl() noexcept {
        return const_cast<std::int8_t*>(detail::kEmptyGroup.data());
    }

    static std::size_t capacity_for(std::size_t count) {
        std::size_t capacity = kMinCapacity;
        while (Load::max_size(capacity) < count) {
            if (capacity > kMaxCapacity) { throw std::length_error("ht: table too large"); }
            capacity = capacity * 2 + 1;
        }
        return capacity;
    }

    // Sets control byte `index` of the array `ctrl` (with `capacity` slots) and its mirror in the cloned tail.
    static void set_ctrl(std::int8_t* ctrl, std::size_t capacity, std::size_t index, std::int8_t value) noexcept {
        ctrl[index] = value;
        ctrl[((index - (kWidth - 1)) & capacity) + ((kWidth - 1) & capacity)] = value;
    }

    // First EMPTY or DELETED slot on the probe sequence of `hash`. Requires an array with room.
    static std::size_t find_first_non_full(const std::int8_t* ctrl, std::size_t capacity, std::size_t hash) noexcept {
        Sequence sequence(h1(hash), capacity);
        while (true) {
            if (const detail::BitMask free_slots = G::match_empty_or_deleted(ctrl + sequence.offset())) {
                return (sequence.offset() + free_slots.lowest()) & capacity;
            }
            sequence.next();
        }
    }

    // Slot holding `index` on the probe sequence of `hash`, or kNpos.
    std::size_t locate(std::size_t hash, Index index) const noexcept {
        const std::int8_t tag = h2(hash);
        Sequence sequence(h1(hash), capacity_);
        while (true) {
            const std::int8_t* group = ctrl_ + sequence.offset();
            for (unsigned i : G::match(group, tag)) {
                const std::size_t slot = (sequence.offset() + i) & capacity_;
                if (slots_[slot] == index) { return slot; }
            }
            if (G::match_empty(group)) { return kNpos; }
            sequence.next();
        }
    }

    // Marks a slot EMPTY if no probe sequence can have passed through it, otherwise DELETED (docs/SPEC.md section 5.3).
    void erase_slot(std::size_t slot) noexcept {
        --size_;
        const std::size_t before = (slot - kWidth) & capacity_;
        const detail::BitMask empty_before = G::match_empty(ctrl_ + before);
        const detail::BitMask empty_after = G::match_empty(ctrl_ + slot);
        const bool never_full = empty_before && empty_after &&
                                empty_after.trailing_zeros(kWidth) + empty_before.leading_zeros(kWidth) < kWidth;
        set_ctrl(ctrl_, capacity_, slot, never_full ? detail::kEmpty : detail::kDeleted);
        growth_left_ += never_full ? 1 : 0;
    }

    template <class HashOf>
    void make_room(HashOf& hash_of) {
        if (capacity_ == 0) {
            rebuild(kMinCapacity, hash_of);
        } else if (capacity_ > kWidth && Load::prefer_in_place(capacity_, size_)) {
            rebuild(capacity_, hash_of);  // same size: drops the tombstones
        } else {
            if (capacity_ > kMaxCapacity) { throw std::length_error("ht: table too large"); }
            rebuild(capacity_ * 2 + 1, hash_of);
        }
    }

    // Reinserts every stored index into fresh arrays of `new_capacity` slots. The old arrays are untouched until the
    // new ones are complete, so an exception from `hash_of` or from allocation leaves the table as it was.
    template <class HashOf>
    void rebuild(std::size_t new_capacity, HashOf& hash_of) {
        std::int8_t* new_ctrl = nullptr;
        Index* new_slots = nullptr;
        allocate_arrays(new_capacity, new_ctrl, new_slots);
        try {
            for (std::size_t i = 0; i < capacity_; ++i) {
                if (!detail::is_full(ctrl_[i])) { continue; }
                const std::size_t hash = static_cast<std::size_t>(hash_of(slots_[i]));
                const std::size_t target = find_first_non_full(new_ctrl, new_capacity, hash);
                new_slots[target] = slots_[i];
                set_ctrl(new_ctrl, new_capacity, target, h2(hash));
            }
        } catch (...) {
            deallocate_arrays(new_ctrl, new_capacity);
            throw;
        }
        if (capacity_ != 0) { deallocate_arrays(ctrl_, capacity_); }
        ctrl_ = new_ctrl;
        slots_ = new_slots;
        capacity_ = new_capacity;
        growth_left_ = Load::max_size(new_capacity) - size_;
    }

    static std::size_t slot_offset(std::size_t capacity) noexcept {
        return (capacity + kWidth + alignof(Index) - 1) / alignof(Index) * alignof(Index);
    }

    void allocate_arrays(std::size_t capacity, std::int8_t*& ctrl, Index*& slots) {
        const std::size_t offset = slot_offset(capacity);
        if (capacity > (std::numeric_limits<std::size_t>::max() - offset - kBlockAlign) / sizeof(Index)) {
            throw std::length_error("ht: table too large");
        }
        const std::size_t total = offset + capacity * sizeof(Index);
        BlockAlloc block_alloc(alloc_);
        Block* block = BlockTraits::allocate(block_alloc, (total + kBlockAlign - 1) / kBlockAlign);
        auto* raw = reinterpret_cast<unsigned char*>(block);
        ctrl = reinterpret_cast<std::int8_t*>(raw);
        slots = reinterpret_cast<Index*>(raw + offset);
        std::memset(ctrl, static_cast<unsigned char>(detail::kEmpty), capacity + kWidth);
        ctrl[capacity] = detail::kSentinel;
    }

    void deallocate_arrays(std::int8_t* ctrl, std::size_t capacity) noexcept {
        const std::size_t total = slot_offset(capacity) + capacity * sizeof(Index);
        BlockAlloc block_alloc(alloc_);
        BlockTraits::deallocate(block_alloc, reinterpret_cast<Block*>(ctrl), (total + kBlockAlign - 1) / kBlockAlign);
    }

    void release() noexcept {
        if (capacity_ != 0) { deallocate_arrays(ctrl_, capacity_); }
        ctrl_ = empty_ctrl();
        slots_ = nullptr;
        size_ = 0;
        capacity_ = 0;
        growth_left_ = 0;
    }

    void steal(IndexTable& other) noexcept {
        ctrl_ = std::exchange(other.ctrl_, empty_ctrl());
        slots_ = std::exchange(other.slots_, nullptr);
        size_ = std::exchange(other.size_, 0);
        capacity_ = std::exchange(other.capacity_, 0);
        growth_left_ = std::exchange(other.growth_left_, 0);
    }

    void swap_all(IndexTable& other) noexcept {
        std::swap(ctrl_, other.ctrl_);
        std::swap(slots_, other.slots_);
        std::swap(size_, other.size_);
        std::swap(capacity_, other.capacity_);
        std::swap(growth_left_, other.growth_left_);
        if constexpr (AllocTraits::propagate_on_container_copy_assignment::value) { std::swap(alloc_, other.alloc_); }
    }

    void copy_from(const IndexTable& other) {
        if (other.capacity_ == 0) { return; }
        allocate_arrays(other.capacity_, ctrl_, slots_);
        std::memcpy(ctrl_, other.ctrl_, other.capacity_ + kWidth);
        std::memcpy(slots_, other.slots_, other.capacity_ * sizeof(Index));
        capacity_ = other.capacity_;
        size_ = other.size_;
        growth_left_ = other.growth_left_;
    }

    // Empty members come first: MSVC overlaps an empty [[msvc::no_unique_address]] member with the first member and
    // value-initializing it writes a byte there, so anything declared before it would be corrupted.
    HT_NO_UNIQUE_ADDRESS Alloc alloc_;  // no `{}`: see RawTable
    std::int8_t* ctrl_ = empty_ctrl();
    Index* slots_ = nullptr;
    std::size_t size_ = 0;
    std::size_t capacity_ = 0;
    std::size_t growth_left_ = 0;
};

}  // namespace ht

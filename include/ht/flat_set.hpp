#pragma once
// ht::FlatSet: a hash set whose elements live directly in the slots of an open-addressing, SwissTable-style table.
// See docs/SPEC.md sections 5 to 9 for the design, the invalidation rules and the guarantees.

#include "ht/concepts.hpp"
#include "ht/detail/group.hpp"
#include "ht/detail/raw_table.hpp"
#include "ht/hash/hashers.hpp"
#include "ht/load_policy.hpp"
#include "ht/probe.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <ranges>
#include <type_traits>
#include <utility>

namespace ht {

namespace detail {

// Slot policy of FlatSet: the slot is the key itself.
template <class Key>
struct SetPolicy {
    using key_type = Key;
    using value_type = Key;
    using slot_type = Key;
    using reference = const Key&;
    using const_reference = const Key&;

    static constexpr bool nothrow_transfer = std::is_nothrow_move_constructible_v<Key> || !std::is_copy_constructible_v<Key>;
    static constexpr bool trivially_destructible = std::is_trivially_destructible_v<Key>;

    static const Key& key(const slot_type* slot) noexcept { return *slot; }
    static const Key& element(const slot_type* slot) noexcept { return *slot; }

    template <class A, class... Args>
    static void construct(A& alloc, slot_type* slot, Args&&... args) {
        std::allocator_traits<A>::construct(alloc, slot, std::forward<Args>(args)...);
    }
    template <class A>
    static void destroy(A& alloc, slot_type* slot) noexcept {
        std::allocator_traits<A>::destroy(alloc, slot);
    }
    template <class A>
    static void transfer(A& alloc, slot_type* to, slot_type* from) noexcept(nothrow_transfer) {
        std::allocator_traits<A>::construct(alloc, to, std::move(*from));
        std::allocator_traits<A>::destroy(alloc, from);
    }
    template <class A>
    static void copy_construct(A& alloc, slot_type* to, const slot_type* from) {
        std::allocator_traits<A>::construct(alloc, to, *from);
    }
};

}  // namespace detail

// Hash set with open addressing and SIMD group probing. Elements are stored in the slot array, so pointers,
// references and iterators are invalidated by any insertion that rehashes (docs/SPEC.md section 8), and erase leaves
// tombstones that are purged in place when the table fills up. Iteration order is unspecified. The hasher must not
// throw for keys already in the set; a key equality or element constructor that throws leaves the set unchanged.
//   Hash, KeyEq    as for std::unordered_set; both transparent (`is_transparent`) enables heterogeneous lookup
//   Probe          probing strategy (ht/probe.hpp)
//   Width          GroupWidth<8|16|32, Backend>: control bytes compared at once
//   Load           LoadPolicy: maximum load and in-place rehash margin
// Time: each member states its own cost; lookups, insertions and erasures are O(m) expected, where m is the cost of
// hashing and comparing one key, and n is the number of elements
// Space: O(n); one control byte plus one element per slot, and slots / maximum load slots in total
template <class Key, class Hash = DefaultHash<Key>, class KeyEq = std::equal_to<Key>, class Alloc = std::allocator<Key>,
          class Probe = probe::Triangular, class Width = GroupWidth<16>, class Load = DefaultLoadPolicy<Width::value>>
class FlatSet {
    using Policy = detail::SetPolicy<Key>;
    using Table = detail::RawTable<Policy, Hash, KeyEq, Alloc, Probe, Width, Load>;
    static constexpr bool kTransparent = Transparent<Hash> && Transparent<KeyEq>;

public:
    using key_type = Key;
    using value_type = Key;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using hasher = Hash;
    using key_equal = KeyEq;
    using allocator_type = Alloc;
    using reference = const Key&;
    using const_reference = const Key&;
    using pointer = typename std::allocator_traits<Alloc>::pointer;
    using const_pointer = typename std::allocator_traits<Alloc>::const_pointer;
    using iterator = typename Table::const_iterator;
    using const_iterator = typename Table::const_iterator;

    // Time: O(1)
    FlatSet() = default;
    // An empty set with room for `min_elements`. Time: O(1), or O(min_elements) to allocate
    explicit FlatSet(size_type min_elements, const Hash& hash = Hash(), const KeyEq& equal = KeyEq(),
                     const Alloc& alloc = Alloc())
        : table_(min_elements, hash, equal, alloc) {}
    // Time: O(1), or O(min_elements) to allocate
    FlatSet(size_type min_elements, const Alloc& alloc) : FlatSet(min_elements, Hash(), KeyEq(), alloc) {}
    // Time: O(1), or O(min_elements) to allocate
    FlatSet(size_type min_elements, const Hash& hash, const Alloc& alloc) : FlatSet(min_elements, hash, KeyEq(), alloc) {}
    // An empty set using `alloc`. Time: O(1)
    explicit FlatSet(const Alloc& alloc) : FlatSet(0, Hash(), KeyEq(), alloc) {}
    // Time: O(n * m) expected for n inserted elements
    template <std::input_iterator It, std::sentinel_for<It> Sentinel>
    FlatSet(It first, Sentinel last, size_type min_elements = 0, const Hash& hash = Hash(), const KeyEq& equal = KeyEq(),
            const Alloc& alloc = Alloc())
        : table_(min_elements, hash, equal, alloc) {
        insert(std::move(first), std::move(last));
    }
    // Time: O(n * m) expected
    FlatSet(std::initializer_list<Key> init, size_type min_elements = 0, const Hash& hash = Hash(),
            const KeyEq& equal = KeyEq(), const Alloc& alloc = Alloc())
        : FlatSet(init.begin(), init.end(), min_elements, hash, equal, alloc) {}
    // Copies the slots without rehashing. Time: O(slot count)  Space: O(slot count)
    FlatSet(const FlatSet&) = default;
    // Time: O(slot count)
    FlatSet(const FlatSet& other, const Alloc& alloc) : table_(other.table_, alloc) {}
    // Takes the storage; `other` is left empty. Time: O(1)
    FlatSet(FlatSet&&) = default;
    // Takes the storage if the allocators are equal, otherwise moves element by element. Time: O(1) or O(n * m)
    FlatSet(FlatSet&& other, const Alloc& alloc) : table_(std::move(other.table_), alloc) {}
    FlatSet& operator=(const FlatSet&) = default;
    FlatSet& operator=(FlatSet&&) = default;
    // Replaces the contents. Time: O(n * m) expected
    FlatSet& operator=(std::initializer_list<Key> init) {
        clear();
        insert(init.begin(), init.end());
        return *this;
    }
    ~FlatSet() = default;

    // Time: O(1)
    allocator_type get_allocator() const noexcept { return table_.get_allocator(); }
    // Time: O(1)
    hasher hash_function() const { return table_.hash_function(); }
    // Time: O(1)
    key_equal key_eq() const { return table_.key_eq(); }

    // Iterators to the first element and one past the last. Iteration visits slots, so it is O(slot count).
    // Time: begin O(1) amortized (skips empty slots), end O(1)
    iterator begin() const noexcept { return iterator(table_.begin()); }
    // Time: O(1)
    iterator end() const noexcept { return iterator(table_.end()); }
    // Time: O(1) amortized
    const_iterator cbegin() const noexcept { return begin(); }
    // Time: O(1)
    const_iterator cend() const noexcept { return end(); }

    // Time: O(1)
    [[nodiscard]] bool empty() const noexcept { return table_.empty(); }
    // Time: O(1)
    size_type size() const noexcept { return table_.size(); }
    // Time: O(1)
    size_type max_size() const noexcept { return table_.max_size(); }
    // The number of elements the set holds before it next rehashes. Time: O(1)
    size_type capacity() const noexcept { return table_.capacity(); }
    // The number of slots (a power of two minus one; 0 for a set that never allocated). Time: O(1)
    size_type slot_count() const noexcept { return table_.slot_count(); }
    // Time: O(1)
    double load_factor() const noexcept { return table_.load_factor(); }
    // The maximum load factor of the Load policy (a compile-time property; there is no setter). Time: O(1)
    static constexpr double max_load_factor() noexcept { return Table::max_load_factor(); }

    // Removes all elements and tombstones, keeping the allocation. Time: O(slot count)
    void clear() noexcept { table_.clear(); }
    // Makes room for `count` elements in total. Invalidates iterators and references if it rehashes.
    // Time: O(n * m) if it rehashes, O(1) otherwise
    void reserve(size_type count) { table_.reserve(count); }
    // Shrinks the allocation to fit the elements. Time: O(n * m)
    void shrink_to_fit() { table_.shrink_to_fit(); }
    // Time: O(1)
    void swap(FlatSet& other) noexcept(noexcept(std::declval<Table&>().swap(std::declval<Table&>()))) {
        table_.swap(other.table_);
    }

    // Inserts a copy of `key` unless an equal key is present. Returns the element and whether it was inserted.
    // Time: O(m) expected, amortized over rehashes
    std::pair<iterator, bool> insert(const Key& key) { return insert_impl(key); }
    // Time: O(m) expected, amortized
    std::pair<iterator, bool> insert(Key&& key) { return insert_impl(std::move(key)); }
    // Inserts the elements of [first, last). Time: O(n * m) expected for n elements
    template <std::input_iterator It, std::sentinel_for<It> Sentinel>
    void insert(It first, Sentinel last) {
        if constexpr (std::forward_iterator<It> && std::sized_sentinel_for<Sentinel, It>) {
            table_.reserve(size() + static_cast<size_type>(std::distance(first, last)));
        }
        for (; first != last; ++first) { emplace(*first); }
    }
    // Time: O(n * m) expected
    void insert(std::initializer_list<Key> init) { insert(init.begin(), init.end()); }
    // Inserts the elements of a range (C++23). Time: O(n * m) expected
    template <std::ranges::input_range R>
        requires std::constructible_from<Key, std::ranges::range_reference_t<R>>
    void insert_range(R&& range) {
        for (auto&& element : range) { emplace(std::forward<decltype(element)>(element)); }
    }
    // Constructs a temporary key from `args` and inserts it unless an equal key is present (the temporary is moved in).
    // Time: O(m) expected, amortized
    template <class... Args>
    std::pair<iterator, bool> emplace(Args&&... args) {
        if constexpr (sizeof...(Args) == 1 && (std::is_same_v<std::remove_cvref_t<Args>, Key> && ...)) {
            return insert_impl(std::forward<Args>(args)...);
        } else {
            return insert_impl(Key(std::forward<Args>(args)...));
        }
    }
    // The hint is ignored. Time: O(m) expected, amortized
    template <class... Args>
    iterator emplace_hint(const_iterator, Args&&... args) {
        return emplace(std::forward<Args>(args)...).first;
    }

    // Removes the element equal to `key`; returns how many were removed (0 or 1). Time: O(m) expected
    size_type erase(const Key& key) {
        const std::size_t index = table_.find_index(key, table_.hash_of(key));
        if (index == Table::kNpos) { return 0; }
        table_.erase_at(index);
        return 1;
    }
    // Heterogeneous form, enabled when Hash and KeyEq are transparent. Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_convertible_v<K, iterator> && !std::is_convertible_v<K, const_iterator> &&
                 !std::is_same_v<K, Key>)
    size_type erase(const K& key) {
        const std::size_t index = table_.find_index(key, table_.hash_of(key));
        if (index == Table::kNpos) { return 0; }
        table_.erase_at(index);
        return 1;
    }
    // Removes the element at `position`; returns the next element. Only the erased element is invalidated.
    // Time: O(1) expected plus the scan to the next element
    iterator erase(const_iterator position) { return iterator(table_.erase(position)); }
    // Time: O(number of slots scanned)
    iterator erase(const_iterator first, const_iterator last) {
        while (first != last) { first = erase(first); }
        return last;
    }

    // Time: O(m) expected
    iterator find(const Key& key) const { return iterator(table_.iterator_at(table_.find_index(key, table_.hash_of(key)))); }
    // Heterogeneous lookup; enabled when Hash and KeyEq are transparent. Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    iterator find(const K& key) const {
        return iterator(table_.iterator_at(table_.find_index(key, table_.hash_of(key))));
    }
    // Time: O(m) expected
    bool contains(const Key& key) const { return table_.find_index(key, table_.hash_of(key)) != Table::kNpos; }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    bool contains(const K& key) const {
        return table_.find_index(key, table_.hash_of(key)) != Table::kNpos;
    }
    // 0 or 1. Time: O(m) expected
    size_type count(const Key& key) const { return contains(key) ? 1 : 0; }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    size_type count(const K& key) const {
        return contains(key) ? 1 : 0;
    }
    // Time: O(m) expected
    std::pair<iterator, iterator> equal_range(const Key& key) const {
        iterator first = find(key);
        iterator last = first;
        if (last != end()) { ++last; }
        return {first, last};
    }

    // True if both sets hold equal elements (compared with this set's KeyEq; the sets need not share a hasher).
    // Time: O(n * m) expected
    friend bool operator==(const FlatSet& a, const FlatSet& b) {
        if (a.size() != b.size()) { return false; }
        return std::all_of(a.begin(), a.end(), [&b](const Key& key) { return b.contains(key); });
    }
    // Time: O(1)
    friend void swap(FlatSet& a, FlatSet& b) noexcept(noexcept(a.swap(b))) { a.swap(b); }

private:
    template <class V>
    std::pair<iterator, bool> insert_impl(V&& value) {
        const auto [index, inserted] = table_.find_or_insert(value, [&value](Alloc& alloc, Key* slot) {
            Policy::construct(alloc, slot, std::forward<V>(value));
        });
        return {iterator(table_.iterator_at(index)), inserted};
    }

    Table table_;
};

// Removes every element for which `predicate` is true; returns how many. Time: O(slot count + n * cost of predicate)
template <class K, class H, class E, class A, class P, class W, class L, class Pred>
typename FlatSet<K, H, E, A, P, W, L>::size_type erase_if(FlatSet<K, H, E, A, P, W, L>& set, Pred predicate) {
    const auto before = set.size();
    for (auto it = set.begin(); it != set.end();) {
        if (predicate(*it)) {
            it = set.erase(it);
        } else {
            ++it;
        }
    }
    return before - set.size();
}

}  // namespace ht

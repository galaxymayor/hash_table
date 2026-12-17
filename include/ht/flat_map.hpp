#pragma once
// ht::FlatMap: a hash map whose entries live directly in the slots of an open-addressing, SwissTable-style table.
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
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

namespace ht {

namespace detail {

// Slot policy of FlatMap. An entry is a std::pair<const Key, Value>, but entries must be relocated when the table
// rehashes, and a const key cannot be moved. The slot is therefore a union of that pair and the layout-identical
// std::pair<Key, Value>; relocation moves through the mutable member (the technique Abseil's flat_hash_map uses).
template <class Key, class Value>
struct MapPolicy {
    using key_type = Key;
    using value_type = std::pair<const Key, Value>;
    using mutable_value_type = std::pair<Key, Value>;
    using reference = value_type&;
    using const_reference = const value_type&;

    union slot_type {
        slot_type() {}
        ~slot_type() {}
        value_type value;
        mutable_value_type mutable_value;
    };

    static constexpr bool nothrow_transfer =
        std::is_nothrow_move_constructible_v<mutable_value_type> || !std::is_copy_constructible_v<mutable_value_type>;
    static constexpr bool trivially_destructible = std::is_trivially_destructible_v<value_type>;

    static const Key& key(const slot_type* slot) noexcept { return slot->value.first; }
    static value_type& element(slot_type* slot) noexcept { return slot->value; }
    static const value_type& element(const slot_type* slot) noexcept { return slot->value; }

    template <class A, class... Args>
    static void construct(A& alloc, slot_type* slot, Args&&... args) {
        std::allocator_traits<A>::construct(alloc, std::addressof(slot->value), std::forward<Args>(args)...);
    }
    template <class A>
    static void destroy(A& alloc, slot_type* slot) noexcept {
        std::allocator_traits<A>::destroy(alloc, std::addressof(slot->value));
    }
    template <class A>
    static void transfer(A& alloc, slot_type* to, slot_type* from) noexcept(nothrow_transfer) {
        std::allocator_traits<A>::construct(alloc, std::addressof(to->mutable_value), std::move(from->mutable_value));
        std::allocator_traits<A>::destroy(alloc, std::addressof(from->mutable_value));
    }
    template <class A>
    static void copy_construct(A& alloc, slot_type* to, const slot_type* from) {
        std::allocator_traits<A>::construct(alloc, std::addressof(to->value), from->value);
    }
};

}  // namespace detail

// Hash map with open addressing and SIMD group probing. Entries are stored in the slot array, so pointers,
// references and iterators are invalidated by any insertion that rehashes (docs/SPEC.md section 8), and erase leaves
// tombstones that are purged in place when the table fills up. Iteration order is unspecified. The hasher must not
// throw for keys already in the map; a key equality or entry constructor that throws leaves the map unchanged.
// Template parameters as for FlatSet. Besides the std::unordered_map interface, `get(key)` returns a pointer to the
// mapped value or nullptr, which is cheaper than building an iterator.
// Time: each member states its own cost; lookups, insertions and erasures are O(m) expected, where m is the cost of
// hashing and comparing one key, and n is the number of entries
// Space: O(n); one control byte plus one entry per slot, and slots / maximum load slots in total
template <class Key, class Value, class Hash = DefaultHash<Key>, class KeyEq = std::equal_to<Key>,
          class Alloc = std::allocator<std::pair<const Key, Value>>, class Probe = probe::Triangular,
          class Width = GroupWidth<16>, class Load = DefaultLoadPolicy<Width::value>>
class FlatMap {
    using Policy = detail::MapPolicy<Key, Value>;
    using Table = detail::RawTable<Policy, Hash, KeyEq, Alloc, Probe, Width, Load>;
    static constexpr bool kTransparent = Transparent<Hash> && Transparent<KeyEq>;

public:
    using key_type = Key;
    using mapped_type = Value;
    using value_type = std::pair<const Key, Value>;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using hasher = Hash;
    using key_equal = KeyEq;
    using allocator_type = Alloc;
    using reference = value_type&;
    using const_reference = const value_type&;
    using pointer = typename std::allocator_traits<Alloc>::pointer;
    using const_pointer = typename std::allocator_traits<Alloc>::const_pointer;
    using iterator = typename Table::iterator;
    using const_iterator = typename Table::const_iterator;

    // Time: O(1)
    FlatMap() = default;
    // An empty map with room for `min_elements`. Time: O(1), or O(min_elements) to allocate
    explicit FlatMap(size_type min_elements, const Hash& hash = Hash(), const KeyEq& equal = KeyEq(),
                     const Alloc& alloc = Alloc())
        : table_(min_elements, hash, equal, alloc) {}
    // Time: O(1), or O(min_elements) to allocate
    FlatMap(size_type min_elements, const Alloc& alloc) : FlatMap(min_elements, Hash(), KeyEq(), alloc) {}
    // Time: O(1), or O(min_elements) to allocate
    FlatMap(size_type min_elements, const Hash& hash, const Alloc& alloc) : FlatMap(min_elements, hash, KeyEq(), alloc) {}
    // An empty map using `alloc`. Time: O(1)
    explicit FlatMap(const Alloc& alloc) : FlatMap(0, Hash(), KeyEq(), alloc) {}
    // Time: O(n * m) expected for n inserted entries
    template <std::input_iterator It, std::sentinel_for<It> Sentinel>
    FlatMap(It first, Sentinel last, size_type min_elements = 0, const Hash& hash = Hash(), const KeyEq& equal = KeyEq(),
            const Alloc& alloc = Alloc())
        : table_(min_elements, hash, equal, alloc) {
        insert(std::move(first), std::move(last));
    }
    // Time: O(n * m) expected
    FlatMap(std::initializer_list<value_type> init, size_type min_elements = 0, const Hash& hash = Hash(),
            const KeyEq& equal = KeyEq(), const Alloc& alloc = Alloc())
        : FlatMap(init.begin(), init.end(), min_elements, hash, equal, alloc) {}
    // Copies the slots without rehashing. Time: O(slot count)  Space: O(slot count)
    FlatMap(const FlatMap&) = default;
    // Time: O(slot count)
    FlatMap(const FlatMap& other, const Alloc& alloc) : table_(other.table_, alloc) {}
    // Takes the storage; `other` is left empty. Time: O(1)
    FlatMap(FlatMap&&) = default;
    // Takes the storage if the allocators are equal, otherwise moves entry by entry. Time: O(1) or O(n * m)
    FlatMap(FlatMap&& other, const Alloc& alloc) : table_(std::move(other.table_), alloc) {}
    FlatMap& operator=(const FlatMap&) = default;
    FlatMap& operator=(FlatMap&&) = default;
    // Replaces the contents. Time: O(n * m) expected
    FlatMap& operator=(std::initializer_list<value_type> init) {
        clear();
        insert(init.begin(), init.end());
        return *this;
    }
    ~FlatMap() = default;

    // Time: O(1)
    allocator_type get_allocator() const noexcept { return table_.get_allocator(); }
    // Time: O(1)
    hasher hash_function() const { return table_.hash_function(); }
    // Time: O(1)
    key_equal key_eq() const { return table_.key_eq(); }

    // Iterators over the entries. Iteration visits slots, so it is O(slot count). Dereferencing gives a
    // std::pair<const Key, Value>&: the mapped value may be changed, the key may not.
    // Time: begin O(1) amortized (skips empty slots), end O(1)
    iterator begin() noexcept { return table_.begin(); }
    // Time: O(1) amortized
    const_iterator begin() const noexcept { return table_.begin(); }
    // Time: O(1)
    iterator end() noexcept { return table_.end(); }
    // Time: O(1)
    const_iterator end() const noexcept { return table_.end(); }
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
    // The number of entries the map holds before it next rehashes. Time: O(1)
    size_type capacity() const noexcept { return table_.capacity(); }
    // The number of slots (a power of two minus one; 0 for a map that never allocated). Time: O(1)
    size_type slot_count() const noexcept { return table_.slot_count(); }
    // Time: O(1)
    double load_factor() const noexcept { return table_.load_factor(); }
    // The maximum load factor of the Load policy (a compile-time property; there is no setter). Time: O(1)
    static constexpr double max_load_factor() noexcept { return Table::max_load_factor(); }

    // Removes all entries and tombstones, keeping the allocation. Time: O(slot count)
    void clear() noexcept { table_.clear(); }
    // Makes room for `count` entries in total. Invalidates iterators and references if it rehashes.
    // Time: O(n * m) if it rehashes, O(1) otherwise
    void reserve(size_type count) { table_.reserve(count); }
    // Shrinks the allocation to fit the entries. Time: O(n * m)
    void shrink_to_fit() { table_.shrink_to_fit(); }
    // Time: O(1)
    void swap(FlatMap& other) noexcept(noexcept(std::declval<Table&>().swap(std::declval<Table&>()))) {
        table_.swap(other.table_);
    }

    // Inserts a copy of `entry` unless an entry with an equal key is present. Time: O(m) expected, amortized
    std::pair<iterator, bool> insert(const value_type& entry) { return insert_impl(entry.first, entry); }
    // Time: O(m) expected, amortized
    std::pair<iterator, bool> insert(value_type&& entry) { return insert_impl(entry.first, std::move(entry)); }
    // Inserts anything an entry can be constructed from, such as a std::pair<Key, Value>.
    // Time: O(m) expected, amortized
    template <class P>
        requires(std::is_constructible_v<value_type, P &&> && !std::is_same_v<std::remove_cvref_t<P>, value_type>)
    std::pair<iterator, bool> insert(P&& entry) {
        return emplace(std::forward<P>(entry));
    }
    // Inserts the entries of [first, last). Time: O(n * m) expected for n entries
    template <std::input_iterator It, std::sentinel_for<It> Sentinel>
    void insert(It first, Sentinel last) {
        if constexpr (std::forward_iterator<It> && std::sized_sentinel_for<Sentinel, It>) {
            table_.reserve(size() + static_cast<size_type>(std::distance(first, last)));
        }
        for (; first != last; ++first) { emplace(*first); }
    }
    // Time: O(n * m) expected
    void insert(std::initializer_list<value_type> init) { insert(init.begin(), init.end()); }
    // Inserts the entries of a range (C++23). Time: O(n * m) expected
    template <std::ranges::input_range R>
        requires std::constructible_from<value_type, std::ranges::range_reference_t<R>>
    void insert_range(R&& range) {
        for (auto&& entry : range) { emplace(std::forward<decltype(entry)>(entry)); }
    }
    // Constructs a temporary std::pair<Key, Value> from `args` and inserts it unless an equal key is present (the
    // temporary is moved in). Prefer try_emplace, which constructs in place. Time: O(m) expected, amortized
    template <class... Args>
    std::pair<iterator, bool> emplace(Args&&... args) {
        if constexpr (sizeof...(Args) == 1 && (std::is_same_v<std::remove_cvref_t<Args>, value_type> && ...)) {
            return insert(std::forward<Args>(args)...);
        } else {
            std::pair<Key, Value> temporary(std::forward<Args>(args)...);
            return insert_impl(temporary.first, std::move(temporary));
        }
    }
    // The hint is ignored. Time: O(m) expected, amortized
    template <class... Args>
    iterator emplace_hint(const_iterator, Args&&... args) {
        return emplace(std::forward<Args>(args)...).first;
    }
    // Inserts an entry built in place from `key` and `args` unless the key is present, in which case `args` are not
    // used. Time: O(m) expected, amortized
    template <class... Args>
    std::pair<iterator, bool> try_emplace(const Key& key, Args&&... args) {
        return try_emplace_impl(key, key, std::forward<Args>(args)...);
    }
    // Time: O(m) expected, amortized
    template <class... Args>
    std::pair<iterator, bool> try_emplace(Key&& key, Args&&... args) {
        return try_emplace_impl(key, std::move(key), std::forward<Args>(args)...);
    }
    // Assigns `value` to the entry for `key`, inserting it if absent. Time: O(m) expected, amortized
    template <class M>
    std::pair<iterator, bool> insert_or_assign(const Key& key, M&& value) {
        auto result = try_emplace(key, std::forward<M>(value));
        if (!result.second) { result.first->second = std::forward<M>(value); }
        return result;
    }
    // Time: O(m) expected, amortized
    template <class M>
    std::pair<iterator, bool> insert_or_assign(Key&& key, M&& value) {
        auto result = try_emplace(std::move(key), std::forward<M>(value));
        if (!result.second) { result.first->second = std::forward<M>(value); }
        return result;
    }

    // The mapped value for `key`, default-constructed and inserted if absent. Time: O(m) expected, amortized
    Value& operator[](const Key& key) { return try_emplace(key).first->second; }
    // Time: O(m) expected, amortized
    Value& operator[](Key&& key) { return try_emplace(std::move(key)).first->second; }
    // The mapped value for `key`; throws std::out_of_range if absent. Time: O(m) expected
    Value& at(const Key& key) {
        Value* value = get(key);
        if (value == nullptr) { throw std::out_of_range("ht::FlatMap::at: key not found"); }
        return *value;
    }
    // Time: O(m) expected
    const Value& at(const Key& key) const {
        const Value* value = get(key);
        if (value == nullptr) { throw std::out_of_range("ht::FlatMap::at: key not found"); }
        return *value;
    }

    // Pointer to the mapped value for `key`, or nullptr. The pointer is invalidated like an iterator.
    // Time: O(m) expected
    Value* get(const Key& key) {
        const std::size_t index = table_.find_index(key, table_.hash_of(key));
        return index == Table::kNpos ? nullptr : std::addressof(table_.slot_at(index)->value.second);
    }
    // Time: O(m) expected
    const Value* get(const Key& key) const {
        const std::size_t index = table_.find_index(key, table_.hash_of(key));
        return index == Table::kNpos ? nullptr : std::addressof(table_.slot_at(index)->value.second);
    }
    // Heterogeneous form, enabled when Hash and KeyEq are transparent. Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    Value* get(const K& key) {
        const std::size_t index = table_.find_index(key, table_.hash_of(key));
        return index == Table::kNpos ? nullptr : std::addressof(table_.slot_at(index)->value.second);
    }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    const Value* get(const K& key) const {
        const std::size_t index = table_.find_index(key, table_.hash_of(key));
        return index == Table::kNpos ? nullptr : std::addressof(table_.slot_at(index)->value.second);
    }

    // Removes the entry with a key equal to `key`; returns how many were removed (0 or 1). Time: O(m) expected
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
    // Removes the entry at `position`; returns the next entry. Only the erased entry is invalidated.
    // Time: O(1) expected plus the scan to the next entry
    iterator erase(const_iterator position) { return table_.erase(position); }
    // Time: O(number of slots scanned)
    iterator erase(iterator position) { return table_.erase(const_iterator(position)); }
    // Time: O(number of slots scanned)
    iterator erase(const_iterator first, const_iterator last) {
        while (first != last) { first = erase(first); }
        return table_.iterator_at(table_.index_of(last));
    }

    // Time: O(m) expected
    iterator find(const Key& key) { return table_.iterator_at(table_.find_index(key, table_.hash_of(key))); }
    // Time: O(m) expected
    const_iterator find(const Key& key) const { return table_.iterator_at(table_.find_index(key, table_.hash_of(key))); }
    // Heterogeneous lookup; enabled when Hash and KeyEq are transparent. Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    iterator find(const K& key) {
        return table_.iterator_at(table_.find_index(key, table_.hash_of(key)));
    }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    const_iterator find(const K& key) const {
        return table_.iterator_at(table_.find_index(key, table_.hash_of(key)));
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
    std::pair<iterator, iterator> equal_range(const Key& key) {
        iterator first = find(key);
        iterator last = first;
        if (last != end()) { ++last; }
        return {first, last};
    }
    // Time: O(m) expected
    std::pair<const_iterator, const_iterator> equal_range(const Key& key) const {
        const_iterator first = find(key);
        const_iterator last = first;
        if (last != end()) { ++last; }
        return {first, last};
    }

    // True if both maps hold the same keys with equal mapped values (compared with ==). Time: O(n * m) expected
    friend bool operator==(const FlatMap& a, const FlatMap& b) {
        if (a.size() != b.size()) { return false; }
        return std::all_of(a.begin(), a.end(), [&b](const value_type& entry) {
            const Value* other = b.get(entry.first);
            return other != nullptr && *other == entry.second;
        });
    }
    // Time: O(1)
    friend void swap(FlatMap& a, FlatMap& b) noexcept(noexcept(a.swap(b))) { a.swap(b); }

private:
    // `lookup` is the key used to find the slot; `args` build the entry (they may include `lookup` itself).
    template <class... Args>
    std::pair<iterator, bool> insert_impl(const Key& lookup, Args&&... args) {
        const auto [index, inserted] = table_.find_or_insert(lookup, [&args...](Alloc& alloc, typename Policy::slot_type* slot) {
            Policy::construct(alloc, slot, std::forward<Args>(args)...);
        });
        return {table_.iterator_at(index), inserted};
    }

    template <class KeyArg, class... Args>
    std::pair<iterator, bool> try_emplace_impl(const Key& lookup, KeyArg&& key, Args&&... args) {
        const auto [index, inserted] = table_.find_or_insert(lookup, [&](Alloc& alloc, typename Policy::slot_type* slot) {
            Policy::construct(alloc, slot, std::piecewise_construct, std::forward_as_tuple(std::forward<KeyArg>(key)),
                              std::forward_as_tuple(std::forward<Args>(args)...));
        });
        return {table_.iterator_at(index), inserted};
    }

    Table table_;
};

// Removes every entry for which `predicate(entry)` is true; returns how many. Time: O(slot count + n * cost of predicate)
template <class K, class V, class H, class E, class A, class P, class W, class L, class Pred>
typename FlatMap<K, V, H, E, A, P, W, L>::size_type erase_if(FlatMap<K, V, H, E, A, P, W, L>& map, Pred predicate) {
    const auto before = map.size();
    for (auto it = map.begin(); it != map.end();) {
        if (predicate(*it)) {
            it = map.erase(it);
        } else {
            ++it;
        }
    }
    return before - map.size();
}

}  // namespace ht

#pragma once
// ht::IndexSet: an insertion-ordered hash set. Keys live contiguously in a std::vector; a compact table stores only
// their positions. See docs/SPEC.md section 7.2.

#include "ht/concepts.hpp"
#include "ht/detail/index_store.hpp"
#include "ht/hash/hashers.hpp"
#include "ht/index_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace ht {

namespace detail {

// The key of a set entry: the entry itself.
struct SelfKey {
    template <class T>
    const T& operator()(const T& entry) const noexcept {
        return entry;
    }
};

}  // namespace detail

// Hash set that keeps its keys in insertion order in one contiguous std::vector, and finds them through an
// IndexTable. Template parameters and rules as for IndexMap; keys are immutable, so iterators are read-only.
// Time: O(1) expected per lookup or append; see each member (m = cost of hashing and comparing one key, n = keys)
// Space: O(n); one key plus sizeof(Index) + 1 bytes (+ 8 with StoreHash) per key, and slack for the load factor
template <class Key, class Hash = DefaultHash<Key>, class KeyEq = std::equal_to<Key>, class Index = std::uint32_t,
          bool StoreHash = detail::default_store_hash_v<Key>, class Alloc = std::allocator<Key>,
          class Probe = probe::Triangular, class Width = GroupWidth<16>, class Load = DefaultLoadPolicy<Width::value>>
class IndexSet {
    using Store = detail::IndexStore<Key, detail::SelfKey, Hash, KeyEq, Index, StoreHash, Alloc, Probe, Width, Load>;
    static constexpr bool kTransparent = Transparent<Hash> && Transparent<KeyEq>;

public:
    using key_type = Key;
    using value_type = Key;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using hasher = Hash;
    using key_equal = KeyEq;
    using allocator_type = Alloc;
    using index_type = Index;
    using iterator = typename Store::entry_vector::const_iterator;
    using const_iterator = typename Store::entry_vector::const_iterator;
    using reverse_iterator = std::reverse_iterator<const_iterator>;
    using const_reverse_iterator = reverse_iterator;

    // Time: O(1)
    IndexSet() = default;
    // An empty set with room for `min_elements`. Time: O(1), or O(min_elements) to allocate
    explicit IndexSet(size_type min_elements, const Hash& hash = Hash(), const KeyEq& equal = KeyEq(),
                      const Alloc& alloc = Alloc())
        : store_(min_elements, hash, equal, alloc) {}
    // An empty set using `alloc`. Time: O(1)
    explicit IndexSet(const Alloc& alloc) : store_(0, Hash(), KeyEq(), alloc) {}
    // Time: O(n * m) expected for n inserted keys
    template <std::input_iterator It, std::sentinel_for<It> Sentinel>
    IndexSet(It first, Sentinel last, size_type min_elements = 0, const Hash& hash = Hash(),
             const KeyEq& equal = KeyEq(), const Alloc& alloc = Alloc())
        : store_(min_elements, hash, equal, alloc) {
        insert(std::move(first), std::move(last));
    }
    // Time: O(n * m) expected
    IndexSet(std::initializer_list<Key> init, size_type min_elements = 0, const Hash& hash = Hash(),
             const KeyEq& equal = KeyEq(), const Alloc& alloc = Alloc())
        : IndexSet(init.begin(), init.end(), min_elements, hash, equal, alloc) {}
    // Copies the keys and the table without rehashing. Time: O(n)  Space: O(n)
    IndexSet(const IndexSet&) = default;
    // Time: O(n)
    IndexSet(const IndexSet& other, const Alloc& alloc) : store_(other.store_, alloc) {}
    // Time: O(1)
    IndexSet(IndexSet&&) = default;
    IndexSet& operator=(const IndexSet&) = default;
    IndexSet& operator=(IndexSet&&) = default;
    // Replaces the contents. Time: O(n * m) expected
    IndexSet& operator=(std::initializer_list<Key> init) {
        clear();
        insert(init.begin(), init.end());
        return *this;
    }
    ~IndexSet() = default;

    // Time: O(1)
    allocator_type get_allocator() const noexcept { return store_.get_allocator(); }
    // Time: O(1)
    hasher hash_function() const { return store_.hash_function(); }
    // Time: O(1)
    key_equal key_eq() const { return store_.key_eq(); }

    // Read-only iterators over the keys in insertion order (random access). Time: O(1)
    iterator begin() const noexcept { return store_.entries().begin(); }
    // Time: O(1)
    iterator end() const noexcept { return store_.entries().end(); }
    // Time: O(1)
    const_iterator cbegin() const noexcept { return begin(); }
    // Time: O(1)
    const_iterator cend() const noexcept { return end(); }
    // Time: O(1)
    reverse_iterator rbegin() const noexcept { return reverse_iterator(end()); }
    // Time: O(1)
    reverse_iterator rend() const noexcept { return reverse_iterator(begin()); }

    // The keys as a contiguous read-only span, in insertion order. Time: O(1)
    std::span<const Key> entries() const noexcept { return {store_.entries().data(), store_.entries().size()}; }
    // The key at `position`; throws std::out_of_range past the end. Time: O(1)
    const Key& entry_at(size_type position) const { return store_.entries().at(position); }
    // The first and last keys. Require a non-empty set. Time: O(1)
    const Key& front() const { return store_.entries().front(); }
    // Time: O(1)
    const Key& back() const { return store_.entries().back(); }

    // Time: O(1)
    [[nodiscard]] bool empty() const noexcept { return store_.empty(); }
    // Time: O(1)
    size_type size() const noexcept { return store_.size(); }
    // The most keys the Index type can address. Time: O(1)
    static constexpr size_type max_size() noexcept { return Store::max_size() + 1; }
    // Keys held before the next reallocation or rehash. Time: O(1)
    size_type capacity() const noexcept { return store_.capacity(); }
    // Time: O(1)
    double load_factor() const noexcept { return store_.load_factor(); }

    // Removes all keys, keeping the allocations. Time: O(n + slot count)
    void clear() noexcept { store_.clear(); }
    // Makes room for `count` keys in total. Time: O(n) if it reallocates, O(1) otherwise
    void reserve(size_type count) { store_.reserve(count); }
    // Time: O(n * m)
    void shrink_to_fit() { store_.shrink_to_fit(); }
    // Time: O(1)
    void swap(IndexSet& other) noexcept { store_.swap(other.store_); }

    // Appends a copy of `key` unless it is present. Time: O(m) expected, amortized
    std::pair<iterator, bool> insert(const Key& key) {
        return append(key, [&key](auto& keys) { keys.push_back(key); });
    }
    // Time: O(m) expected, amortized
    std::pair<iterator, bool> insert(Key&& key) {
        return append(key, [&key](auto& keys) { keys.push_back(std::move(key)); });
    }
    // Time: O(n * m) expected for n keys
    template <std::input_iterator It, std::sentinel_for<It> Sentinel>
    void insert(It first, Sentinel last) {
        for (; first != last; ++first) { emplace(*first); }
    }
    // Time: O(n * m) expected
    void insert(std::initializer_list<Key> init) { insert(init.begin(), init.end()); }
    // Time: O(n * m) expected
    template <std::ranges::input_range R>
        requires std::constructible_from<Key, std::ranges::range_reference_t<R>>
    void insert_range(R&& range) {
        for (auto&& key : range) { emplace(std::forward<decltype(key)>(key)); }
    }
    // Builds a temporary key from `args` and appends it unless it is present. Time: O(m) expected, amortized
    template <class... Args>
    std::pair<iterator, bool> emplace(Args&&... args) {
        if constexpr (sizeof...(Args) == 1 && (std::is_same_v<std::remove_cvref_t<Args>, Key> && ...)) {
            return insert(std::forward<Args>(args)...);
        } else {
            return insert(Key(std::forward<Args>(args)...));
        }
    }

    // The position of `key` in insertion order, or nullopt. Time: O(m) expected
    std::optional<size_type> get_index(const Key& key) const { return position_of(key); }
    // Heterogeneous form, enabled when Hash and KeyEq are transparent. Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    std::optional<size_type> get_index(const K& key) const {
        return position_of(key);
    }
    // Time: O(m) expected
    iterator find(const Key& key) const { return iterator_at(store_.find_index(key)); }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    iterator find(const K& key) const {
        return iterator_at(store_.find_index(key));
    }
    // Time: O(m) expected
    bool contains(const Key& key) const { return store_.find_index(key) != Store::kNpos; }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    bool contains(const K& key) const {
        return store_.find_index(key) != Store::kNpos;
    }
    // 0 or 1. Time: O(m) expected
    size_type count(const Key& key) const { return contains(key) ? 1 : 0; }

    // Removes `key` by moving the last key into its place (the order changes). Returns how many were removed.
    // Requires nothrow move assignment of the key. Time: O(m) expected
    size_type swap_erase(const Key& key) { return erase_with(key, true); }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    size_type swap_erase(const K& key) {
        return erase_with(key, true);
    }
    // Removes the key at `position` the same way; throws std::out_of_range past the end. Time: O(1) expected
    void swap_erase_at(size_type position) {
        check_position(position);
        store_.swap_erase_at(position);
    }
    // Removes `key`, keeping the order of the others. Returns how many were removed. Time: O(n)
    size_type shift_erase(const Key& key) { return erase_with(key, false); }
    // Time: O(n)
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    size_type shift_erase(const K& key) {
        return erase_with(key, false);
    }
    // Time: O(n)
    void shift_erase_at(size_type position) {
        check_position(position);
        store_.shift_erase_at(position);
    }
    // Removes the last key. The set must not be empty. Time: O(1) expected
    void pop_back() { store_.pop_back(); }
    // Removes the keys for which `predicate(key)` is true, keeping the order. Returns the count.
    // Time: O(n * m) (rebuilds the table)
    template <class Pred>
    size_type erase_if(Pred&& predicate) {
        return store_.erase_if(std::forward<Pred>(predicate));
    }

    // True if both sets hold the same keys, regardless of order. Time: O(n * m) expected
    friend bool operator==(const IndexSet& a, const IndexSet& b) {
        if (a.size() != b.size()) { return false; }
        return std::all_of(a.begin(), a.end(), [&b](const Key& key) { return b.contains(key); });
    }
    // Time: O(1)
    friend void swap(IndexSet& a, IndexSet& b) noexcept { a.swap(b); }

private:
    template <class K, class Make>
    std::pair<iterator, bool> append(const K& key, Make&& make) {
        const auto [position, inserted] = store_.find_or_append(key, std::forward<Make>(make));
        return {store_.entries().begin() + static_cast<difference_type>(position), inserted};
    }

    iterator iterator_at(std::size_t position) const {
        return position == Store::kNpos ? end() : begin() + static_cast<difference_type>(position);
    }

    template <class K>
    std::optional<size_type> position_of(const K& key) const {
        const std::size_t position = store_.find_index(key);
        return position == Store::kNpos ? std::nullopt : std::optional<size_type>(position);
    }

    template <class K>
    size_type erase_with(const K& key, bool swap) {
        const std::size_t position = store_.find_index(key);
        if (position == Store::kNpos) { return 0; }
        if (swap) {
            store_.swap_erase_at(position);
        } else {
            store_.shift_erase_at(position);
        }
        return 1;
    }

    void check_position(size_type position) const {
        if (position >= size()) { throw std::out_of_range("ht::IndexSet: position out of range"); }
    }

    Store store_;
};

}  // namespace ht

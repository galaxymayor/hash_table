#pragma once
// ht::IndexMap: an insertion-ordered hash map. Entries live contiguously in a std::vector; a compact table stores only
// their positions. See docs/SPEC.md section 7.2.

#include "ht/concepts.hpp"
#include "ht/detail/index_store.hpp"
#include "ht/hash/hashers.hpp"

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
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace ht {

namespace detail {

// Whether an IndexMap or IndexSet stores each entry's hash by default: not for integers, enums and pointers, whose
// hash is cheaper to recompute than the 8 bytes per entry cost to read.
template <class Key>
inline constexpr bool default_store_hash_v =
    !(std::is_integral_v<Key> || std::is_enum_v<Key> || std::is_pointer_v<Key>);

// The key of a map entry.
struct PairFirst {
    template <class P>
    const auto& operator()(const P& entry) const noexcept {
        return entry.first;
    }
};

}  // namespace detail

// Hash map that keeps its entries in insertion order in one contiguous std::vector of std::pair<Key, Value>, and
// finds them through an IndexTable. Iteration is a plain vector iteration (random access, fast, and the same order in
// every process, whatever the hasher). Lookup costs a table probe plus one access to the entry.
//   Index      type of the stored positions (std::uint16_t, std::uint32_t or std::uint64_t); inserting more than
//              numeric_limits<Index>::max() + 1 entries throws std::length_error
//   StoreHash  keep each entry's hash in a parallel vector, so growing the table never calls the hasher or touches the
//              keys; the default is false for integer, enum and pointer keys and true otherwise
// Keys must not be modified through iterators or entry references: the table would no longer find the entry. Values
// may be. Erasure is explicit about its cost: swap_erase* is O(1) and moves the last entry into the hole;
// shift_erase* is O(n) and keeps the order; there is no plain `erase`. Pointers, references and iterators into the
// entries are invalidated when an insertion reallocates the vector; positions stay valid until an erase.
// Time: O(1) expected per lookup or append; see each member (m = cost of hashing and comparing one key, n = entries)
// Space: O(n); one entry plus sizeof(Index) + 1 bytes (+ 8 with StoreHash) per entry, and slack for the load factor
template <class Key, class Value, class Hash = DefaultHash<Key>, class KeyEq = std::equal_to<Key>,
          class Index = std::uint32_t, bool StoreHash = detail::default_store_hash_v<Key>,
          class Alloc = std::allocator<std::pair<Key, Value>>, class Probe = probe::Triangular,
          class Width = GroupWidth<16>, class Load = DefaultLoadPolicy<Width::value>>
class IndexMap {
    using Entry = std::pair<Key, Value>;
    using Store =
        detail::IndexStore<Entry, detail::PairFirst, Hash, KeyEq, Index, StoreHash, Alloc, Probe, Width, Load>;
    static constexpr bool kTransparent = Transparent<Hash> && Transparent<KeyEq>;

public:
    using key_type = Key;
    using mapped_type = Value;
    using value_type = Entry;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using hasher = Hash;
    using key_equal = KeyEq;
    using allocator_type = Alloc;
    using index_type = Index;
    using iterator = typename Store::entry_vector::iterator;
    using const_iterator = typename Store::entry_vector::const_iterator;
    using reverse_iterator = std::reverse_iterator<iterator>;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    // Time: O(1)
    IndexMap() = default;
    // An empty map with room for `min_elements`. Time: O(1), or O(min_elements) to allocate
    explicit IndexMap(size_type min_elements, const Hash& hash = Hash(), const KeyEq& equal = KeyEq(),
                      const Alloc& alloc = Alloc())
        : store_(min_elements, hash, equal, alloc) {}
    // An empty map using `alloc`. Time: O(1)
    explicit IndexMap(const Alloc& alloc) : store_(0, Hash(), KeyEq(), alloc) {}
    // Time: O(n * m) expected for n inserted entries
    template <std::input_iterator It, std::sentinel_for<It> Sentinel>
    IndexMap(It first, Sentinel last, size_type min_elements = 0, const Hash& hash = Hash(),
             const KeyEq& equal = KeyEq(), const Alloc& alloc = Alloc())
        : store_(min_elements, hash, equal, alloc) {
        insert(std::move(first), std::move(last));
    }
    // Time: O(n * m) expected
    IndexMap(std::initializer_list<value_type> init, size_type min_elements = 0, const Hash& hash = Hash(),
             const KeyEq& equal = KeyEq(), const Alloc& alloc = Alloc())
        : IndexMap(init.begin(), init.end(), min_elements, hash, equal, alloc) {}
    // Copies the entries and the table without rehashing. Time: O(n)  Space: O(n)
    IndexMap(const IndexMap&) = default;
    // Time: O(n)
    IndexMap(const IndexMap& other, const Alloc& alloc) : store_(other.store_, alloc) {}
    // Time: O(1)
    IndexMap(IndexMap&&) = default;
    IndexMap& operator=(const IndexMap&) = default;
    IndexMap& operator=(IndexMap&&) = default;
    // Replaces the contents. Time: O(n * m) expected
    IndexMap& operator=(std::initializer_list<value_type> init) {
        clear();
        insert(init.begin(), init.end());
        return *this;
    }
    ~IndexMap() = default;

    // Time: O(1)
    allocator_type get_allocator() const noexcept { return store_.get_allocator(); }
    // Time: O(1)
    hasher hash_function() const { return store_.hash_function(); }
    // Time: O(1)
    key_equal key_eq() const { return store_.key_eq(); }

    // Iterators over the entries in insertion order (std::vector iterators: random access). Do not modify keys.
    // Time: O(1)
    iterator begin() noexcept { return store_.entries().begin(); }
    // Time: O(1)
    const_iterator begin() const noexcept { return store_.entries().begin(); }
    // Time: O(1)
    iterator end() noexcept { return store_.entries().end(); }
    // Time: O(1)
    const_iterator end() const noexcept { return store_.entries().end(); }
    // Time: O(1)
    const_iterator cbegin() const noexcept { return begin(); }
    // Time: O(1)
    const_iterator cend() const noexcept { return end(); }
    // Time: O(1)
    reverse_iterator rbegin() noexcept { return reverse_iterator(end()); }
    // Time: O(1)
    reverse_iterator rend() noexcept { return reverse_iterator(begin()); }
    // Time: O(1)
    const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator(end()); }
    // Time: O(1)
    const_reverse_iterator rend() const noexcept { return const_reverse_iterator(begin()); }

    // The entries as a contiguous read-only span, in insertion order. Time: O(1)
    std::span<const value_type> entries() const noexcept { return {store_.entries().data(), store_.entries().size()}; }
    // The entry at `position`; throws std::out_of_range past the end. Time: O(1)
    const value_type& entry_at(size_type position) const { return store_.entries().at(position); }
    // The mapped value at `position`; throws std::out_of_range past the end. Time: O(1)
    Value& value_at(size_type position) { return store_.entries().at(position).second; }
    // Time: O(1)
    const Value& value_at(size_type position) const { return store_.entries().at(position).second; }
    // The first and last entries. Require a non-empty map. Time: O(1)
    const value_type& front() const { return store_.entries().front(); }
    // Time: O(1)
    const value_type& back() const { return store_.entries().back(); }

    // Time: O(1)
    [[nodiscard]] bool empty() const noexcept { return store_.empty(); }
    // Time: O(1)
    size_type size() const noexcept { return store_.size(); }
    // The most entries the Index type can address. Time: O(1)
    static constexpr size_type max_size() noexcept { return Store::max_size() + 1; }
    // Entries held before the next reallocation or rehash. Time: O(1)
    size_type capacity() const noexcept { return store_.capacity(); }
    // Time: O(1)
    double load_factor() const noexcept { return store_.load_factor(); }

    // Removes all entries, keeping the allocations. Time: O(n + slot count)
    void clear() noexcept { store_.clear(); }
    // Makes room for `count` entries in total. Time: O(n) if it reallocates, O(1) otherwise
    void reserve(size_type count) { store_.reserve(count); }
    // Time: O(n * m)
    void shrink_to_fit() { store_.shrink_to_fit(); }
    // Time: O(1)
    void swap(IndexMap& other) noexcept { store_.swap(other.store_); }

    // Appends a copy of `entry` unless the key is present. Time: O(m) expected, amortized
    std::pair<iterator, bool> insert(const value_type& entry) {
        return append(entry.first, [&entry](auto& entries) { entries.push_back(entry); });
    }
    // Time: O(m) expected, amortized
    std::pair<iterator, bool> insert(value_type&& entry) {
        return append(entry.first, [&entry](auto& entries) { entries.push_back(std::move(entry)); });
    }
    // Inserts anything an entry can be constructed from. Time: O(m) expected, amortized
    template <class P>
        requires(std::is_constructible_v<value_type, P &&> && !std::is_same_v<std::remove_cvref_t<P>, value_type>)
    std::pair<iterator, bool> insert(P&& entry) {
        return emplace(std::forward<P>(entry));
    }
    // Time: O(n * m) expected for n entries
    template <std::input_iterator It, std::sentinel_for<It> Sentinel>
    void insert(It first, Sentinel last) {
        for (; first != last; ++first) { emplace(*first); }
    }
    // Time: O(n * m) expected
    void insert(std::initializer_list<value_type> init) { insert(init.begin(), init.end()); }
    // Time: O(n * m) expected
    template <std::ranges::input_range R>
        requires std::constructible_from<value_type, std::ranges::range_reference_t<R>>
    void insert_range(R&& range) {
        for (auto&& entry : range) { emplace(std::forward<decltype(entry)>(entry)); }
    }
    // Builds a temporary entry from `args` and appends it unless the key is present. Prefer try_emplace.
    // Time: O(m) expected, amortized
    template <class... Args>
    std::pair<iterator, bool> emplace(Args&&... args) {
        value_type temporary(std::forward<Args>(args)...);
        return append(temporary.first, [&temporary](auto& entries) { entries.push_back(std::move(temporary)); });
    }
    // Appends an entry built in place unless the key is present, in which case `args` are not used.
    // Time: O(m) expected, amortized
    template <class... Args>
    std::pair<iterator, bool> try_emplace(const Key& key, Args&&... args) {
        return append(key, [&](auto& entries) {
            entries.emplace_back(std::piecewise_construct, std::forward_as_tuple(key),
                                 std::forward_as_tuple(std::forward<Args>(args)...));
        });
    }
    // Time: O(m) expected, amortized
    template <class... Args>
    std::pair<iterator, bool> try_emplace(Key&& key, Args&&... args) {
        return append(key, [&](auto& entries) {
            entries.emplace_back(std::piecewise_construct, std::forward_as_tuple(std::move(key)),
                                 std::forward_as_tuple(std::forward<Args>(args)...));
        });
    }
    // Assigns `value` to the entry for `key`, appending it if absent. Time: O(m) expected, amortized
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

    // The mapped value for `key`, default-constructed and appended if absent. Time: O(m) expected, amortized
    Value& operator[](const Key& key) { return try_emplace(key).first->second; }
    // Time: O(m) expected, amortized
    Value& operator[](Key&& key) { return try_emplace(std::move(key)).first->second; }
    // The mapped value for `key`; throws std::out_of_range if absent. Time: O(m) expected
    Value& at(const Key& key) {
        Value* value = get(key);
        if (value == nullptr) { throw std::out_of_range("ht::IndexMap::at: key not found"); }
        return *value;
    }
    // Time: O(m) expected
    const Value& at(const Key& key) const {
        const Value* value = get(key);
        if (value == nullptr) { throw std::out_of_range("ht::IndexMap::at: key not found"); }
        return *value;
    }

    // Pointer to the mapped value for `key`, or nullptr. Invalidated like an iterator. Time: O(m) expected
    Value* get(const Key& key) { return get_impl(*this, key); }
    // Time: O(m) expected
    const Value* get(const Key& key) const { return get_impl(*this, key); }
    // Heterogeneous forms, enabled when Hash and KeyEq are transparent. Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    Value* get(const K& key) {
        return get_impl(*this, key);
    }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    const Value* get(const K& key) const {
        return get_impl(*this, key);
    }
    // The position of the entry for `key` in insertion order, or nullopt. Time: O(m) expected
    std::optional<size_type> get_index(const Key& key) const { return position_of(key); }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    std::optional<size_type> get_index(const K& key) const {
        return position_of(key);
    }

    // Time: O(m) expected
    iterator find(const Key& key) { return iterator_at(store_.find_index(key)); }
    // Time: O(m) expected
    const_iterator find(const Key& key) const { return iterator_at(store_.find_index(key)); }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    iterator find(const K& key) {
        return iterator_at(store_.find_index(key));
    }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    const_iterator find(const K& key) const {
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

    // Removes the entry for `key` by moving the last entry into its place (the order changes). Returns how many were
    // removed. Requires nothrow move assignment of the entry. Time: O(m) expected
    size_type swap_erase(const Key& key) { return erase_with(key, true); }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    size_type swap_erase(const K& key) {
        return erase_with(key, true);
    }
    // Removes the entry at `position` the same way; throws std::out_of_range past the end. Time: O(1) expected
    void swap_erase_at(size_type position) {
        check_position(position);
        store_.swap_erase_at(position);
    }
    // Removes the entry for `key`, keeping the order of the others. Returns how many were removed.
    // Time: O(n) (moves the later entries and renumbers the table)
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
    // Removes the last entry. The map must not be empty. Time: O(1) expected
    void pop_back() { store_.pop_back(); }
    // Removes the entries for which `predicate(entry)` is true, keeping the order. Returns the count.
    // Time: O(n * m) (rebuilds the table)
    template <class Pred>
    size_type erase_if(Pred&& predicate) {
        return store_.erase_if(std::forward<Pred>(predicate));
    }

    // True if both maps hold the same keys with equal mapped values, regardless of order. Time: O(n * m) expected
    friend bool operator==(const IndexMap& a, const IndexMap& b) {
        if (a.size() != b.size()) { return false; }
        for (const value_type& entry : a) {
            const Value* other = b.get(entry.first);
            if (other == nullptr || !(*other == entry.second)) { return false; }
        }
        return true;
    }
    // Time: O(1)
    friend void swap(IndexMap& a, IndexMap& b) noexcept { a.swap(b); }

private:
    template <class K, class Make>
    std::pair<iterator, bool> append(const K& key, Make&& make) {
        const auto [position, inserted] = store_.find_or_append(key, std::forward<Make>(make));
        return {store_.entries().begin() + static_cast<difference_type>(position), inserted};
    }

    iterator iterator_at(std::size_t position) {
        return position == Store::kNpos ? end() : begin() + static_cast<difference_type>(position);
    }
    const_iterator iterator_at(std::size_t position) const {
        return position == Store::kNpos ? end() : begin() + static_cast<difference_type>(position);
    }

    template <class Self, class K>
    static auto get_impl(Self& self, const K& key) -> std::conditional_t<std::is_const_v<Self>, const Value*, Value*> {
        const std::size_t position = self.store_.find_index(key);
        return position == Store::kNpos ? nullptr : std::addressof(self.store_.entries()[position].second);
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
        if (position >= size()) { throw std::out_of_range("ht::IndexMap: position out of range"); }
    }

    Store store_;
};

}  // namespace ht

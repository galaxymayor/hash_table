#pragma once
// ht::InsertOnlyMap: a hash map that never erases single entries. It is meant for caches and interning tables.

#include "ht/flat_map.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace ht {

// Insert-only hash map. There is no erase, so the table never holds tombstones: lookups stop at the first EMPTY slot
// in the shortest possible time, and no in-place purge ever runs. Entries are stored in the slots like FlatMap, so a
// successful `try_emplace` may move every entry and pointers, references and iterators taken earlier become invalid.
// Lookups return pointers to the mapped value, which matches quizerlib2's `qz::util::FlatMap`: `find(key)` is a
// `Value*` (or nullptr) and `try_emplace(key, value)` returns `{Value*, inserted}`. `clear()` removes everything.
// Template parameters as for FlatMap. A transparent Hash and KeyEq enable lookups by other key types.
// Time: lookups and insertions are O(m) expected (m is the cost of hashing and comparing one key), O(n * m) when an
// insertion grows the table; amortized O(m)
// Space: O(n)
template <class Key, class Value, class Hash = DefaultHash<Key>, class KeyEq = std::equal_to<Key>,
          class Alloc = std::allocator<std::pair<const Key, Value>>, class Probe = probe::Triangular,
          class Width = GroupWidth<16>, class Load = DefaultLoadPolicy<Width::value>>
class InsertOnlyMap {
    using Map = FlatMap<Key, Value, Hash, KeyEq, Alloc, Probe, Width, Load>;
    static constexpr bool kTransparent = Transparent<Hash> && Transparent<KeyEq>;

public:
    using key_type = Key;
    using mapped_type = Value;
    using value_type = std::pair<const Key, Value>;
    using size_type = std::size_t;
    using hasher = Hash;
    using key_equal = KeyEq;
    using allocator_type = Alloc;
    using iterator = typename Map::iterator;
    using const_iterator = typename Map::const_iterator;

    // Time: O(1)
    InsertOnlyMap() = default;
    // An empty map with room for `min_elements`. Time: O(1), or O(min_elements) to allocate
    explicit InsertOnlyMap(size_type min_elements, const Hash& hash = Hash(), const KeyEq& equal = KeyEq(),
                           const Alloc& alloc = Alloc())
        : map_(min_elements, hash, equal, alloc) {}
    // An empty map using `alloc`. Time: O(1)
    explicit InsertOnlyMap(const Alloc& alloc) : map_(alloc) {}

    // Time: O(1)
    allocator_type get_allocator() const noexcept { return map_.get_allocator(); }
    // Time: O(1)
    [[nodiscard]] bool empty() const noexcept { return map_.empty(); }
    // Time: O(1)
    size_type size() const noexcept { return map_.size(); }
    // The number of entries the map holds before it next rehashes. Time: O(1)
    size_type capacity() const noexcept { return map_.capacity(); }
    // Time: O(1)
    double load_factor() const noexcept { return map_.load_factor(); }

    // Time: O(1) amortized
    iterator begin() noexcept { return map_.begin(); }
    // Time: O(1) amortized
    const_iterator begin() const noexcept { return map_.begin(); }
    // Time: O(1)
    iterator end() noexcept { return map_.end(); }
    // Time: O(1)
    const_iterator end() const noexcept { return map_.end(); }

    // The mapped value for `key`, or nullptr. Time: O(m) expected
    Value* find(const Key& key) { return map_.get(key); }
    // Time: O(m) expected
    const Value* find(const Key& key) const { return map_.get(key); }
    // Heterogeneous form, enabled when Hash and KeyEq are transparent. Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    Value* find(const K& key) {
        return map_.get(key);
    }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    const Value* find(const K& key) const {
        return map_.get(key);
    }
    // Time: O(m) expected
    bool contains(const Key& key) const { return map_.contains(key); }
    // Time: O(m) expected
    template <class K>
        requires(kTransparent && !std::is_same_v<K, Key>)
    bool contains(const K& key) const {
        return map_.contains(key);
    }

    // Inserts `value` under `key` unless the key is present. Returns the stored value and whether it was inserted.
    // May move every entry. Time: O(m) expected, amortized
    std::pair<Value*, bool> try_emplace(const Key& key, Value value = Value{}) {
        auto result = map_.try_emplace(key, std::move(value));
        return {std::addressof(result.first->second), result.second};
    }
    // Time: O(m) expected, amortized
    std::pair<Value*, bool> try_emplace(Key&& key, Value value = Value{}) {
        auto result = map_.try_emplace(std::move(key), std::move(value));
        return {std::addressof(result.first->second), result.second};
    }
    // The mapped value for `key`, default-constructed and inserted if absent. Time: O(m) expected, amortized
    Value& operator[](const Key& key) { return map_[key]; }

    // Makes room for `count` entries in total. Time: O(n * m) if it rehashes, O(1) otherwise
    void reserve(size_type count) { map_.reserve(count); }
    // Removes every entry, keeping the allocation. Time: O(slot count)
    void clear() noexcept { map_.clear(); }
    // Time: O(1)
    void swap(InsertOnlyMap& other) noexcept(noexcept(std::declval<Map&>().swap(std::declval<Map&>()))) {
        map_.swap(other.map_);
    }
    // Time: O(1)
    friend void swap(InsertOnlyMap& a, InsertOnlyMap& b) noexcept(noexcept(a.swap(b))) { a.swap(b); }

private:
    Map map_;
};

}  // namespace ht

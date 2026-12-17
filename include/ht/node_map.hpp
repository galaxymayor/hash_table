#pragma once
// ht::NodeMap and ht::NodeSet: hash containers whose elements never move. See docs/SPEC.md section 7.3.

#include "ht/flat_map.hpp"
#include "ht/flat_set.hpp"
#include "ht/hash/hashers.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <stdexcept>
#include <utility>

namespace ht {

// Hash map whose values are individually heap-allocated, so a pointer or reference to a value stays valid across
// insertions, rehashes and erasure of other keys (only erasing that key invalidates it). Keys are stored in the table
// and do move on rehash. The cost over FlatMap is one allocation and one extra indirection per element; prefer
// FlatMap unless stable addresses matter. Iteration uses for_each.
// Time: O(1) expected per operation, unless noted
// Space: O(n) plus one allocation per value
template <class Key, class Value, class Hash = DefaultHash<Key>, class KeyEq = std::equal_to<Key>>
class NodeMap {
public:
    using key_type = Key;
    using mapped_type = Value;

    // Time: O(1)
    NodeMap() = default;

    // Pointer to the value for `key`, or nullptr. Time: O(1) expected
    Value* get(const Key& key) const {
        const auto* node = map_.get(key);
        return node == nullptr ? nullptr : node->get();
    }
    // Time: O(1) expected
    bool contains(const Key& key) const { return map_.contains(key); }
    // The value for `key`; throws std::out_of_range if absent. Time: O(1) expected
    Value& at(const Key& key) const {
        Value* value = get(key);
        if (value == nullptr) { throw std::out_of_range("ht::NodeMap::at: key not found"); }
        return *value;
    }
    // Inserts `key` with a value built from `args` unless present; `args` are used only on insertion. Returns the
    // value's stable address and whether it was inserted. Strong guarantee. Time: O(1) expected, amortized
    template <class... Args>
    std::pair<Value*, bool> try_emplace(const Key& key, Args&&... args) {
        if (Value* existing = get(key)) { return {existing, false}; }
        auto node = std::make_unique<Value>(std::forward<Args>(args)...);
        Value* address = node.get();
        map_.try_emplace(key, std::move(node));
        return {address, true};
    }
    // The value for `key`, default-constructed if absent. Time: O(1) expected, amortized
    Value& operator[](const Key& key) { return *try_emplace(key).first; }
    // Removes `key`, destroying its value; returns how many were removed. Time: O(1) expected
    std::size_t erase(const Key& key) { return map_.erase(key); }
    // Time: O(1)
    std::size_t size() const noexcept { return map_.size(); }
    // Time: O(1)
    [[nodiscard]] bool empty() const noexcept { return map_.empty(); }
    // Time: O(n)
    void clear() noexcept { map_.clear(); }
    // Time: O(n) if it reallocates, O(1) otherwise
    void reserve(std::size_t count) { map_.reserve(count); }
    // Calls `visit(key, value)` for every entry in table order. Time: O(slot count)
    template <class Visit>
    void for_each(Visit&& visit) const {
        for (const auto& entry : map_) { visit(entry.first, *entry.second); }
    }

private:
    FlatMap<Key, std::unique_ptr<Value>, Hash, KeyEq> map_;
};

namespace detail {

// Hashes and compares node pointers by the key they own, and plain keys directly (heterogeneous lookup).
template <class Key, class Hash>
struct NodeKeyHash {
    using is_transparent = void;
    std::size_t operator()(const std::unique_ptr<Key>& node) const { return hash(*node); }
    std::size_t operator()(const Key& key) const { return hash(key); }
    HT_NO_UNIQUE_ADDRESS Hash hash{};
};

template <class Key, class KeyEq>
struct NodeKeyEq {
    using is_transparent = void;
    bool operator()(const std::unique_ptr<Key>& a, const std::unique_ptr<Key>& b) const { return equal(*a, *b); }
    bool operator()(const std::unique_ptr<Key>& a, const Key& b) const { return equal(*a, b); }
    bool operator()(const Key& a, const std::unique_ptr<Key>& b) const { return equal(a, *b); }
    HT_NO_UNIQUE_ADDRESS KeyEq equal{};
};

}  // namespace detail

// Hash set whose keys are individually heap-allocated, so a pointer or reference to a key stays valid until that key
// is erased. Iteration uses for_each.
// Time: O(1) expected per operation, unless noted
// Space: O(n) plus one allocation per key
template <class Key, class Hash = DefaultHash<Key>, class KeyEq = std::equal_to<Key>>
class NodeSet {
public:
    using key_type = Key;

    // Time: O(1)
    NodeSet() = default;

    // Inserts `key` unless present. Returns its stable address and whether it was inserted. Strong guarantee.
    // Time: O(1) expected, amortized
    std::pair<const Key*, bool> insert(Key key) {
        if (const Key* existing = get(key)) { return {existing, false}; }
        auto node = std::make_unique<Key>(std::move(key));
        const Key* address = node.get();
        set_.insert(std::move(node));
        return {address, true};
    }
    // The stored key equal to `key`, or nullptr. Time: O(1) expected
    const Key* get(const Key& key) const {
        const auto it = set_.find(key);
        return it == set_.end() ? nullptr : it->get();
    }
    // Time: O(1) expected
    bool contains(const Key& key) const { return set_.contains(key); }
    // Removes `key`, destroying it; returns how many were removed. Time: O(1) expected
    std::size_t erase(const Key& key) { return set_.erase(key); }
    // Time: O(1)
    std::size_t size() const noexcept { return set_.size(); }
    // Time: O(1)
    [[nodiscard]] bool empty() const noexcept { return set_.empty(); }
    // Time: O(n)
    void clear() noexcept { set_.clear(); }
    // Time: O(n) if it reallocates, O(1) otherwise
    void reserve(std::size_t count) { set_.reserve(count); }
    // Calls `visit(key)` for every key in table order. Time: O(slot count)
    template <class Visit>
    void for_each(Visit&& visit) const {
        for (const auto& node : set_) { visit(*node); }
    }

private:
    FlatSet<std::unique_ptr<Key>, detail::NodeKeyHash<Key, Hash>, detail::NodeKeyEq<Key, KeyEq>> set_;
};

}  // namespace ht

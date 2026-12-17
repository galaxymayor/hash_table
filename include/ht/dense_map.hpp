#pragma once
// ht::DenseMap: map from small unsigned integers, direct-indexed. See docs/SPEC.md section 7.3.

#include "ht/flat_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace ht {

// Map from an unsigned integer key to `Value`. Keys below `dense_limit` index a vector directly (no hashing, one
// memory access); larger keys go to an overflow FlatMap. The dense vector grows on demand up to the largest dense key
// used, so choose `dense_limit` as the largest memory you accept: about (sizeof(Value) + alignment) * dense_limit.
// Pointers to values are invalidated by insertions (vector growth or rehash).
// Time: O(1) expected per operation on one key, unless noted
// Space: O(min(max dense key, dense_limit) + overflow entries)
template <class Value, class Key = std::uint32_t>
class DenseMap {
    static_assert(std::is_unsigned_v<Key>, "DenseMap keys must be unsigned integers");

public:
    using key_type = Key;
    using mapped_type = Value;

    // Time: O(1)
    explicit DenseMap(Key dense_limit = Key{1} << 16) : limit_(dense_limit) {}

    // Pointer to the value for `key`, or nullptr. Time: O(1) expected
    Value* get(Key key) {
        if (key < limit_) { return key < dense_.size() && dense_[key] ? std::addressof(*dense_[key]) : nullptr; }
        return overflow_.get(key);
    }
    // Time: O(1) expected
    const Value* get(Key key) const { return const_cast<DenseMap*>(this)->get(key); }
    // Time: O(1) expected
    bool contains(Key key) const { return get(key) != nullptr; }

    // Inserts `key` with a value built from `args` unless present; returns the value and whether it was inserted.
    // Time: O(1) expected, amortized (a dense insertion may grow the vector)
    template <class... Args>
    std::pair<Value*, bool> try_emplace(Key key, Args&&... args) {
        if (key >= limit_) {
            const auto [it, inserted] = overflow_.try_emplace(key, std::forward<Args>(args)...);
            return {std::addressof(it->second), inserted};
        }
        if (key >= dense_.size()) {
            dense_.reserve(std::max<std::size_t>(std::size_t{key} + 1, dense_.size() * 2));
            dense_.resize(std::size_t{key} + 1);
        }
        auto& slot = dense_[key];
        if (slot) { return {std::addressof(*slot), false}; }
        slot.emplace(std::forward<Args>(args)...);
        ++dense_count_;
        return {std::addressof(*slot), true};
    }
    // The value for `key`, default-constructed if absent. Time: O(1) expected, amortized
    Value& operator[](Key key) { return *try_emplace(key).first; }
    // Time: O(1) expected, amortized
    Value& insert_or_assign(Key key, Value value) {
        const auto [slot, inserted] = try_emplace(key, value);
        if (!inserted) { *slot = std::move(value); }
        return *slot;
    }
    // Removes `key`; returns how many were removed. Time: O(1) expected
    std::size_t erase(Key key) {
        if (key >= limit_) { return overflow_.erase(key); }
        if (key < dense_.size() && dense_[key]) {
            dense_[key].reset();
            --dense_count_;
            return 1;
        }
        return 0;
    }
    // Time: O(1)
    std::size_t size() const noexcept { return dense_count_ + overflow_.size(); }
    // Time: O(1)
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }
    // Time: O(dense vector + overflow)
    void clear() noexcept {
        dense_.clear();
        dense_count_ = 0;
        overflow_.clear();
    }
    // Calls `visit(key, value)` for every entry: dense keys in ascending order, then overflow keys.
    // Time: O(dense vector size + n)
    template <class Visit>
    void for_each(Visit&& visit) {
        for (std::size_t i = 0; i < dense_.size(); ++i) {
            if (dense_[i]) { visit(static_cast<Key>(i), *dense_[i]); }
        }
        for (auto& entry : overflow_) { visit(entry.first, entry.second); }
    }
    // Time: O(dense vector size + n)
    template <class Visit>
    void for_each(Visit&& visit) const {
        for (std::size_t i = 0; i < dense_.size(); ++i) {
            if (dense_[i]) { visit(static_cast<Key>(i), std::as_const(*dense_[i])); }
        }
        for (const auto& entry : overflow_) { visit(entry.first, entry.second); }
    }

private:
    Key limit_;
    std::vector<std::optional<Value>> dense_;
    std::size_t dense_count_ = 0;
    FlatMap<Key, Value> overflow_;
};

}  // namespace ht

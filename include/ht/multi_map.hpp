#pragma once
// ht::MultiMap: groups values by key. See docs/SPEC.md section 7.3.

#include "ht/hash/hashers.hpp"
#include "ht/index_map.hpp"

#include <cstddef>
#include <functional>
#include <utility>
#include <vector>

namespace ht {

// Maps each key to a std::vector of values, in insertion order of keys (an IndexMap underneath):
// `groups[key].push_back(x)` or `add(key, x)`. Values of one key keep their insertion order.
// Time: O(1) expected per operation on one key, unless noted
// Space: O(keys + values)
template <class Key, class Value, class Hash = DefaultHash<Key>, class KeyEq = std::equal_to<Key>>
class MultiMap {
public:
    using group_type = std::vector<Value>;
    using map_type = IndexMap<Key, group_type, Hash, KeyEq>;
    using const_iterator = typename map_type::const_iterator;

    // Time: O(1)
    MultiMap() = default;

    // The group for `key`, created empty if absent. Time: O(1) expected, amortized
    group_type& operator[](const Key& key) { return map_.try_emplace(key).first->second; }
    // Appends `value` to the group of `key`. Time: O(1) expected, amortized
    void add(const Key& key, Value value) { (*this)[key].push_back(std::move(value)); }
    // The group for `key`, or nullptr. Time: O(1) expected
    const group_type* get(const Key& key) const { return map_.get(key); }
    // Number of values stored under `key`. Time: O(1) expected
    std::size_t count(const Key& key) const {
        const group_type* group = map_.get(key);
        return group == nullptr ? 0 : group->size();
    }
    // Time: O(1) expected
    bool contains(const Key& key) const { return map_.contains(key); }
    // Removes the whole group of `key` in O(1), moving the last group into its place (key order changes).
    // Time: O(1) expected plus the cost of destroying the group
    std::size_t swap_erase(const Key& key) { return map_.swap_erase(key); }
    // Removes the whole group of `key`, keeping the order of the other keys. Time: O(keys)
    std::size_t shift_erase(const Key& key) { return map_.shift_erase(key); }
    // Number of keys. Time: O(1)
    std::size_t size() const noexcept { return map_.size(); }
    // Time: O(1)
    [[nodiscard]] bool empty() const noexcept { return map_.empty(); }
    // Time: O(keys + values)
    void clear() noexcept { map_.clear(); }
    // Total number of values over all keys. Time: O(keys)
    std::size_t total_values() const {
        std::size_t sum = 0;
        for (const auto& entry : map_) { sum += entry.second.size(); }
        return sum;
    }
    // Iterate (key, group) pairs in key insertion order. Time: O(1)
    const_iterator begin() const noexcept { return map_.begin(); }
    // Time: O(1)
    const_iterator end() const noexcept { return map_.end(); }

private:
    map_type map_;
};

}  // namespace ht

#pragma once
// ht::Counter: counts occurrences of keys. See docs/SPEC.md section 7.3.

#include "ht/flat_map.hpp"
#include "ht/hash/hashers.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <utility>
#include <vector>

namespace ht {

// Multiset-like counter: `counter[key]++`, `add`, `get`, `total`, `most_common`. A key that was never counted reads
// as zero and is not stored by `get`.
// Time: O(1) expected per count update or read, unless noted
// Space: O(n) for n distinct keys
template <class Key, class Count = std::size_t, class Hash = DefaultHash<Key>, class KeyEq = std::equal_to<Key>>
class Counter {
public:
    using map_type = FlatMap<Key, Count, Hash, KeyEq>;
    using value_type = typename map_type::value_type;
    using iterator = typename map_type::const_iterator;

    // Time: O(1)
    Counter() = default;

    // The count for `key`, created as zero if absent, for `counter[key]++`. Time: O(1) expected, amortized
    Count& operator[](const Key& key) { return map_.try_emplace(key).first->second; }
    // Adds `amount` to the count of `key`. Time: O(1) expected, amortized
    void add(const Key& key, Count amount = 1) { map_.try_emplace(key).first->second += amount; }
    // The count for `key`; zero if absent. Time: O(1) expected
    Count get(const Key& key) const {
        const Count* count = map_.get(key);
        return count == nullptr ? Count{} : *count;
    }
    // Time: O(1) expected
    bool contains(const Key& key) const { return map_.contains(key); }
    // Forgets `key`; returns how many were removed. Time: O(1) expected
    std::size_t erase(const Key& key) { return map_.erase(key); }
    // Number of distinct keys. Time: O(1)
    std::size_t size() const noexcept { return map_.size(); }
    // Time: O(1)
    [[nodiscard]] bool empty() const noexcept { return map_.empty(); }
    // Time: O(n + slot count)
    void clear() noexcept { map_.clear(); }
    // Time: O(n) if it reallocates, O(1) otherwise
    void reserve(std::size_t count) { map_.reserve(count); }
    // Time: O(1)
    iterator begin() const noexcept { return map_.begin(); }
    // Time: O(1)
    iterator end() const noexcept { return map_.end(); }

    // The sum of all counts. Time: O(n)
    Count total() const {
        Count sum{};
        for (const auto& entry : map_) { sum += entry.second; }
        return sum;
    }

    // The `k` keys with the highest counts, highest first; ties come in an unspecified order.
    // Time: O(n log k)  Space: O(n)
    std::vector<std::pair<Key, Count>> most_common(std::size_t k) const {
        std::vector<std::pair<Key, Count>> entries(map_.begin(), map_.end());
        k = std::min(k, entries.size());
        std::partial_sort(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(k), entries.end(),
                          [](const auto& a, const auto& b) { return a.second > b.second; });
        entries.resize(k);
        return entries;
    }

private:
    map_type map_;
};

}  // namespace ht

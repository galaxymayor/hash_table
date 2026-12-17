#pragma once
// ht::BiMap: a one-to-one map searchable from both sides. See docs/SPEC.md section 7.3.

#include "ht/hash/hashers.hpp"
#include "ht/index_table.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ht {

// Set of (Left, Right) pairs in which every Left and every Right occurs at most once, with lookup in both directions.
// The pairs live in one std::vector (insertion order, until an erase moves the last pair into the hole); two
// IndexTables find a pair by its left or by its right value. Inserting more than numeric_limits<Index>::max() + 1
// pairs throws std::length_error. Pointers into the pairs are invalidated by insertion.
// Time: O(1) expected per operation, unless noted
// Space: O(n); one pair plus 2 * (sizeof(Index) + 1) bytes per slot, and slack for the load factor
template <class Left, class Right, class HashL = DefaultHash<Left>, class EqL = std::equal_to<Left>,
          class HashR = DefaultHash<Right>, class EqR = std::equal_to<Right>, class Index = std::uint32_t>
class BiMap {
public:
    using value_type = std::pair<Left, Right>;
    using const_iterator = typename std::vector<value_type>::const_iterator;

    // Time: O(1)
    BiMap() = default;

    // Adds the pair unless `left` or `right` is already present (then nothing changes). Returns whether it was
    // added. Strong guarantee. Time: O(1) expected, amortized
    bool insert(Left left, Right right) {
        if (find_left(left) || find_right(right)) { return false; }
        const std::size_t position = entries_.size();
        if (position > std::numeric_limits<Index>::max()) {
            throw std::length_error("ht::BiMap: too many entries for the index type");
        }
        entries_.emplace_back(std::move(left), std::move(right));
        const auto& entry = entries_.back();
        const std::size_t hl = hash_left_(entry.first);
        const std::size_t hr = hash_right_(entry.second);
        try {
            left_.insert(hl, static_cast<Index>(position), [this](Index i) { return hash_left_(entries_[i].first); });
            try {
                right_.insert(hr, static_cast<Index>(position),
                              [this](Index i) { return hash_right_(entries_[i].second); });
            } catch (...) {
                left_.erase(hl, static_cast<Index>(position));
                throw;
            }
        } catch (...) {
            entries_.pop_back();
            throw;
        }
        return true;
    }

    // The right value paired with `left`, or nullptr. Time: O(1) expected
    const Right* get_right(const Left& left) const {
        const auto position = find_left(left);
        return position ? &entries_[*position].second : nullptr;
    }
    // The left value paired with `right`, or nullptr. Time: O(1) expected
    const Left* get_left(const Right& right) const {
        const auto position = find_right(right);
        return position ? &entries_[*position].first : nullptr;
    }
    // Time: O(1) expected
    bool contains_left(const Left& left) const { return find_left(left).has_value(); }
    // Time: O(1) expected
    bool contains_right(const Right& right) const { return find_right(right).has_value(); }

    // Removes the pair whose left value is `left` (the last pair moves into its place). Returns whether one was
    // removed. Requires nothrow move assignment of the pair. Time: O(1) expected
    bool erase_left(const Left& left) {
        const auto position = find_left(left);
        if (!position) { return false; }
        erase_at(*position);
        return true;
    }
    // Time: O(1) expected
    bool erase_right(const Right& right) {
        const auto position = find_right(right);
        if (!position) { return false; }
        erase_at(*position);
        return true;
    }

    // Time: O(1)
    std::size_t size() const noexcept { return entries_.size(); }
    // Time: O(1)
    [[nodiscard]] bool empty() const noexcept { return entries_.empty(); }
    // Time: O(n + slot count)
    void clear() noexcept {
        entries_.clear();
        left_.clear();
        right_.clear();
    }
    // Iterate the pairs in storage order. Time: O(1)
    const_iterator begin() const noexcept { return entries_.begin(); }
    // Time: O(1)
    const_iterator end() const noexcept { return entries_.end(); }

private:
    std::optional<std::size_t> find_left(const Left& left) const {
        const auto found =
            left_.find(hash_left_(left), [&](Index i) { return equal_left_(left, entries_[i].first); });
        return found ? std::optional<std::size_t>(*found) : std::nullopt;
    }
    std::optional<std::size_t> find_right(const Right& right) const {
        const auto found =
            right_.find(hash_right_(right), [&](Index i) { return equal_right_(right, entries_[i].second); });
        return found ? std::optional<std::size_t>(*found) : std::nullopt;
    }

    void erase_at(std::size_t position) {
        const std::size_t last = entries_.size() - 1;
        left_.erase(hash_left_(entries_[position].first), static_cast<Index>(position));
        right_.erase(hash_right_(entries_[position].second), static_cast<Index>(position));
        if (position != last) {
            left_.rewrite(hash_left_(entries_[last].first), static_cast<Index>(last), static_cast<Index>(position));
            right_.rewrite(hash_right_(entries_[last].second), static_cast<Index>(last),
                           static_cast<Index>(position));
            entries_[position] = std::move(entries_[last]);
        }
        entries_.pop_back();
    }

    std::vector<value_type> entries_;
    IndexTable<Index> left_;
    IndexTable<Index> right_;
    HashL hash_left_{};
    HashR hash_right_{};
    EqL equal_left_{};
    EqR equal_right_{};
};

}  // namespace ht

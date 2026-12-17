#pragma once
// Load factor policy: how full a table may get before it grows, and when tombstones are purged in place.

#include <algorithm>
#include <cstddef>

namespace ht {

// Maximum load `Num/Den` of the slot count, and the in-place rehash margin `MarginNum/MarginDen`: when a full table
// holds at most `max load - margin` of its slots as live elements, the rest are tombstones and the table is rehashed
// at the same size instead of growing (docs/SPEC.md sections 5.1 and 5.3). The load must leave at least one slot
// empty, which max_size() guarantees.
// Time: O(1) for every member  Space: O(1)
template <std::size_t Num, std::size_t Den, std::size_t MarginNum = 3, std::size_t MarginDen = 32>
struct LoadPolicy {
    static_assert(Num < Den && Num > 0, "load factor must be in (0, 1)");
    static_assert(MarginDen > 0, "margin denominator must be positive");

    // The most elements a table with `slots` slots may hold: floor(slots * Num / Den), at least 1 less than slots.
    // Time: O(1)
    static constexpr std::size_t max_size(std::size_t slots) noexcept {
        const std::size_t scaled = slots / Den * Num + slots % Den * Num / Den;
        return std::min(scaled, slots == 0 ? std::size_t{0} : slots - 1);
    }

    // True if a table with `slots` slots and `size` live elements should purge tombstones in place rather than grow.
    // The margin is at least one slot, so the purge always frees room. Time: O(1)
    static constexpr bool prefer_in_place(std::size_t slots, std::size_t size) noexcept {
        const std::size_t margin = std::max<std::size_t>(1, slots / MarginDen * MarginNum + slots % MarginDen * MarginNum / MarginDen);
        const std::size_t limit = max_size(slots);
        return limit > margin && size <= limit - margin;
    }
};

namespace detail {

// Default maximum load per group width (docs/SPEC.md section 5.1).
template <unsigned Width>
struct DefaultLoad;
template <>
struct DefaultLoad<8> {
    using type = LoadPolicy<3, 4>;
};
template <>
struct DefaultLoad<16> {
    using type = LoadPolicy<7, 8>;
};
template <>
struct DefaultLoad<32> {
    using type = LoadPolicy<15, 16>;
};

}  // namespace detail

// The load policy a table uses for a group width when none is given.
template <unsigned Width>
using DefaultLoadPolicy = typename detail::DefaultLoad<Width>::type;

}  // namespace ht

#pragma once
// Probing strategies: the order in which a lookup visits groups of control bytes.
//
// A strategy `P` provides `P::Sequence<Width>`, constructed from the group-start hash bits `h1` and the table mask
// (capacity, always 2^k - 1). `offset()` is the position of the group to read; `next()` moves to the next group.
// A sequence must visit every group position of the ring (2^k positions, Width apart from the start) before repeating,
// so a lookup in a table that has an EMPTY slot always terminates.

#include <concepts>
#include <cstddef>
#include <cstdint>

namespace ht {

namespace probe {

// Triangular probing: the offsets from the start are Width * (1, 3, 6, 10, ...). Visits every group exactly once when
// the ring size is a power of two. The default strategy.
// Time: O(1) per step  Space: O(1)
struct Triangular {
    // Position state of one lookup. Time: O(1) per operation  Space: O(1)
    template <std::size_t Width>
    class Sequence {
    public:
        // Time: O(1)
        constexpr Sequence(std::size_t h1, std::size_t mask) noexcept : mask_(mask), offset_(h1 & mask) {}
        // Position of the current group, in [0, mask]. Time: O(1)
        constexpr std::size_t offset() const noexcept { return offset_; }
        // Moves to the next group. Time: O(1)
        constexpr void next() noexcept {
            index_ += Width;
            offset_ = (offset_ + index_) & mask_;
        }

    private:
        std::size_t mask_;
        std::size_t offset_;
        std::size_t index_ = 0;
    };
};

// Linear probing: the offsets from the start are Width * (1, 2, 3, ...). Best locality, but runs of full groups
// grow into each other (primary clustering).
// Time: O(1) per step  Space: O(1)
struct Linear {
    // Position state of one lookup. Time: O(1) per operation  Space: O(1)
    template <std::size_t Width>
    class Sequence {
    public:
        // Time: O(1)
        constexpr Sequence(std::size_t h1, std::size_t mask) noexcept : mask_(mask), offset_(h1 & mask) {}
        // Position of the current group, in [0, mask]. Time: O(1)
        constexpr std::size_t offset() const noexcept { return offset_; }
        // Moves to the next group. Time: O(1)
        constexpr void next() noexcept { offset_ = (offset_ + Width) & mask_; }

    private:
        std::size_t mask_;
        std::size_t offset_;
    };
};

// Quadratic probing with the hexagonal numbers: the offsets from the start are Width * (3, 10, 21, 36, ...), that is
// Width * (i + 2i^2). The polynomial i + 2i^2 has an odd linear and an even quadratic coefficient, which makes it a
// permutation modulo every power of two, so every group is visited. (Plain i^2 is not a permutation and would miss
// groups; Triangular, i(i+1)/2, is the other classic choice.)
// Time: O(1) per step  Space: O(1)
struct Quadratic {
    // Position state of one lookup. Time: O(1) per operation  Space: O(1)
    template <std::size_t Width>
    class Sequence {
    public:
        // Time: O(1)
        constexpr Sequence(std::size_t h1, std::size_t mask) noexcept : mask_(mask), offset_(h1 & mask) {}
        // Position of the current group, in [0, mask]. Time: O(1)
        constexpr std::size_t offset() const noexcept { return offset_; }
        // Moves to the next group. Time: O(1)
        constexpr void next() noexcept {
            offset_ = (offset_ + step_) & mask_;
            step_ += 4 * Width;
        }

    private:
        std::size_t mask_;
        std::size_t offset_;
        std::size_t step_ = 3 * Width;
    };
};

// Double hashing: the offsets from the start are multiples of Width * s, where the odd multiplier s is derived from the
// hash. An odd multiplier is coprime with the power-of-two group count, so every group is visited. Keys that start in
// the same group diverge afterwards, which breaks clustering at the price of locality (each step is a cache miss).
// Time: O(1) per step  Space: O(1)
struct DoubleHash {
    // Position state of one lookup. Time: O(1) per operation  Space: O(1)
    template <std::size_t Width>
    class Sequence {
    public:
        // Time: O(1)
        constexpr Sequence(std::size_t h1, std::size_t mask) noexcept
            : mask_(mask),
              offset_(h1 & mask),
              step_(Width * static_cast<std::size_t>(((static_cast<std::uint64_t>(h1) * 0x9E3779B97F4A7C15ULL) >> 32) | 1U)) {}
        // Position of the current group, in [0, mask]. Time: O(1)
        constexpr std::size_t offset() const noexcept { return offset_; }
        // Moves to the next group. Time: O(1)
        constexpr void next() noexcept { offset_ = (offset_ + step_) & mask_; }

    private:
        std::size_t mask_;
        std::size_t offset_;
        std::size_t step_;
    };
};

}  // namespace probe

// P is a probing strategy for groups of Width control bytes. Time: as P.
template <class P, std::size_t Width>
concept ProbeStrategy = requires(typename P::template Sequence<Width> sequence, std::size_t h1, std::size_t mask) {
    typename P::template Sequence<Width>;
    { typename P::template Sequence<Width>(h1, mask) } -> std::same_as<typename P::template Sequence<Width>>;
    { sequence.offset() } -> std::convertible_to<std::size_t>;
    sequence.next();
};

}  // namespace ht

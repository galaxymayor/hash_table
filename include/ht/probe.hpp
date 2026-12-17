#pragma once
// Probing strategies: the order in which a lookup visits groups of control bytes.
//
// A strategy `P` provides `P::Sequence<Width>`, constructed from the group-start hash bits `h1` and the table mask
// (capacity, always 2^k - 1). `offset()` is the position of the group to read; `next()` moves to the next group.
// A sequence must visit every group position of the ring (2^k positions, Width apart from the start) before repeating,
// so a lookup in a table that has an EMPTY slot always terminates.

#include <concepts>
#include <cstddef>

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

}  // namespace probe

// P is a probing strategy for groups of Width control bytes. Time: as P.
template <class P, std::size_t Width>
concept ProbeStrategy = requires(typename P::template Sequence<Width> sequence, std::size_t h1, std::size_t mask) {
    typename P::template Sequence<Width>;
    typename P::template Sequence<Width>(h1, mask);
    { sequence.offset() } -> std::convertible_to<std::size_t>;
    sequence.next();
};

}  // namespace ht

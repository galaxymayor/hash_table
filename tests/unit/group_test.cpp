// Group operations: every backend and width agrees with a byte-by-byte reference; probe sequences cover the ring.
#include "check.hpp"
#include "ht/detail/group.hpp"
#include "ht/load_policy.hpp"
#include "ht/probe.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <random>
#include <set>
#include <vector>

namespace {

using ht::detail::kDeleted;
using ht::detail::kEmpty;
using ht::detail::kSentinel;

// Random control bytes drawn from the values that occur in a table: H2 values, EMPTY, DELETED, SENTINEL.
std::int8_t random_control(std::mt19937& rng, int style) {
    switch (style) {
        case 0: return static_cast<std::int8_t>(rng() % 128);
        case 1: return (rng() % 2) ? kEmpty : static_cast<std::int8_t>(rng() % 4);
        case 2: return static_cast<std::int8_t>(rng() % 3 == 0 ? kDeleted : (rng() % 2 ? kEmpty : static_cast<std::int8_t>(rng() % 128)));
        default: {
            const unsigned pick = rng() % 4;
            return pick == 0 ? kEmpty : pick == 1 ? kDeleted : pick == 2 ? kSentinel : static_cast<std::int8_t>(rng() % 128);
        }
    }
}

template <unsigned Width, class Backend>
void check_group() {
    using G = ht::detail::Group<Width, Backend>;
    std::mt19937 rng(Width * 7 + 1);
    std::array<std::int8_t, 64> bytes{};
    for (int round = 0; round < 20000; ++round) {
        const int style = round % 4;
        for (auto& b : bytes) { b = random_control(rng, style); }
        const std::int8_t h2 = static_cast<std::int8_t>(rng() % (style == 1 ? 4 : 128));
        std::uint32_t want_match = 0, want_empty = 0, want_special = 0;
        for (unsigned i = 0; i < Width; ++i) {
            if (bytes[i] == h2) { want_match |= 1U << i; }
            if (bytes[i] == kEmpty) { want_empty |= 1U << i; }
            if (bytes[i] == kEmpty || bytes[i] == kDeleted) { want_special |= 1U << i; }
        }
        HT_CHECK(G::match(bytes.data(), h2).bits() == want_match);
        HT_CHECK(G::match_empty(bytes.data()).bits() == want_empty);
        HT_CHECK(G::match_empty_or_deleted(bytes.data()).bits() == want_special);
    }
}

void groups_match_reference() {
    check_group<8, ht::backend::Swar>();
    check_group<16, ht::backend::Swar>();
    check_group<32, ht::backend::Swar>();
#if defined(__AVX2__)
    check_group<32, ht::backend::Avx2>();
#endif
#if HT_HAS_SSE2
    check_group<8, ht::backend::Sse2>();
    check_group<16, ht::backend::Sse2>();
    check_group<32, ht::backend::Sse2>();
#endif
}

void bitmask_operations() {
    const ht::detail::BitMask mask(0b101000);
    HT_CHECK(static_cast<bool>(mask));
    HT_CHECK(mask.lowest() == 3);
    HT_CHECK(mask.trailing_zeros(8) == 3);
    HT_CHECK(mask.leading_zeros(8) == 2);
    HT_CHECK(mask.leading_zeros(16) == 10);
    std::vector<unsigned> seen;
    for (unsigned i : mask) { seen.push_back(i); }
    HT_CHECK((seen == std::vector<unsigned>{3, 5}));
    const ht::detail::BitMask none(0);
    HT_CHECK(!none);
    HT_CHECK(none.trailing_zeros(16) == 16);
    HT_CHECK(none.leading_zeros(16) == 16);
    HT_CHECK(none.begin() == none.end());
}

// A probe sequence visits every group offset of the ring exactly once per cycle, so a lookup always finds an EMPTY
// slot or has covered every position.
template <class P, std::size_t Width>
void check_coverage() {
    static_assert(ht::ProbeStrategy<P, Width>);
    for (std::size_t k = 0; (std::size_t{1} << k) <= (std::size_t{1} << 14); ++k) {
        const std::size_t ring = std::size_t{1} << k;
        if (ring < Width) { continue; }
        const std::size_t mask = ring - 1;
        for (std::size_t start : {std::size_t{0}, std::size_t{1}, Width - 1, Width, ring - 1, ring / 2 + 3, std::size_t{12345}}) {
            typename P::template Sequence<Width> sequence(start, mask);
            std::vector<bool> covered(ring, false);
            std::set<std::size_t> offsets;
            for (std::size_t step = 0; step < ring / Width; ++step) {
                const std::size_t offset = sequence.offset();
                HT_CHECK(offset <= mask);
                HT_CHECK(offsets.insert(offset).second);  // no group visited twice before all are visited
                for (std::size_t j = 0; j < Width; ++j) { covered[(offset + j) & mask] = true; }
                sequence.next();
            }
            HT_CHECK(std::all_of(covered.begin(), covered.end(), [](bool b) { return b; }));
        }
    }
}

template <class P>
void check_strategy() {
    check_coverage<P, 8>();
    check_coverage<P, 16>();
    check_coverage<P, 32>();
}

void probe_sequences_cover_the_ring() {
    check_strategy<ht::probe::Triangular>();
    check_strategy<ht::probe::Linear>();
    check_strategy<ht::probe::Quadratic>();
    check_strategy<ht::probe::DoubleHash>();
}

// The sequences really differ from each other (guards against two strategies being the same code).
void probe_sequences_differ() {
    const auto first_offsets = [](auto sequence) {
        std::vector<std::size_t> offsets;
        for (int i = 0; i < 6; ++i) {
            offsets.push_back(sequence.offset());
            sequence.next();
        }
        return offsets;
    };
    const std::size_t mask = 1023;
    const auto tri = first_offsets(ht::probe::Triangular::Sequence<16>(5, mask));
    const auto lin = first_offsets(ht::probe::Linear::Sequence<16>(5, mask));
    const auto quad = first_offsets(ht::probe::Quadratic::Sequence<16>(5, mask));
    const auto dbl = first_offsets(ht::probe::DoubleHash::Sequence<16>(5, mask));
    // start 5, group width 16: 5 + 16 * f(i) with f the number of groups skipped after i steps
    HT_CHECK((tri == std::vector<std::size_t>{5, 21, 53, 101, 165, 245}));   // f = 0, 1, 3, 6, 10, 15
    HT_CHECK((lin == std::vector<std::size_t>{5, 21, 37, 53, 69, 85}));      // f = 0, 1, 2, 3, 4, 5
    HT_CHECK((quad == std::vector<std::size_t>{5, 53, 165, 341, 581, 885})); // f = 0, 3, 10, 21, 36, 55
    HT_CHECK(dbl[1] != lin[1] || dbl[2] != lin[2]);
    HT_CHECK(((dbl[1] - dbl[0]) & 15) == 0);  // always a whole number of groups
}

void load_policy_values() {
    using L = ht::LoadPolicy<7, 8>;
    HT_CHECK(L::max_size(15) == 13);
    HT_CHECK(L::max_size(31) == 27);
    HT_CHECK(L::max_size(63) == 55);
    HT_CHECK(L::max_size(0) == 0);
    using L8 = ht::LoadPolicy<3, 4>;
    HT_CHECK(L8::max_size(7) == 5);
    // Always leaves at least one empty slot, for every width default and every table size.
    for (std::size_t k = 3; k < 40; ++k) {
        const std::size_t slots = (std::size_t{1} << k) - 1;
        HT_CHECK(ht::DefaultLoadPolicy<8>::max_size(slots) < slots);
        HT_CHECK(ht::DefaultLoadPolicy<16>::max_size(slots) < slots);
        HT_CHECK(ht::DefaultLoadPolicy<32>::max_size(slots) < slots);
    }
    // In-place purge is chosen only when it frees at least one slot.
    HT_CHECK(!L::prefer_in_place(15, 13));
    HT_CHECK(L::prefer_in_place(15, 12));
    HT_CHECK(L::prefer_in_place(1023, 700));
    HT_CHECK(!L::prefer_in_place(1023, 890));
    HT_CHECK(!ht::DefaultLoadPolicy<8>::prefer_in_place(7, 5));
}

void all() {
    groups_match_reference();
    bitmask_operations();
    probe_sequences_cover_the_ring();
    probe_sequences_differ();
    load_policy_values();
}

}  // namespace

HT_TEST_MAIN(all)

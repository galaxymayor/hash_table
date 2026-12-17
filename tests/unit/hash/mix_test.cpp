// Quality and consistency tests for the non-keyed mixing primitives (ht/hash/mix.hpp).
#include "check.hpp"
#include "ht/hash/mix.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <random>
#include <vector>

namespace {

using Bytes = std::vector<std::byte>;

// The widening multiply must agree between the portable and the intrinsic implementation.
void multiply_paths_agree() {
    std::mt19937_64 rng(1);
    for (int i = 0; i < 100000; ++i) {
        const std::uint64_t a = rng();
        const std::uint64_t b = rng();
        const auto fast = ht::detail::mul_wide(a, b);
        const auto portable = ht::detail::mul_wide_portable(a, b);
        HT_CHECK(fast.lo == portable.lo && fast.hi == portable.hi);
    }
    const auto edge = ht::detail::mul_wide_portable(~std::uint64_t{0}, ~std::uint64_t{0});
    HT_CHECK(edge.lo == 1 && edge.hi == ~std::uint64_t{0} - 1);
}

// Evaluating at compile time and at run time gives the same value.
void constexpr_matches_runtime() {
    constexpr std::array<std::byte, 20> data = {std::byte{1}, std::byte{2},  std::byte{3},  std::byte{4},  std::byte{5},
                                                std::byte{6}, std::byte{7},  std::byte{8},  std::byte{9},  std::byte{10},
                                                std::byte{11}, std::byte{12}, std::byte{13}, std::byte{14}, std::byte{15},
                                                std::byte{16}, std::byte{17}, std::byte{18}, std::byte{19}, std::byte{20}};
    constexpr std::uint64_t at_compile_time = ht::fast_hash_bytes(data, 7);
    volatile std::uint64_t seed = 7;
    HT_CHECK(ht::fast_hash_bytes(data, seed) == at_compile_time);
    constexpr std::uint64_t mixed = ht::fast_mix(12345);
    volatile std::uint64_t input = 12345;
    HT_CHECK(ht::fast_mix(input) == mixed);
}

// Flipping any one input bit flips each output bit with probability close to 1/2.
template <class F>
void check_avalanche(F hash, int input_bits, const char* name, double tolerance = 0.05) {
    constexpr int samples = 5000;  // sigma of a rate is ~0.007, far below the 0.05 tolerance
    std::mt19937_64 rng(99);
    for (int bit = 0; bit < input_bits; ++bit) {
        std::array<int, 64> flipped{};
        for (int s = 0; s < samples; ++s) {
            const auto input = static_cast<std::uint64_t>(rng());
            const std::uint64_t diff = hash(input, -1) ^ hash(input, bit);
            for (int out = 0; out < 64; ++out) { flipped[static_cast<std::size_t>(out)] += static_cast<int>((diff >> out) & 1); }
        }
        for (int out = 0; out < 64; ++out) {
            const double rate = static_cast<double>(flipped[static_cast<std::size_t>(out)]) / samples;
            if (rate < 0.5 - tolerance || rate > 0.5 + tolerance) {
                HT_CHECK(false);
                std::fprintf(stderr, "%s: input bit %d -> output bit %d flips with rate %.3f\n", name, bit, out, rate);
                return;
            }
        }
    }
}

void integer_avalanche() {
    check_avalanche(
        [](std::uint64_t x, int bit) { return ht::fast_mix(bit < 0 ? x : x ^ (std::uint64_t{1} << bit)); }, 64,
        "fast_mix");
}

void bytes_avalanche() {
    for (std::size_t length : {4u, 7u, 8u, 15u, 16u, 17u, 33u, 48u, 49u, 100u}) {
        // Build a buffer from the 64-bit sample, repeated, and flip one bit within the first 8 bytes.
        check_avalanche(
            [length](std::uint64_t x, int bit) {
                Bytes buffer(length);
                for (std::size_t i = 0; i < length; ++i) {
                    buffer[i] = static_cast<std::byte>((x >> (8 * (i % 8))) * (i / 8 + 1));
                }
                if (bit >= 0) {  // the caller limits `bit` to the first min(length, 8) bytes
                    buffer[static_cast<std::size_t>(bit / 8)] ^= static_cast<std::byte>(1u << (bit % 8));
                }
                return ht::fast_hash_bytes(buffer);
            },
            static_cast<int>(std::min<std::size_t>(length, 8) * 8), "fast_hash_bytes",
            0.05);
    }
}

// Inputs of 1 and 2 bytes have too few distinct values for a statistical avalanche test, so check them exhaustively:
// no two hash alike, and their bit patterns look balanced.
void short_inputs_are_collision_free() {
    std::vector<std::uint64_t> hashes;
    for (unsigned v = 0; v < 256; ++v) {
        const std::byte one[1] = {static_cast<std::byte>(v)};
        hashes.push_back(ht::fast_hash_bytes(one));
    }
    for (unsigned v = 0; v < 65536; ++v) {
        const std::byte two[2] = {static_cast<std::byte>(v & 0xff), static_cast<std::byte>(v >> 8)};
        hashes.push_back(ht::fast_hash_bytes(two));
    }
    long long ones = 0;
    for (std::uint64_t h : hashes) { ones += std::popcount(h); }
    const double mean_ones = static_cast<double>(ones) / static_cast<double>(hashes.size());
    HT_CHECK(mean_ones > 31.5 && mean_ones < 32.5);
    std::sort(hashes.begin(), hashes.end());
    HT_CHECK(std::adjacent_find(hashes.begin(), hashes.end()) == hashes.end());
}

// Sequential integers fill 7-bit tags and high index bits evenly, and never collide in 64 bits.
void sequential_integers_distribute() {
    constexpr std::uint32_t count = 1u << 20;
    std::array<std::uint32_t, 128> low_tags{};
    std::array<std::uint32_t, 1024> high_buckets{};
    std::vector<std::uint64_t> all;
    all.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint64_t h = ht::fast_mix(i);
        ++low_tags[h & 127];
        ++high_buckets[h >> 54];
        all.push_back(h);
    }
    const auto chi_square = [](const auto& histogram, double expected) {
        double sum = 0;
        for (auto observed : histogram) {
            const double d = static_cast<double>(observed) - expected;
            sum += d * d / expected;
        }
        return sum;
    };
    // 127 and 1023 degrees of freedom; allow far more than the mean to avoid flakiness, far less than a bad hash.
    HT_CHECK(chi_square(low_tags, count / 128.0) < 220.0);
    HT_CHECK(chi_square(high_buckets, count / 1024.0) < 1250.0);
    std::sort(all.begin(), all.end());
    HT_CHECK(std::adjacent_find(all.begin(), all.end()) == all.end());
}

// Byte strings of every length up to 300, and their prefixes, hash distinctly.
void lengths_and_prefixes_differ() {
    Bytes buffer(300, std::byte{0});  // all zero: only the length distinguishes the prefixes
    std::vector<std::uint64_t> hashes;
    for (std::size_t length = 0; length <= buffer.size(); ++length) {
        hashes.push_back(ht::fast_hash_bytes(std::span<const std::byte>(buffer.data(), length)));
    }
    std::sort(hashes.begin(), hashes.end());
    HT_CHECK(std::adjacent_find(hashes.begin(), hashes.end()) == hashes.end());
}

void seed_matters_and_combine_is_ordered() {
    const Bytes data(24, std::byte{5});
    HT_CHECK(ht::fast_hash_bytes(data, 1) != ht::fast_hash_bytes(data, 2));
    HT_CHECK(ht::hash_combine(ht::hash_combine(0, 1), 2) != ht::hash_combine(ht::hash_combine(0, 2), 1));
    HT_CHECK(ht::hash_combine(0, 1) != ht::hash_combine(0, 2));
}

void all() {
    multiply_paths_agree();
    constexpr_matches_runtime();
    integer_avalanche();
    bytes_avalanche();
    short_inputs_are_collision_free();
    sequential_integers_distribute();
    lengths_and_prefixes_differ();
    seed_matters_and_combine_is_ordered();
}

}  // namespace

HT_TEST_MAIN(all)

#pragma once
// Non-keyed mixing primitives: 64x64->128 multiply fold, an integer finalizer, a wyhash-class byte hash and a
// combiner. None of these resist deliberately chosen collisions; use SipHash (ht/hash/siphash.hpp) for keys that
// come from untrusted input. Standard library only (plus <intrin.h> on MSVC x64).

#include "ht/hash/siphash.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

#if defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
#include <intrin.h>
#endif

namespace ht {
namespace detail {

inline constexpr std::uint64_t kSecret0 = 0x2d358dccaa6c78a5ULL;
inline constexpr std::uint64_t kSecret1 = 0x8bb84b93962eacc9ULL;
inline constexpr std::uint64_t kSecret2 = 0x4b33a62ed433d4a3ULL;
inline constexpr std::uint64_t kSecret3 = 0x4d5a2da51de1aa47ULL;

// The 128-bit product of two 64-bit values.
struct Wide {
    std::uint64_t lo;
    std::uint64_t hi;
};

// Portable 64x64->128 multiply from four 32x32 products. Always available; used to check the intrinsic paths.
// Time: O(1)  Space: O(1)
constexpr Wide mul_wide_portable(std::uint64_t a, std::uint64_t b) noexcept {
    constexpr std::uint64_t low32 = 0xffffffffULL;
    const std::uint64_t a0 = a & low32, a1 = a >> 32, b0 = b & low32, b1 = b >> 32;
    const std::uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const std::uint64_t mid = (p00 >> 32) + (p01 & low32) + (p10 & low32);
    return {(p00 & low32) | (mid << 32), p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32)};
}

#if defined(__SIZEOF_INT128__)
__extension__ typedef unsigned __int128 uint128_ext;
#endif

// 64x64->128 multiply using the best available method. Time: O(1)  Space: O(1)
constexpr Wide mul_wide(std::uint64_t a, std::uint64_t b) noexcept {
#if defined(__SIZEOF_INT128__)
    const uint128_ext product = static_cast<uint128_ext>(a) * b;
    return {static_cast<std::uint64_t>(product), static_cast<std::uint64_t>(product >> 64)};
#elif defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    if (std::is_constant_evaluated()) { return mul_wide_portable(a, b); }
    std::uint64_t hi = 0;
    const std::uint64_t lo = _umul128(a, b, &hi);
    return {lo, hi};
#else
    return mul_wide_portable(a, b);
#endif
}

// High and low halves of the product xor-folded together: one multiply that depends on every input bit.
// Time: O(1)  Space: O(1)
constexpr std::uint64_t mum_fold(std::uint64_t a, std::uint64_t b) noexcept {
    const Wide product = mul_wide(a, b);
    return product.lo ^ product.hi;
}

// Order-sensitive combination of an accumulated hash with another 64-bit hash. Time: O(1)  Space: O(1)
constexpr std::uint64_t combine64(std::uint64_t seed, std::uint64_t value) noexcept {
    return mum_fold(seed ^ kSecret2, value ^ kSecret3);
}

// Reads the 1..3 bytes of a short message in a way that touches every byte. Requires 1 <= count <= 3.
// Time: O(1)  Space: O(1)
constexpr std::uint64_t load_short(const std::byte* p, std::size_t count) noexcept {
    return (std::to_integer<std::uint64_t>(p[0]) << 16) | (std::to_integer<std::uint64_t>(p[count >> 1]) << 8) |
           std::to_integer<std::uint64_t>(p[count - 1]);
}

}  // namespace detail

// Avalanche finalizer for one 64-bit integer (two multiply folds): every input bit affects every output bit. Both the high and the low
// bits of the result are usable as table index bits.
// Time: O(1)  Space: O(1)
constexpr std::uint64_t fast_mix(std::uint64_t x) noexcept {
    // One fold is not enough: the low output bits would depend too weakly on the high input bits.
    const std::uint64_t first = detail::mum_fold(x ^ detail::kSecret0, detail::kSecret1);
    return detail::mum_fold(first ^ detail::kSecret2, detail::kSecret3);
}

// Fast non-keyed hash of a byte sequence (wyhash-class design: 16-byte lanes folded with 128-bit multiplies). The
// result depends on `seed`. Values are stable across platforms and runs for a given ht version, but are not a
// specified format: do not persist them.
// Time: O(|data|)  Space: O(1)
constexpr std::uint64_t fast_hash_bytes(std::span<const std::byte> data, std::uint64_t seed = 0) noexcept {
    using detail::kSecret0, detail::kSecret1, detail::kSecret2, detail::kSecret3;
    const std::byte* p = data.data();
    const std::size_t length = data.size();
    seed ^= detail::mum_fold(seed ^ kSecret0, kSecret1);
    std::uint64_t a = 0;
    std::uint64_t b = 0;
    if (length <= 16) {
        if (length >= 4) {
            const std::size_t step = (length >> 3) << 2;
            a = (detail::load_le_tail(p, 4) << 32) | detail::load_le_tail(p + step, 4);
            b = (detail::load_le_tail(p + length - 4, 4) << 32) | detail::load_le_tail(p + length - 4 - step, 4);
        } else if (length > 0) {
            a = detail::load_short(p, length);
        }
    } else {
        std::size_t left = length;
        if (left > 48) {
            std::uint64_t seed1 = seed;
            std::uint64_t seed2 = seed;
            do {
                seed = detail::mum_fold(detail::load_le64(p) ^ kSecret1, detail::load_le64(p + 8) ^ seed);
                seed1 = detail::mum_fold(detail::load_le64(p + 16) ^ kSecret2, detail::load_le64(p + 24) ^ seed1);
                seed2 = detail::mum_fold(detail::load_le64(p + 32) ^ kSecret3, detail::load_le64(p + 40) ^ seed2);
                p += 48;
                left -= 48;
            } while (left > 48);
            seed ^= seed1 ^ seed2;
        }
        while (left > 16) {
            seed = detail::mum_fold(detail::load_le64(p) ^ kSecret1, detail::load_le64(p + 8) ^ seed);
            p += 16;
            left -= 16;
        }
        a = detail::load_le64(p + left - 16);
        b = detail::load_le64(p + left - 8);
    }
    const detail::Wide product = detail::mul_wide(a ^ kSecret1, b ^ seed);
    return detail::mum_fold(product.lo ^ kSecret0 ^ static_cast<std::uint64_t>(length), product.hi ^ kSecret1);
}

// Order-sensitive combination of an accumulated hash with another hash, for building the hash of a composite key by
// hand: `hash_combine(hash_combine(0, h(a)), h(b))`. Not keyed.
// Time: O(1)  Space: O(1)
constexpr std::size_t hash_combine(std::size_t seed, std::size_t value) noexcept {
    return static_cast<std::size_t>(detail::combine64(seed, value));
}

}  // namespace ht

#pragma once
// Control bytes and group operations: compare a whole group of consecutive control bytes at once.
//
// Control byte values (int8_t):
//   EMPTY    -128 (0b1000'0000)  slot never held an element since the last rehash
//   DELETED    -2 (0b1111'1110)  tombstone: slot held an element that was erased
//   SENTINEL   -1 (0b1111'1111)  marks the end of the slot array
//   full      0..127             the low 7 bits of the element's hash (H2)
//
// Every group operation returns a BitMask with one bit per byte of the group (bit i is byte i), whatever the backend.
// Backends: Sse2 (x86-64 baseline) and Swar (portable, 8 bytes per 64-bit word). They behave identically.

#include "ht/detail/config.hpp"

#include <bit>
#include <cstddef>
#include <array>
#include <cstdint>
#include <cstring>
#include <type_traits>

#if HT_HAS_SSE2
#include <emmintrin.h>
#endif
#if defined(__AVX2__)
#include <immintrin.h>
#endif

namespace ht {

// Group backend tags. `Auto` selects the best backend for the target at compile time; the choice never changes the
// layout or the behavior of a table, only the instructions used.
namespace backend {

// Selects Sse2 when the target has it, Swar otherwise. Time: O(1)  Space: O(1)
struct Auto {};
// SSE2 vector instructions (x86-64). Time: O(1)  Space: O(1)
struct Sse2 {};
// Portable 64-bit word arithmetic. Time: O(1)  Space: O(1)
struct Swar {};
// AVX2 vector instructions, for width 32 only. It is never chosen automatically (that would make the same type mean
// different code in translation units built with and without -mavx2); name it explicitly, and compile with -mavx2 or
// /arch:AVX2. Time: O(1)  Space: O(1)
struct Avx2 {};

}  // namespace backend

// The number of control bytes compared at once, and the backend that compares them. `Width` must be 8, 16 or 32.
// Time: O(1)  Space: O(1)
template <unsigned Width, class Backend = backend::Auto>
struct GroupWidth {
    static_assert(Width == 8 || Width == 16 || Width == 32, "group width must be 8, 16 or 32");
    static constexpr unsigned value = Width;
    using backend_type = Backend;
};

namespace detail {

inline constexpr std::int8_t kEmpty = -128;
inline constexpr std::int8_t kDeleted = -2;
inline constexpr std::int8_t kSentinel = -1;

// The control bytes shared by every table that has no slots: {SENTINEL, EMPTY, EMPTY, ...}, 32 bytes so that a group of
// any supported width can be read from it. Never written. (A namespace-scope variable, not a function-local
// `static constexpr` initialized by a lambda: MSVC left that one zero-filled.)
constexpr std::array<std::int8_t, 32> make_empty_group() noexcept {
    std::array<std::int8_t, 32> bytes{};
    for (auto& byte : bytes) { byte = kEmpty; }
    bytes[0] = kSentinel;
    return bytes;
}
inline constexpr std::array<std::int8_t, 32> kEmptyGroup = make_empty_group();

// True for a control byte that holds an element. Time: O(1)
constexpr bool is_full(std::int8_t control) noexcept { return control >= 0; }
// True for EMPTY and DELETED (not for SENTINEL). Time: O(1)
constexpr bool is_empty_or_deleted(std::int8_t control) noexcept { return control < kSentinel; }

// One bit per byte of a group.
// Time: all operations O(1); iteration is O(number of set bits)  Space: O(1)
class BitMask {
public:
    constexpr explicit BitMask(std::uint32_t bits) noexcept : bits_(bits) {}

    // True if any bit is set.
    constexpr explicit operator bool() const noexcept { return bits_ != 0; }
    constexpr std::uint32_t bits() const noexcept { return bits_; }
    // Index of the lowest set bit. Requires a non-empty mask.
    constexpr unsigned lowest() const noexcept { return static_cast<unsigned>(std::countr_zero(bits_)); }
    // Number of clear bits below the lowest set bit within `width` bits (width if the mask is empty).
    constexpr unsigned trailing_zeros(unsigned width) const noexcept {
        return bits_ == 0 ? width : static_cast<unsigned>(std::countr_zero(bits_));
    }
    // Number of clear bits above the highest set bit within `width` bits (width if the mask is empty).
    constexpr unsigned leading_zeros(unsigned width) const noexcept {
        return bits_ == 0 ? width : static_cast<unsigned>(std::countl_zero(bits_)) - (32U - width);
    }

    // Iterates the indices of the set bits, lowest first.
    class Iterator {
    public:
        constexpr explicit Iterator(std::uint32_t bits) noexcept : bits_(bits) {}
        constexpr unsigned operator*() const noexcept { return static_cast<unsigned>(std::countr_zero(bits_)); }
        constexpr Iterator& operator++() noexcept {
            bits_ &= bits_ - 1;
            return *this;
        }
        friend constexpr bool operator==(const Iterator&, const Iterator&) noexcept = default;

    private:
        std::uint32_t bits_;
    };
    constexpr Iterator begin() const noexcept { return Iterator(bits_); }
    constexpr Iterator end() const noexcept { return Iterator(0); }

private:
    std::uint32_t bits_;
};

// Reads 8 control bytes as a little-endian word, so that byte i of memory is byte i of the word.
inline std::uint64_t load_word(const std::int8_t* p) noexcept {
    std::uint64_t word;
    std::memcpy(&word, p, sizeof(word));
    if constexpr (std::endian::native == std::endian::big) { word = std::byteswap(word); }
    return word;
}

inline constexpr std::uint64_t kLsbs = 0x0101010101010101ULL;
inline constexpr std::uint64_t kMsbs = 0x8080808080808080ULL;

// Gathers the top bit of each byte of `x` into the low 8 bits (bit i = top bit of byte i). Other bits of x are ignored.
constexpr std::uint32_t gather_msbs(std::uint64_t x) noexcept {
    return static_cast<std::uint32_t>((((x & kMsbs) >> 7) * 0x0102040810204080ULL) >> 56);
}

}  // namespace detail

namespace detail {

using default_backend = std::conditional_t<HT_HAS_SSE2 != 0, backend::Sse2, backend::Swar>;

template <class Backend>
using resolve_backend_t = std::conditional_t<std::is_same_v<Backend, backend::Auto>, default_backend, Backend>;

// Group operations for a backend. Every function reads `Width` bytes starting at `control`, which must be readable.
template <unsigned Width, class Backend>
struct Group;

// Portable implementation: each 8-byte chunk is one 64-bit word. Exact (no false positives).
template <unsigned Width>
struct Group<Width, backend::Swar> {
    // Bytes equal to h2 (0..127). Time: O(Width/8)
    static BitMask match(const std::int8_t* control, std::int8_t h2) noexcept {
        const std::uint64_t pattern = kLsbs * static_cast<std::uint8_t>(h2);
        return BitMask(for_each_chunk(control, [pattern](std::uint64_t word) {
            const std::uint64_t x = word ^ pattern;  // zero bytes where the byte matched
            const std::uint64_t low7 = (x & ~kMsbs) + ~kMsbs;  // top bit set where the low 7 bits are non-zero
            return ~(low7 | x | ~kMsbs);                        // exact zero-byte test: top bit set where x is zero
        }));
    }
    // Bytes equal to EMPTY. Time: O(Width/8)
    static BitMask match_empty(const std::int8_t* control) noexcept {
        return BitMask(for_each_chunk(control, [](std::uint64_t word) { return word & ~(word << 6); }));
    }
    // Bytes equal to EMPTY or DELETED. Time: O(Width/8)
    static BitMask match_empty_or_deleted(const std::int8_t* control) noexcept {
        return BitMask(for_each_chunk(control, [](std::uint64_t word) { return word & ~(word << 7); }));
    }

private:
    template <class F>
    static std::uint32_t for_each_chunk(const std::int8_t* control, F f) noexcept {
        std::uint32_t mask = 0;
        for (unsigned chunk = 0; chunk < Width / 8; ++chunk) {
            mask |= gather_msbs(f(load_word(control + 8 * chunk))) << (8 * chunk);
        }
        return mask;
    }
};

#if HT_HAS_SSE2
// SSE2 implementation: 16 bytes per instruction; width 8 uses a 64-bit load, width 32 uses two 16-byte halves.
template <unsigned Width>
struct Group<Width, backend::Sse2> {
    // Bytes equal to h2 (0..127). Time: O(Width/16)
    static BitMask match(const std::int8_t* control, std::int8_t h2) noexcept {
        const __m128i pattern = _mm_set1_epi8(h2);
        return BitMask(for_each_chunk(control, [pattern](__m128i v) { return _mm_cmpeq_epi8(v, pattern); }));
    }
    // Bytes equal to EMPTY. Time: O(Width/16)
    static BitMask match_empty(const std::int8_t* control) noexcept {
        const __m128i empty = _mm_set1_epi8(kEmpty);
        return BitMask(for_each_chunk(control, [empty](__m128i v) { return _mm_cmpeq_epi8(v, empty); }));
    }
    // Bytes equal to EMPTY or DELETED: the signed bytes smaller than SENTINEL. Time: O(Width/16)
    static BitMask match_empty_or_deleted(const std::int8_t* control) noexcept {
        const __m128i sentinel = _mm_set1_epi8(kSentinel);
        return BitMask(for_each_chunk(control, [sentinel](__m128i v) { return _mm_cmpgt_epi8(sentinel, v); }));
    }

private:
    template <class F>
    static std::uint32_t for_each_chunk(const std::int8_t* control, F f) noexcept {
        if constexpr (Width == 8) {
            const __m128i v = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(control));
            return static_cast<std::uint32_t>(_mm_movemask_epi8(f(v))) & 0xffU;
        } else {
            std::uint32_t mask = 0;
            for (unsigned chunk = 0; chunk < Width / 16; ++chunk) {
                const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(control + 16 * chunk));
                mask |= static_cast<std::uint32_t>(_mm_movemask_epi8(f(v))) << (16 * chunk);
            }
            return mask;
        }
    }
};
#else
template <unsigned Width>
struct Group<Width, backend::Sse2> {
    static_assert(Width == 0, "backend::Sse2 needs an x86-64 target");
};
#endif

#if defined(__AVX2__)
// AVX2 implementation for width 32: one 256-bit compare per group.
template <unsigned Width>
struct Group<Width, backend::Avx2> {
    static_assert(Width == 32, "backend::Avx2 supports group width 32 only");

    // Bytes equal to h2 (0..127). Time: O(1)
    static BitMask match(const std::int8_t* control, std::int8_t h2) noexcept {
        const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(control));
        return BitMask(static_cast<std::uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, _mm256_set1_epi8(h2)))));
    }
    // Bytes equal to EMPTY. Time: O(1)
    static BitMask match_empty(const std::int8_t* control) noexcept {
        const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(control));
        return BitMask(static_cast<std::uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, _mm256_set1_epi8(kEmpty)))));
    }
    // Bytes equal to EMPTY or DELETED: the signed bytes smaller than SENTINEL. Time: O(1)
    static BitMask match_empty_or_deleted(const std::int8_t* control) noexcept {
        const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(control));
        return BitMask(static_cast<std::uint32_t>(_mm256_movemask_epi8(_mm256_cmpgt_epi8(_mm256_set1_epi8(kSentinel), v))));
    }
};
#else
template <unsigned Width>
struct Group<Width, backend::Avx2> {
    static_assert(Width == 0, "backend::Avx2 needs AVX2: compile with -mavx2 (GCC, Clang) or /arch:AVX2 (MSVC)");
};
#endif

}  // namespace detail
}  // namespace ht

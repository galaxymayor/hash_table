#pragma once
// SipHash-C-D (default instance: SipHash-1-3) and the per-process hash key.
// Standard library only.

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <random>
#include <span>
#include <type_traits>

namespace ht {

// 128-bit SipHash key.
// Time: O(1)  Space: O(1)
struct HashKey {
    std::uint64_t k0 = 0;
    std::uint64_t k1 = 0;

    friend constexpr bool operator==(const HashKey&, const HashKey&) noexcept = default;
};

namespace detail {

// Loads 8 bytes as a little-endian 64-bit word. Requires 8 readable bytes at p.
// Time: O(1)  Space: O(1)
constexpr std::uint64_t load_le64(const std::byte* p) noexcept {
    if (std::is_constant_evaluated()) {
        std::uint64_t word = 0;
        for (int i = 7; i >= 0; --i) { word = (word << 8) | std::to_integer<std::uint64_t>(p[i]); }
        return word;
    } else {
        std::uint64_t word = 0;
        std::memcpy(&word, p, 8);
        if constexpr (std::endian::native == std::endian::big) { word = std::byteswap(word); }
        return word;
    }
}

// Loads `count` (0..7) bytes as the low bytes of a little-endian word; the rest is zero.
// Time: O(count)  Space: O(1)
constexpr std::uint64_t load_le_tail(const std::byte* p, std::size_t count) noexcept {
    std::uint64_t word = 0;
    if (count == 0) { return word; }
    for (std::size_t i = count; i > 0; --i) { word = (word << 8) | std::to_integer<std::uint64_t>(p[i - 1]); }
    return word;
}

// The four state words of SipHash and its mixing steps.
// Time: O(1) per round  Space: O(1)
struct SipState {
    std::uint64_t v0, v1, v2, v3;

    // Runs `count` SipRounds. Time: O(count)
    constexpr void rounds(int count) noexcept {
        for (int i = 0; i < count; ++i) {
            v0 += v1; v1 = std::rotl(v1, 13); v1 ^= v0; v0 = std::rotl(v0, 32);
            v2 += v3; v3 = std::rotl(v3, 16); v3 ^= v2;
            v0 += v3; v3 = std::rotl(v3, 21); v3 ^= v0;
            v2 += v1; v1 = std::rotl(v1, 17); v1 ^= v2; v2 = std::rotl(v2, 32);
        }
    }

    // Mixes one message word in with `count` rounds. Time: O(count)
    constexpr void absorb(std::uint64_t word, int count) noexcept {
        v3 ^= word;
        rounds(count);
        v0 ^= word;
    }
};

}  // namespace detail

// SipHash-C-D of a byte sequence: C rounds per 8-byte word, D finalization rounds.
// Matches the reference implementation for every C, D >= 1 (SipHash-2-4 and SipHash-1-3 are the usual choices).
// Usable in constant expressions.
// Time: O(|data| * C + D)  Space: O(1)
template <int CompressRounds, int FinalRounds>
constexpr std::uint64_t siphash(const HashKey& key, std::span<const std::byte> data) noexcept {
    static_assert(CompressRounds >= 1 && FinalRounds >= 1, "SipHash needs at least one round of each kind");
    detail::SipState state{key.k0 ^ 0x736f6d6570736575ULL, key.k1 ^ 0x646f72616e646f6dULL,
                           key.k0 ^ 0x6c7967656e657261ULL, key.k1 ^ 0x7465646279746573ULL};
    const std::byte* const bytes = data.data();
    const std::size_t size = data.size();
    std::size_t at = 0;
    for (; size - at >= 8; at += 8) { state.absorb(detail::load_le64(bytes + at), CompressRounds); }
    const std::uint64_t last = detail::load_le_tail(bytes + at, size - at) | (static_cast<std::uint64_t>(size) << 56);
    state.absorb(last, CompressRounds);
    state.v2 ^= 0xff;
    state.rounds(FinalRounds);
    return state.v0 ^ state.v1 ^ state.v2 ^ state.v3;
}

// SipHash-1-3: the library's default keyed hash (one compression round, three finalization rounds).
// Time: O(|data|)  Space: O(1)
constexpr std::uint64_t siphash13(const HashKey& key, std::span<const std::byte> data) noexcept {
    return siphash<1, 3>(key, data);
}

// The key of this process, drawn from std::random_device on first use (thread-safe). May throw if the platform has no
// random source; if the first call throws, a later call retries.
// Time: O(1) after the first call  Space: O(1)
inline const HashKey& process_hash_key() {
    static const HashKey key = [] {
        std::random_device device;
        const auto word = [&device] {
            const std::uint64_t high = device();
            return (high << 32) | static_cast<std::uint32_t>(device());
        };
        const std::uint64_t k0 = word();
        return HashKey{k0, word()};
    }();
    return key;
}

}  // namespace ht

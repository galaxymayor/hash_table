#pragma once
// L0: standard library only. Keyed string hashing (SipHash) for tables whose keys come from input text, so that
// colliding keys cannot be prepared in advance.

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <random>
#include <span>
#include <string_view>

// namespace qz::util: project-wide L0 utilities.
namespace qz::util {

// 128-bit SipHash key.
// Time: O(1)
struct HashKey {
    std::uint64_t k0 = 0;
    std::uint64_t k1 = 0;
};

// namespace qz::util::detail: the SipHash state.
namespace detail {

static_assert(std::endian::native == std::endian::little, "siphash loads words in memory order");

// The four words of SipHash and its mixing steps.
// Time: O(1) per round  Space: O(1)
struct SipState {
    std::uint64_t v0, v1, v2, v3;

    // Runs `count` SipRounds.  Time: O(count)
    void rounds(int count) noexcept {
        for (int i = 0; i < count; ++i) {
            v0 += v1; v1 = std::rotl(v1, 13); v1 ^= v0; v0 = std::rotl(v0, 32);
            v2 += v3; v3 = std::rotl(v3, 16); v3 ^= v2;
            v0 += v3; v3 = std::rotl(v3, 21); v3 ^= v0;
            v2 += v1; v1 = std::rotl(v1, 17); v1 ^= v2; v2 = std::rotl(v2, 32);
        }
    }

    // Mixes one message word in with `count` rounds.  Time: O(count)
    void absorb(std::uint64_t word, int count) noexcept {
        v3 ^= word;
        rounds(count);
        v0 ^= word;
    }
};

}  // namespace detail

// SipHash-C-D of a byte sequence: C rounds per 8-byte word, D finalization rounds.
// Time: O(|data|)  Space: O(1)
template <int CompressRounds, int FinalRounds>
std::uint64_t siphash(const HashKey& key, std::span<const std::byte> data) noexcept {
    detail::SipState state{key.k0 ^ 0x736f6d6570736575ULL, key.k1 ^ 0x646f72616e646f6dULL,
                           key.k0 ^ 0x6c7967656e657261ULL, key.k1 ^ 0x7465646279746573ULL};
    std::size_t at = 0;
    for (; data.size() - at >= 8; at += 8) {
        std::uint64_t word = 0;
        std::memcpy(&word, data.data() + at, 8);
        state.absorb(word, CompressRounds);
    }
    std::uint64_t last = 0;
    if (at < data.size()) { std::memcpy(&last, data.data() + at, data.size() - at); }
    state.absorb(last | (static_cast<std::uint64_t>(data.size()) << 56), CompressRounds);
    state.v2 ^= 0xff;
    state.rounds(FinalRounds);
    return state.v0 ^ state.v1 ^ state.v2 ^ state.v3;
}

// The key of this process, drawn from std::random_device on first use (thread-safe); it may throw if the platform
// has no random source.
// Time: O(1)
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

// Hasher for string and string_view keys: SipHash-1-3 of the code units under the process key.  Values differ
// between processes, so they must not be stored or decide any output order.
// Time: O(|key|)  Space: O(1)
template <class Key>
struct SeededHash {
    // Time: O(|key|)
    std::size_t operator()(const Key& key) const {
        const std::basic_string_view<typename Key::value_type> view(key);
        return static_cast<std::size_t>(siphash<1, 3>(process_hash_key(), std::as_bytes(std::span(view))));
    }
};

}  // namespace qz::util

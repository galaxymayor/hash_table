#pragma once
// Hash engines: the three primitive operations that `ht::hash_value` (ht/hash/value.hpp) builds every key hash from.
//   bytes(span)         hash of a byte sequence
//   integer(uint64)     hash of one 64-bit integer
//   combine(seed, h)    order-sensitive combination of an accumulated hash with another hash
// FastEngine is non-keyed and fast. SipEngine and ProcessSipEngine use SipHash-1-3 and resist chosen-key collisions.

#include "ht/hash/mix.hpp"
#include "ht/hash/siphash.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ht {

// Non-keyed engine built on 128-bit multiply folds. Empty class.
// Time: bytes O(|data|), integer O(1), combine O(1)  Space: O(1)
struct FastEngine {
    // Time: O(|data|)
    constexpr std::uint64_t bytes(std::span<const std::byte> data) const noexcept { return fast_hash_bytes(data); }
    // Time: O(1)
    constexpr std::uint64_t integer(std::uint64_t value) const noexcept { return fast_mix(value); }
    // Time: O(1)
    constexpr std::uint64_t combine(std::uint64_t seed, std::uint64_t value) const noexcept {
        return detail::combine64(seed, value);
    }
};

namespace detail {

// Stores a 64-bit word in little-endian byte order. Time: O(1)  Space: O(1)
constexpr void store_le64(std::byte* out, std::uint64_t value) noexcept {
    for (int i = 0; i < 8; ++i) { out[i] = static_cast<std::byte>(value >> (8 * i)); }
}

}  // namespace detail

// SipHash-1-3 engine with an explicit key. The default key is all zero, so a default-constructed SipEngine is
// deterministic (useful in tests); pass a random key, or use ProcessSipEngine, for collision resistance.
// Time: bytes O(|data|), integer O(1), combine O(1)  Space: O(1) (16 bytes of key)
struct SipEngine {
    HashKey key{};

    // Time: O(|data|)
    constexpr std::uint64_t bytes(std::span<const std::byte> data) const noexcept { return siphash13(key, data); }

    // Time: O(1)
    constexpr std::uint64_t integer(std::uint64_t value) const noexcept {
        std::array<std::byte, 8> buffer{};
        detail::store_le64(buffer.data(), value);
        return siphash13(key, buffer);
    }

    // Time: O(1)
    constexpr std::uint64_t combine(std::uint64_t seed, std::uint64_t value) const noexcept {
        std::array<std::byte, 16> buffer{};
        detail::store_le64(buffer.data(), seed);
        detail::store_le64(buffer.data() + 8, value);
        return siphash13(key, buffer);
    }
};

// SipHash-1-3 engine keyed with the per-process random key (ht::process_hash_key()). Empty class. Hash values differ
// between runs: never store them or let them decide an output order. The first use may throw if the platform has no
// random source.
// Time: bytes O(|data|), integer O(1), combine O(1)  Space: O(1)
struct ProcessSipEngine {
    // Time: O(|data|)
    std::uint64_t bytes(std::span<const std::byte> data) const { return siphash13(process_hash_key(), data); }
    // Time: O(1)
    std::uint64_t integer(std::uint64_t value) const { return SipEngine{process_hash_key()}.integer(value); }
    // Time: O(1)
    std::uint64_t combine(std::uint64_t seed, std::uint64_t value) const {
        return SipEngine{process_hash_key()}.combine(seed, value);
    }
};

}  // namespace ht

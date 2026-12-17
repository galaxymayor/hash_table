// SipHash tests: published vectors, an independent reference implementation, constexpr use, process key.
#include "check.hpp"
#include "ht/hash/siphash.hpp"

#include <array>
#include <cstdint>
#include <random>
#include <string_view>
#include <vector>

namespace {

using Bytes = std::vector<std::byte>;

Bytes sequence(std::size_t count) {
    Bytes out(count);
    for (std::size_t i = 0; i < count; ++i) { out[i] = static_cast<std::byte>(i); }
    return out;
}

Bytes text(std::string_view s) {
    Bytes out;
    for (char c : s) { out.push_back(static_cast<std::byte>(c)); }
    return out;
}

// Straight transcription of the SipHash paper: whole message copied, padded, read word by word. Deliberately shares
// no code with ht::siphash.
std::uint64_t rotl(std::uint64_t x, int b) { return (x << b) | (x >> (64 - b)); }

std::uint64_t reference(int c_rounds, int d_rounds, std::uint64_t k0, std::uint64_t k1, const Bytes& message) {
    std::uint64_t v[4] = {k0 ^ 0x736f6d6570736575ULL, k1 ^ 0x646f72616e646f6dULL, k0 ^ 0x6c7967656e657261ULL,
                          k1 ^ 0x7465646279746573ULL};
    const auto round = [&v] {
        v[0] += v[1]; v[2] += v[3]; v[1] = rotl(v[1], 13); v[3] = rotl(v[3], 16);
        v[1] ^= v[0]; v[3] ^= v[2]; v[0] = rotl(v[0], 32);
        v[2] += v[1]; v[0] += v[3]; v[1] = rotl(v[1], 17); v[3] = rotl(v[3], 21);
        v[1] ^= v[2]; v[3] ^= v[0]; v[2] = rotl(v[2], 32);
    };
    Bytes padded = message;
    while (padded.size() % 8 != 7) { padded.push_back(std::byte{0}); }
    padded.push_back(static_cast<std::byte>(message.size() & 0xff));
    for (std::size_t block = 0; block < padded.size(); block += 8) {
        std::uint64_t m = 0;
        for (int i = 0; i < 8; ++i) { m |= std::to_integer<std::uint64_t>(padded[block + static_cast<std::size_t>(i)]) << (8 * i); }
        v[3] ^= m;
        for (int i = 0; i < c_rounds; ++i) { round(); }
        v[0] ^= m;
    }
    v[2] ^= 0xff;
    for (int i = 0; i < d_rounds; ++i) { round(); }
    return v[0] ^ v[1] ^ v[2] ^ v[3];
}

template <int C, int D>
std::uint64_t ours(std::uint64_t k0, std::uint64_t k1, const Bytes& message) {
    return ht::siphash<C, D>(ht::HashKey{k0, k1}, message);
}

void published_vectors() {
    // SipHash-2-4 paper (appendix A) and reference vectors.h: key 00..0f, message 00..(n-1).
    constexpr std::uint64_t k0 = 0x0706050403020100ULL;
    constexpr std::uint64_t k1 = 0x0f0e0d0c0b0a0908ULL;
    HT_CHECK((ours<2, 4>(k0, k1, sequence(0)) == 0x726fdb47dd0e0e31ULL));
    HT_CHECK((ours<2, 4>(k0, k1, sequence(1)) == 0x74f839c593dc67fdULL));
    HT_CHECK((ours<2, 4>(k0, k1, sequence(15)) == 0xa129ca6149be45e5ULL));
}

void siphash13_vectors() {
    // Produced by CPython 3.15 (hash algorithm siphash13) with PYTHONHASHSEED=0, which zeroes the key.
    const ht::HashKey zero{};
    HT_CHECK(ht::siphash13(zero, text("a")) == 0x407448d2b89b1813ULL);
    HT_CHECK(ht::siphash13(zero, text("abc")) == 0xc03bc3a0042630f2ULL);
    HT_CHECK(ht::siphash13(zero, text("hello world")) == 0xb1b1f2e707e4ac8aULL);
    HT_CHECK(ht::siphash13(zero, sequence(15)) == 0xf30eb725bb91c9eaULL);
    HT_CHECK(ht::siphash13(zero, sequence(16)) == 0x8972188433a5c5b7ULL);
    HT_CHECK(ht::siphash13(zero, sequence(40)) == 0x95bc321ab41d8206ULL);
}

void matches_reference() {
    std::mt19937_64 rng(12345);
    for (std::size_t length = 0; length <= 130; ++length) {
        Bytes message(length);
        for (auto& b : message) { b = static_cast<std::byte>(rng()); }
        const std::uint64_t k0 = rng();
        const std::uint64_t k1 = rng();
        HT_CHECK((ours<1, 3>(k0, k1, message) == reference(1, 3, k0, k1, message)));
        HT_CHECK((ours<2, 4>(k0, k1, message) == reference(2, 4, k0, k1, message)));
        HT_CHECK((ours<4, 8>(k0, k1, message) == reference(4, 8, k0, k1, message)));
    }
}

void key_and_length_matter() {
    const Bytes a = sequence(20);
    HT_CHECK(ht::siphash13({1, 2}, a) != ht::siphash13({1, 3}, a));
    HT_CHECK(ht::siphash13({1, 2}, a) != ht::siphash13({2, 2}, a));
    // Trailing zero bytes change the length word, so they change the hash.
    Bytes b = a;
    b.push_back(std::byte{0});
    HT_CHECK(ht::siphash13({1, 2}, a) != ht::siphash13({1, 2}, b));
}

constexpr std::uint64_t constexpr_hash() {
    constexpr std::array<std::byte, 3> abc = {std::byte{'a'}, std::byte{'b'}, std::byte{'c'}};
    return ht::siphash13(ht::HashKey{}, abc);
}

void usable_in_constant_expressions() {
    static_assert(constexpr_hash() == 0xc03bc3a0042630f2ULL);
    HT_CHECK(constexpr_hash() == 0xc03bc3a0042630f2ULL);
}

void process_key() {
    const ht::HashKey& first = ht::process_hash_key();
    const ht::HashKey& second = ht::process_hash_key();
    HT_CHECK(&first == &second);
    HT_CHECK(first == second);
    HT_CHECK(first.k0 != 0 || first.k1 != 0);  // a zero key from the random source is a ~2^-128 event
}

void all() {
    published_vectors();
    siphash13_vectors();
    matches_reference();
    key_and_length_matter();
    usable_in_constant_expressions();
    process_key();
}

}  // namespace

HT_TEST_MAIN(all)

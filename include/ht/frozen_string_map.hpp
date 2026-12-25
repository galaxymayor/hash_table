#pragma once
// ht::FrozenStringMap: a read-only map from strings to values whose table is built by the compiler.
// See docs/SPEC.md section 7.3.

#include "ht/hash/mix.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace ht {

namespace detail {

// fast_hash_bytes of a text, with the same result in a constant expression (where std::as_bytes is not usable) as at
// run time. Time: O(|text|)  Space: O(1), O(|text|) while compiling
template <class Char>
constexpr std::uint64_t frozen_text_hash(std::basic_string_view<Char> text) noexcept {
    if consteval {
        // Plain new[] and not std::vector: far fewer evaluation steps, which compilers limit.
        const std::size_t size = text.size() * sizeof(Char);
        std::byte* const bytes = new std::byte[size + 1]{};
        std::size_t n = 0;
        for (const Char c : text) {
            for (const std::byte b : std::bit_cast<std::array<std::byte, sizeof(Char)>>(c)) { bytes[n++] = b; }
        }
        const std::uint64_t hash = fast_hash_bytes(std::span<const std::byte>(bytes, size));
        delete[] bytes;
        return hash;
    } else {
        return fast_hash_bytes(std::as_bytes(std::span<const Char>(text.data(), text.size())));
    }
}

}  // namespace detail

// Read-only map with a fixed set of string keys, for tables of names known when the program is written. Everything is
// computed by the compiler, so a `constexpr` map costs nothing at startup and a key that occurs twice is a compile
// error. The keys are views: their characters must be constants too (string literals).
//
//     constexpr std::pair<std::string_view, int> NAMES[]{{"one", 1}, {"two", 2}};
//     constexpr ht::FrozenStringMap MAP(NAMES);          // or MAP(NAMES, MORE_NAMES): several arrays, one map
//     if (const int* value = MAP.get(text)) { ... }
//
// Perfect hashing with one displacement per bucket: every key has a slot of its own, so a lookup compares at most one
// key. The hash is not keyed, yet crafted input cannot slow a lookup down: there is no chain to make longer.
// Time: O(L) worst case per lookup of a text of length L; O(1) if it is longer than every key
// Space: O(N) for N entries, inside the object
template <class Value, class Char, std::size_t N>
class FrozenStringMap {
    static_assert(N > 0 && N < std::numeric_limits<std::uint16_t>::max(), "FrozenStringMap holds 1 to 65534 entries");

public:
    using view_type = std::basic_string_view<Char>;
    using key_type = view_type;
    using mapped_type = Value;
    using value_type = std::pair<view_type, Value>;
    using size_type = std::size_t;
    using const_iterator = typename std::array<value_type, N>::const_iterator;

    // The entries of one or more arrays of pairs (key, value), in that order. Does not compile if a key occurs twice.
    // Time: O(N) expected plus the length of the keys, all while compiling  Space: O(N)
    template <class... Entry, std::size_t... Sizes>
        requires(sizeof...(Sizes) > 0 && (Sizes + ...) == N)
    consteval explicit FrozenStringMap(const Entry (&... lists)[Sizes])
        : FrozenStringMap(std::make_index_sequence<N>(), std::tuple<std::span<const Entry>...>(lists...)) {}

    // Pointer to the value for `key`, or nullptr. Time: O(|key|) worst case, O(1) if it is longer than every key
    constexpr const Value* get(view_type key) const noexcept {
        if (key.size() > longest_) { return nullptr; }
        const std::uint64_t hash = detail::frozen_text_hash(key);
        const std::uint16_t position = slots_[slot_of(hash, shifts_[bucket_of(hash)])];
        if (position == 0) { return nullptr; }
        const value_type& entry = entries_[position - 1u];
        return entry.first == key ? &entry.second : nullptr;
    }
    // Time: O(|key|) worst case
    constexpr bool contains(view_type key) const noexcept { return get(key) != nullptr; }
    // Throws std::out_of_range if absent. Time: O(|key|) worst case
    constexpr const Value& at(view_type key) const {
        if (const Value* value = get(key)) { return *value; }
        throw std::out_of_range("ht::FrozenStringMap::at");
    }

    // Iteration is over std::pair<view_type, Value> in the order of the arrays. Time: O(1)
    constexpr const_iterator begin() const noexcept { return entries_.begin(); }
    // Time: O(1)
    constexpr const_iterator end() const noexcept { return entries_.end(); }
    // Time: O(1)
    static constexpr size_type size() noexcept { return N; }
    // Time: O(1)
    [[nodiscard]] static constexpr bool empty() noexcept { return false; }

private:
    static constexpr std::size_t kSlots = std::bit_ceil(N + N / 2);      // at most two thirds full
    static constexpr std::size_t kBuckets = std::bit_ceil(N / 3 + 1);    // at most three keys each on average

    std::array<value_type, N> entries_;
    std::array<std::uint16_t, kSlots> slots_{};       // position in entries_ + 1; 0 = free
    std::array<std::uint16_t, kBuckets> shifts_{};    // displacement of each bucket
    std::size_t longest_ = 0;                         // length of the longest key

    template <std::size_t... I, class Lists>
    consteval FrozenStringMap(std::index_sequence<I...>, const Lists& lists) : entries_{entry_at(lists, I)...} {
        build();
    }

    // Entry `index` of the arrays put one after the other. Time: O(arrays)
    template <std::size_t List = 0, class Lists>
    static consteval value_type entry_at(const Lists& lists, std::size_t index) {
        const auto& list = std::get<List>(lists);
        if constexpr (List + 1 < std::tuple_size_v<Lists>) {
            if (index >= list.size()) { return entry_at<List + 1>(lists, index - list.size()); }
        }
        return value_type(list[index].first, list[index].second);
    }

    // Time: O(1)
    static constexpr std::size_t bucket_of(std::uint64_t hash) noexcept {
        return static_cast<std::size_t>(hash % kBuckets);
    }
    // Time: O(1)
    static constexpr std::size_t slot_of(std::uint64_t hash, std::uint16_t shift) noexcept {
        return static_cast<std::size_t>(fast_mix(hash + shift) % kSlots);
    }

    // Groups the keys by bucket and places the buckets, the largest first while most slots are free.
    // Time: O(N) expected plus the length of the keys
    consteval void build() {
        std::uint64_t hashes[N]{};
        std::size_t ends[kBuckets + 1]{};     // the keys of bucket b are members[ends[b]] to members[ends[b + 1] - 1]
        std::uint16_t members[N]{};
        for (std::size_t i = 0; i < N; ++i) {
            const view_type key = entries_[i].first;
            if (key.size() > longest_) { longest_ = key.size(); }
            hashes[i] = detail::frozen_text_hash(key);
            ++ends[bucket_of(hashes[i])];
        }
        std::size_t largest = 0;
        for (std::size_t b = 0, total = 0; b <= kBuckets; ++b) {
            if (ends[b] > largest) { largest = ends[b]; }
            total += ends[b];
            ends[b] = total;
        }
        for (std::size_t i = N; i-- > 0;) { members[--ends[bucket_of(hashes[i])]] = static_cast<std::uint16_t>(i); }
        for (std::size_t size = largest; size > 0; --size) {
            for (std::size_t b = 0; b < kBuckets; ++b) {
                if (ends[b + 1] - ends[b] == size) { place(b, members + ends[b], size, hashes); }
            }
        }
    }

    // Finds the first displacement that puts every key of a bucket in a free slot. Does not compile if two are equal.
    // Time: O(size) expected per displacement tried, O(size^2) for the comparison
    consteval void place(std::size_t bucket, const std::uint16_t* members, std::size_t size, const std::uint64_t* hashes) {
        for (std::size_t i = 1; i < size; ++i) {
            for (std::size_t k = 0; k < i; ++k) {
                if (hashes[members[i]] != hashes[members[k]]) { continue; }
                if (entries_[members[i]].first == entries_[members[k]].first) {
                    throw "ht::FrozenStringMap: a key occurs twice";
                }
                throw "ht::FrozenStringMap: two keys have the same 64-bit hash";
            }
        }
        for (std::uint16_t shift = 0; shift < std::numeric_limits<std::uint16_t>::max(); ++shift) {
            std::size_t placed = 0;
            for (; placed < size; ++placed) {
                std::uint16_t& slot = slots_[slot_of(hashes[members[placed]], shift)];
                if (slot != 0) { break; }
                slot = static_cast<std::uint16_t>(members[placed] + 1);
            }
            if (placed == size) {
                shifts_[bucket] = shift;
                return;
            }
            while (placed > 0) { slots_[slot_of(hashes[members[--placed]], shift)] = 0; }
        }
        throw "ht::FrozenStringMap: no displacement fits";
    }
};

// The types and the size follow from the arrays. Time: O(1)
template <class... Entry, std::size_t... Sizes>
FrozenStringMap(const Entry (&... lists)[Sizes])
    -> FrozenStringMap<typename std::tuple_element_t<0, std::tuple<Entry...>>::second_type,
                       typename std::remove_cv_t<
                           typename std::tuple_element_t<0, std::tuple<Entry...>>::first_type>::value_type,
                       (Sizes + ...)>;

}  // namespace ht

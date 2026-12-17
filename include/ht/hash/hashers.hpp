#pragma once
// Ready-to-use hasher function objects for containers.
//
//   FastHash<T>     non-keyed and fast; not resistant to chosen-key collisions
//   SeededHash<T>   SipHash-1-3 under the per-process random key; hash values differ between runs
//   KeyedHash<T>    SipHash-1-3 under a key stored in the hasher (stateful); deterministic for a given key
//   Identity<T>     the value itself, for integers, enums and pointers that already are hashes
//   DefaultHash<T>  FastHash for integral, enum, floating and non-string pointer keys, SeededHash for everything else
//
// `T = void` (the default) makes a transparent hasher: `operator()` accepts any supported type and the hasher declares
// `is_transparent`, so it enables heterogeneous lookup. Because all string-like types hash identically
// (ht/hash/value.hpp), `SeededHash<>` finds a std::string key from a std::string_view or a string literal.
// A hasher's results must not be stored, serialized, or used to decide any output order.

#include "ht/detail/config.hpp"
#include "ht/hash/engines.hpp"
#include "ht/hash/value.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace ht {

// Hasher for keys of type T using Engine. Stateless engines make this an empty class.
// Time: operator() is O(|key|) for text and ranges, O(1) for scalars; composite keys add their parts
// Space: O(sizeof(Engine))
template <HashEngine Engine, class T = void>
struct BasicHasher {
    using engine_type = Engine;

    HT_NO_UNIQUE_ADDRESS Engine engine{};

    constexpr BasicHasher() = default;
    // Time: O(1)
    constexpr explicit BasicHasher(Engine e) noexcept(std::is_nothrow_move_constructible_v<Engine>)
        : engine(std::move(e)) {}

    // Time: O(|key|) for text and ranges, O(1) for scalars
    constexpr std::size_t operator()(const T& key) const {
        return static_cast<std::size_t>(hash_value(engine, key));
    }
};

// Transparent form: accepts any type hash_value supports.
// Time: operator() is O(|key|) for text and ranges, O(1) for scalars  Space: O(sizeof(Engine))
template <HashEngine Engine>
struct BasicHasher<Engine, void> {
    using engine_type = Engine;
    using is_transparent = void;

    HT_NO_UNIQUE_ADDRESS Engine engine{};

    constexpr BasicHasher() = default;
    // Time: O(1)
    constexpr explicit BasicHasher(Engine e) noexcept(std::is_nothrow_move_constructible_v<Engine>)
        : engine(std::move(e)) {}

    // Time: O(|key|) for text and ranges, O(1) for scalars
    template <class K>
    constexpr std::size_t operator()(const K& key) const {
        return static_cast<std::size_t>(hash_value(engine, key));
    }
};

// Non-keyed fast hasher. Time: operator() is O(|key|) for text and ranges, O(1) for scalars  Space: O(1) (empty)
template <class T = void>
using FastHash = BasicHasher<FastEngine, T>;

// SipHash-1-3 hasher under the per-process random key. Time: operator() is O(|key|) for text and ranges, O(1) for scalars  Space: O(1) (empty)
template <class T = void>
using SeededHash = BasicHasher<ProcessSipEngine, T>;

// SipHash-1-3 hasher under a key stored in the object: `KeyedHash<>{SipEngine{key}}`. The default-constructed key is
// zero. Time: operator() is O(|key|) for text and ranges, O(1) for scalars  Space: O(1) (16 bytes)
template <class T = void>
using KeyedHash = BasicHasher<SipEngine, T>;

namespace detail {

// Time: O(1)
template <class K>
constexpr std::size_t identity_value(const K& key) noexcept {
    if constexpr (std::is_enum_v<K>) {
        return static_cast<std::size_t>(static_cast<std::underlying_type_t<K>>(key));
    } else if constexpr (std::is_pointer_v<K>) {
        return static_cast<std::size_t>(std::bit_cast<std::uintptr_t>(key));
    } else {
        static_assert(std::is_integral_v<K>, "ht::Identity needs an integral, enum or pointer key");
        return static_cast<std::size_t>(key);
    }
}

}  // namespace detail

// Returns the key itself as the hash. Only sensible when keys are already well distributed (hash values, random ids)
// and the table uses the low bits; sequential integers will cluster. Empty class.
// Time: O(1)  Space: O(1)
template <class T = void>
struct Identity {
    // Time: O(1)
    constexpr std::size_t operator()(const T& key) const noexcept { return detail::identity_value(key); }
};

// Transparent form. Time: O(1)  Space: O(1)
template <>
struct Identity<void> {
    using is_transparent = void;

    // Time: O(1)
    template <class K>
    constexpr std::size_t operator()(const K& key) const noexcept {
        return detail::identity_value(key);
    }
};

namespace detail {

template <class T>
inline constexpr bool prefers_fast_hash_v =
    std::is_arithmetic_v<T> || std::is_enum_v<T> ||
    (std::is_pointer_v<T> && !is_char_type_v<std::remove_cv_t<std::remove_pointer_t<T>>>);

template <class T>
struct DefaultHashSelect {
    using type = std::conditional_t<prefers_fast_hash_v<T>, FastHash<T>, SeededHash<T>>;
};

template <>
struct DefaultHashSelect<void> {
    using type = SeededHash<void>;
};

}  // namespace detail

// The hasher containers use when none is given: fast for numbers, enums and object pointers (which an attacker cannot
// usually choose), keyed SipHash for strings and composite keys. `DefaultHash<>` is the transparent SeededHash.
template <class T = void>
using DefaultHash = typename detail::DefaultHashSelect<T>::type;

}  // namespace ht

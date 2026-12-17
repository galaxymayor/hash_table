#pragma once
// ht::hash_value(engine, x): hashes a value of (almost) any type with any hash engine.
//
// Supported types, checked in this order:
//   1. Types with an ADL function `ht_hash(const Engine&, const T&)` returning something convertible to uint64_t
//      (the customization point; build it from ht::hash_all).
//   2. std::nullptr_t; integral types (sign-extended or zero-extended to 64 bits); enums (as the underlying type);
//      floating point types (hashed as double, with -0.0 equal to +0.0 and every NaN equal to every other NaN).
//   3. Pointers. Pointers to character types are hashed as the NUL-terminated string they point to (null pointer: the
//      empty string); every other pointer is hashed by address.
//   4. Arrays of character types, hashed as the string up to the first NUL (so string literals hash like std::string).
//   5. Contiguous ranges of integral elements (std::string, std::string_view, std::vector<int>, std::span, std::array,
//      arrays of other integral types): hashed as their raw bytes. All string-like types with the same character type
//      therefore hash identically, which makes heterogeneous lookup work.
//   6. Tuple-like types (std::pair, std::tuple): their elements combined in order; pair<A,B> and tuple<A,B> agree.
//   7. std::optional, std::variant, std::monostate, std::chrono::duration, std::chrono::time_point.
//   8. Types with an enabled std::hash specialization (std::filesystem::path, std::bitset, smart pointers, ...).
//   9. Other input ranges: ordered containers hash their elements in order and their length; unordered containers
//      (those with member types `hasher` and `key_equal`) hash order-independently.
// Anything else is a compile error. Equal values of one type always hash equally, provided the type's operator== is
// consistent with the rules above. Values of different numeric types (int and double) are not hashed alike.
//
// Scalars, tuples of scalars and tuples/optionals of such can be hashed in constant expressions with FastEngine and
// SipEngine; text and ranges cannot (std::as_bytes is not constexpr).
//
// An engine provides the three operations below; see ht/hash/engines.hpp.

#include <bit>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace ht {

template <class E>
concept HashEngine = requires(const E& engine, std::span<const std::byte> data, std::uint64_t value) {
    { engine.bytes(data) } -> std::same_as<std::uint64_t>;
    { engine.integer(value) } -> std::same_as<std::uint64_t>;
    { engine.combine(value, value) } -> std::same_as<std::uint64_t>;
};

// Hashes `value` with `engine`. Time: O(size of the value) for strings and ranges, O(1) for scalars; recursive types
// add the cost of their parts. Space: O(1) (O(depth) stack for nested types).
template <HashEngine E, class T>
constexpr std::uint64_t hash_value(const E& engine, const T& value);

// Hashes several values as one sequence; `hash_all(e, a, b)` equals `hash_value(e, std::tuple(a, b))`. This is the
// helper for writing `ht_hash` customizations.
// Time: O(sum of the costs of the parts)  Space: O(1)
template <HashEngine E, class... Ts>
constexpr std::uint64_t hash_all(const E& engine, const Ts&... values) {
    std::uint64_t hash = sizeof...(Ts);
    ((hash = engine.combine(hash, hash_value(engine, values))), ...);
    return hash;
}

namespace detail {

template <class T>
inline constexpr bool is_char_type_v =
    std::is_same_v<std::remove_cv_t<T>, char> || std::is_same_v<std::remove_cv_t<T>, wchar_t> ||
    std::is_same_v<std::remove_cv_t<T>, char8_t> || std::is_same_v<std::remove_cv_t<T>, char16_t> ||
    std::is_same_v<std::remove_cv_t<T>, char32_t>;

template <class E, class T>
concept has_adl_hash = requires(const E& engine, const T& value) {
    { ht_hash(engine, value) } -> std::convertible_to<std::uint64_t>;
};

template <class T>
concept byte_hashable_range =
    std::ranges::contiguous_range<const T> && std::ranges::sized_range<const T> &&
    std::integral<std::remove_cv_t<std::ranges::range_value_t<const T>>>;

template <class T>
concept tuple_like = requires { std::tuple_size<T>::value; };

template <class T>
concept unordered_container = requires { typename T::hasher; typename T::key_equal; };

template <class T>
concept std_hashable = requires(const T& value) {
    { std::hash<T>{}(value) } -> std::convertible_to<std::size_t>;
};

template <class T> struct is_duration : std::false_type {};
template <class R, class P> struct is_duration<std::chrono::duration<R, P>> : std::true_type {};
template <class T> struct is_time_point : std::false_type {};
template <class C, class D> struct is_time_point<std::chrono::time_point<C, D>> : std::true_type {};
template <class T> struct is_optional : std::false_type {};
template <class T> struct is_optional<std::optional<T>> : std::true_type {};
template <class T> struct is_variant : std::false_type {};
template <class... Ts> struct is_variant<std::variant<Ts...>> : std::true_type {};

template <class T>
inline constexpr bool always_false_v = false;

// Time: O(sum of parts)  Space: O(1)
template <class E, class T, std::size_t... I>
constexpr std::uint64_t hash_tuple(const E& engine, const T& value, std::index_sequence<I...>) {
    std::uint64_t hash = sizeof...(I);
    using std::get;
    ((hash = engine.combine(hash, ht::hash_value(engine, get<I>(value)))), ...);
    return hash;
}

}  // namespace detail

// Definition of the function declared above.
// Time: O(|value|) for text and ranges, O(1) for scalars; composite values add their parts  Space: O(nesting depth)
template <HashEngine E, class T>
constexpr std::uint64_t hash_value(const E& engine, const T& value) {
    if constexpr (detail::has_adl_hash<E, T>) {
        return static_cast<std::uint64_t>(ht_hash(engine, value));
    } else if constexpr (std::is_same_v<T, std::nullptr_t>) {
        return engine.integer(0);
    } else if constexpr (std::is_integral_v<T>) {
        if constexpr (std::is_signed_v<T>) {
            return engine.integer(static_cast<std::uint64_t>(static_cast<std::int64_t>(value)));
        } else {
            return engine.integer(static_cast<std::uint64_t>(value));
        }
    } else if constexpr (std::is_enum_v<T>) {
        return ht::hash_value(engine, static_cast<std::underlying_type_t<T>>(value));
    } else if constexpr (std::is_floating_point_v<T>) {
        const double number = static_cast<double>(value);
        if (number != number) { return engine.integer(0x7ff8000000000000ULL); }
        if (number == 0) { return engine.integer(0); }
        return engine.integer(std::bit_cast<std::uint64_t>(number));
    } else if constexpr (std::is_pointer_v<T>) {
        using Pointee = std::remove_cv_t<std::remove_pointer_t<T>>;
        if constexpr (detail::is_char_type_v<Pointee>) {
            const std::basic_string_view<Pointee> text = value == nullptr ? std::basic_string_view<Pointee>{}
                                                                           : std::basic_string_view<Pointee>(value);
            return engine.bytes(std::as_bytes(std::span<const Pointee>(text.data(), text.size())));
        } else {
            return engine.integer(static_cast<std::uint64_t>(std::bit_cast<std::uintptr_t>(value)));
        }
    } else if constexpr (std::is_array_v<T> && detail::is_char_type_v<std::remove_extent_t<T>>) {
        using Char = std::remove_cv_t<std::remove_extent_t<T>>;
        constexpr std::size_t capacity = std::extent_v<T>;
        std::size_t length = 0;
        while (length < capacity && value[length] != Char{}) { ++length; }
        return engine.bytes(std::as_bytes(std::span<const Char>(static_cast<const Char*>(value), length)));
    } else if constexpr (detail::byte_hashable_range<T>) {
        const auto* data = std::ranges::data(value);
        const std::size_t size = static_cast<std::size_t>(std::ranges::size(value));
        return engine.bytes(std::as_bytes(std::span(data, size)));
    } else if constexpr (detail::tuple_like<T> && !std::ranges::range<T>) {
        return detail::hash_tuple(engine, value, std::make_index_sequence<std::tuple_size_v<T>>{});
    } else if constexpr (std::is_same_v<T, std::monostate>) {
        return engine.integer(0x6d6f6e6f73746174ULL);
    } else if constexpr (detail::is_optional<T>::value) {
        if (!value.has_value()) { return engine.integer(0x6e756c6c6f707431ULL); }
        return engine.combine(1, ht::hash_value(engine, *value));
    } else if constexpr (detail::is_variant<T>::value) {
        if (value.valueless_by_exception()) { return engine.integer(~std::uint64_t{0}); }
        return std::visit(
            [&engine, &value](const auto& alternative) {
                return engine.combine(static_cast<std::uint64_t>(value.index()), ht::hash_value(engine, alternative));
            },
            value);
    } else if constexpr (detail::is_duration<T>::value) {
        return ht::hash_value(engine, value.count());
    } else if constexpr (detail::is_time_point<T>::value) {
        return ht::hash_value(engine, value.time_since_epoch());
    } else if constexpr (detail::std_hashable<T>) {
        return engine.integer(static_cast<std::uint64_t>(std::hash<T>{}(value)));
    } else if constexpr (std::ranges::input_range<const T>) {
        if constexpr (detail::unordered_container<T>) {
            std::uint64_t sum = 0;
            std::uint64_t count = 0;
            for (const auto& element : value) {
                sum += engine.integer(ht::hash_value(engine, element));
                ++count;
            }
            return engine.combine(sum, count);
        } else {
            std::uint64_t hash = 0;
            std::uint64_t count = 0;
            for (const auto& element : value) {
                hash = engine.combine(hash, ht::hash_value(engine, element));
                ++count;
            }
            return engine.combine(hash, count);
        }
    } else {
        static_assert(detail::always_false_v<T>,
                      "ht: no hash for this type; define ht_hash(const Engine&, const T&) next to it, or specialize std::hash");
    }
}

}  // namespace ht

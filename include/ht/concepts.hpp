#pragma once
// Concepts describing the policy types accepted by ht containers.

#include <concepts>
#include <cstddef>

namespace ht {

// H is a copyable function object mapping a K to a std::size_t. Time: as H.
template <class H, class K>
concept Hasher = std::copy_constructible<H> && requires(const H& hasher, const K& key) {
    { hasher(key) } -> std::convertible_to<std::size_t>;
};

// E is a copyable function object comparing two keys. Time: as E.
template <class E, class K>
concept KeyEqual = std::copy_constructible<E> && requires(const E& equal, const K& a, const K& b) {
    { equal(a, b) } -> std::convertible_to<bool>;
};

// T opts in to heterogeneous lookup by declaring `using is_transparent = void;` (or any type).
template <class T>
concept Transparent = requires { typename T::is_transparent; };

}  // namespace ht

// Tests for hash_value dispatch, the engines and the hasher function objects.
#include "check.hpp"
#include "ht/ht.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <list>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

namespace user {
struct Point {
    int x;
    std::string label;
};
template <class E>
std::uint64_t ht_hash(const E& engine, const Point& p) {
    return ht::hash_all(engine, p.x, p.label);
}
}  // namespace user

namespace {

enum class Color : std::uint8_t { Red = 1, Green = 2 };
enum Plain { A = 7, B = 9 };

// Properties that must hold for every engine.
template <class Hasher>
void common_properties(const Hasher& h) {
    // Every string-like type with the same character type hashes alike.
    const std::string s = "hello";
    const std::string_view sv = "hello";
    const char* const cstr = "hello";
    char array[6] = "hello";
    HT_CHECK(h(s) == h(sv));
    HT_CHECK(h(s) == h(cstr));
    HT_CHECK(h(s) == h("hello"));
    HT_CHECK(h(s) == h(array));
    HT_CHECK(h(s) != h(std::string("hellp")));
    HT_CHECK(h(std::string()) == h(""));
    HT_CHECK(h(std::string()) == h(static_cast<const char*>(nullptr)));
    HT_CHECK(h(std::u32string(U"hello")) == h(std::u32string_view(U"hello")));
    HT_CHECK(h(std::u32string(U"hello")) == h(U"hello"));
    HT_CHECK(h(std::wstring(L"hello")) == h(L"hello"));
    // A buffer with an embedded NUL still hashes all of its bytes when it is a std::string.
    HT_CHECK(h(std::string("ab\0cd", 5)) != h(std::string("ab")));

    // Contiguous integral ranges agree with each other.
    const std::vector<int> v = {1, 2, 3};
    const std::array<int, 3> arr = {1, 2, 3};
    const int raw[3] = {1, 2, 3};
    HT_CHECK(h(v) == h(arr));
    HT_CHECK(h(v) == h(std::span<const int>(v)));
    HT_CHECK(h(v) == h(raw));
    HT_CHECK(h(v) != h(std::vector<int>{1, 2, 4}));
    HT_CHECK(h(std::vector<int>{}) != h(std::vector<int>{0}));

    // Integers: sign extension makes equal values of different widths agree.
    HT_CHECK(h(std::int32_t{-5}) == h(std::int64_t{-5}));
    HT_CHECK(h(std::uint8_t{200}) == h(std::uint64_t{200}));
    HT_CHECK(h(1) != h(2));
    HT_CHECK(h(true) == h(1));
    HT_CHECK(h(nullptr) == h(static_cast<int*>(nullptr)));

    // Enums hash as their underlying type.
    HT_CHECK(h(Color::Green) == h(std::uint8_t{2}));
    HT_CHECK(h(B) == h(static_cast<int>(B)));
    HT_CHECK(h(Color::Red) != h(Color::Green));

    // Floating point: signed zeros equal, NaNs equal, float and double of equal value equal.
    HT_CHECK(h(0.0) == h(-0.0));
    HT_CHECK(h(0.0f) == h(-0.0));
    HT_CHECK(h(std::nan("")) == h(std::numeric_limits<double>::quiet_NaN()));
    HT_CHECK(h(std::nan("")) == h(-std::nan("")));
    HT_CHECK(h(1.5f) == h(1.5));
    HT_CHECK(h(1.5) != h(2.5));
    HT_CHECK(h(std::numeric_limits<double>::infinity()) != h(-std::numeric_limits<double>::infinity()));

    // Pointers hash by address (non-character) and differ.
    int a = 0;
    int b = 0;
    HT_CHECK(h(&a) == h(&a));
    HT_CHECK(h(&a) != h(&b));

    // Tuple-like types.
    HT_CHECK(h(std::pair<int, std::string>{1, "x"}) == h(std::tuple<int, std::string>{1, "x"}));
    HT_CHECK(h(std::pair<int, int>{1, 2}) != h(std::pair<int, int>{2, 1}));
    HT_CHECK(h(std::tuple<>{}) != h(std::tuple<int>{0}));
    HT_CHECK(h(std::pair<std::string, std::string>{"ab", "c"}) != h(std::pair<std::string, std::string>{"a", "bc"}));

    // optional, variant, monostate.
    HT_CHECK(h(std::optional<int>{}) != h(std::optional<int>{0}));
    HT_CHECK(h(std::optional<int>{5}) == h(std::optional<int>{5}));
    HT_CHECK(h(std::optional<int>{5}) != h(std::optional<int>{6}));
    using V = std::variant<int, long>;
    HT_CHECK(h(V{std::in_place_index<0>, 5}) != h(V{std::in_place_index<1>, 5}));
    HT_CHECK(h(V{std::in_place_index<0>, 5}) == h(V{std::in_place_index<0>, 5}));
    HT_CHECK(h(std::monostate{}) == h(std::monostate{}));

    // Ordered containers: order and length matter, equal contents agree across container types of equal element type.
    HT_CHECK(h(std::list<int>{1, 2, 3}) == h(std::list<int>{1, 2, 3}));
    HT_CHECK(h(std::list<int>{1, 2, 3}) != h(std::list<int>{3, 2, 1}));
    HT_CHECK(h(std::set<int>{1, 2, 3}) == h(std::set<int>{3, 2, 1}));
    HT_CHECK(h(std::map<int, std::string>{{1, "a"}, {2, "b"}}) != h(std::map<int, std::string>{{1, "a"}, {2, "c"}}));
    HT_CHECK(h(std::vector<std::string>{"a", "b"}) != h(std::vector<std::string>{"ab"}));
    HT_CHECK(h(std::vector<std::vector<int>>{{1}, {2, 3}}) != h(std::vector<std::vector<int>>{{1, 2}, {3}}));

    // Unordered containers hash independent of iteration order.
    std::unordered_set<int> forward;
    std::unordered_set<int> backward;
    forward.reserve(7);
    backward.reserve(1000);  // different bucket counts give different iteration orders
    for (int i = 0; i < 50; ++i) { forward.insert(i); }
    for (int i = 49; i >= 0; --i) { backward.insert(i); }
    HT_CHECK(h(forward) == h(backward));
    backward.erase(0);
    HT_CHECK(h(forward) != h(backward));
    std::unordered_map<std::string, int> m1 = {{"a", 1}, {"b", 2}};
    std::unordered_map<std::string, int> m2 = {{"b", 2}, {"a", 1}};
    HT_CHECK(h(m1) == h(m2));

    // chrono.
    using namespace std::chrono_literals;
    HT_CHECK(h(5ms) == h(5ms));
    HT_CHECK(h(5ms) != h(6ms));
    HT_CHECK(h(std::chrono::sys_seconds{10s}) == h(std::chrono::sys_seconds{10s}));
    HT_CHECK(h(std::chrono::sys_seconds{10s}) != h(std::chrono::sys_seconds{11s}));

    // std::hash fallback (std::filesystem::path is also a range of paths: the fallback must win).
    HT_CHECK(h(std::filesystem::path("a/b")) == h(std::filesystem::path("a/b")));
    HT_CHECK(h(std::filesystem::path("a/b")) != h(std::filesystem::path("a/c")));

    // ADL customization agrees with hashing the same parts as a tuple.
    HT_CHECK(h(user::Point{1, "x"}) == h(user::Point{1, "x"}));
    HT_CHECK(h(user::Point{1, "x"}) != h(user::Point{2, "x"}));
    HT_CHECK(h(user::Point{1, "x"}) == h(std::tuple<int, std::string>{1, "x"}));
}

void transparent_hashers_all_types() {
    common_properties(ht::FastHash<>{});
    common_properties(ht::SeededHash<>{});
    common_properties(ht::KeyedHash<>{});
    common_properties(ht::KeyedHash<>{ht::SipEngine{{123, 456}}});
    common_properties(ht::DefaultHash<>{});
}

void typed_hashers() {
    const ht::FastHash<std::string> fast;
    const ht::SeededHash<std::string> seeded;
    HT_CHECK(fast("abc") == fast(std::string("abc")));
    HT_CHECK(seeded("abc") == seeded(std::string("abc")));
    HT_CHECK(ht::FastHash<int>{}(7) == ht::FastHash<>{}(7));
    HT_CHECK((ht::FastHash<std::pair<int, int>>{}(std::pair{1, 2}) == ht::FastHash<>{}(std::pair{1, 2})));
}

void engines_differ_and_keys_matter() {
    HT_CHECK(ht::FastHash<>{}(std::string("abc")) != ht::KeyedHash<>{}(std::string("abc")));
    const ht::KeyedHash<> k1{ht::SipEngine{{1, 2}}};
    const ht::KeyedHash<> k2{ht::SipEngine{{1, 3}}};
    HT_CHECK(k1(std::string("abc")) != k2(std::string("abc")));
    HT_CHECK(k1(42) != k2(42));
    HT_CHECK(k1(std::pair{1, 2}) != k2(std::pair{1, 2}));
    // A string key under SipEngine is exactly SipHash-1-3 of its bytes.
    const ht::HashKey key{0x0123456789abcdefULL, 0xfedcba9876543210ULL};
    const std::string text = "the quick brown fox";
    HT_CHECK(ht::KeyedHash<>{ht::SipEngine{key}}(text) ==
             static_cast<std::size_t>(ht::siphash13(key, std::as_bytes(std::span(text)))));
    // The process key is stable within the run.
    HT_CHECK(ht::SeededHash<>{}(text) == ht::SeededHash<>{}(text));
    HT_CHECK(ht::SeededHash<>{}(text) == static_cast<std::size_t>(ht::siphash13(ht::process_hash_key(), std::as_bytes(std::span(text)))));
}

void constexpr_hashing() {
    // Scalars and tuples of scalars can be hashed in constant expressions; text cannot (std::as_bytes is not constexpr).
    constexpr std::size_t number = ht::FastHash<>{}(12345);
    HT_CHECK(number == ht::FastHash<>{}(12345));
    constexpr std::size_t keyed = ht::KeyedHash<>{}(std::pair<int, long>{3, 4});
    HT_CHECK(keyed == ht::KeyedHash<>{}(std::pair<int, long>{3, 4}));
    constexpr std::size_t combined = ht::hash_combine(ht::hash_combine(0, 1), 2);
    HT_CHECK(combined == ht::hash_combine(ht::hash_combine(0, 1), 2));
}

void identity_hasher() {
    HT_CHECK(ht::Identity<>{}(42) == 42u);
    HT_CHECK(ht::Identity<int>{}(-1) == static_cast<std::size_t>(-1));
    HT_CHECK(ht::Identity<Color>{}(Color::Green) == 2u);
    int x = 0;
    HT_CHECK(ht::Identity<>{}(&x) == reinterpret_cast<std::uintptr_t>(&x));
}

void heterogeneous_lookup_in_std_containers() {
    std::unordered_set<std::string, ht::SeededHash<>, std::equal_to<>> set = {"abc", "def"};
    HT_CHECK(set.contains(std::string_view("abc")));
    HT_CHECK(set.contains("def"));
    HT_CHECK(!set.contains("xyz"));
    std::unordered_map<std::string, int, ht::FastHash<>, std::equal_to<>> map = {{"one", 1}};
    HT_CHECK(map.find(std::string_view("one")) != map.end());
    HT_CHECK(map.find("two") == map.end());
    std::unordered_map<std::pair<int, int>, int, ht::FastHash<std::pair<int, int>>> pairs;
    pairs[{1, 2}] = 3;
    HT_CHECK((pairs.at({1, 2}) == 3));
}

void traits_and_selection() {
    static_assert(ht::HashEngine<ht::FastEngine>);
    static_assert(ht::HashEngine<ht::SipEngine>);
    static_assert(ht::HashEngine<ht::ProcessSipEngine>);
    static_assert(ht::Hasher<ht::SeededHash<>, std::string>);
    static_assert(ht::Hasher<ht::FastHash<int>, int>);
    static_assert(ht::Hasher<ht::Identity<>, int>);
    static_assert(ht::KeyEqual<std::equal_to<>, std::string>);
    static_assert(ht::Transparent<ht::SeededHash<>>);
    static_assert(ht::Transparent<std::equal_to<>>);
    static_assert(!ht::Transparent<ht::SeededHash<std::string>>);
    static_assert(std::is_same_v<ht::DefaultHash<int>, ht::FastHash<int>>);
    static_assert(std::is_same_v<ht::DefaultHash<double>, ht::FastHash<double>>);
    static_assert(std::is_same_v<ht::DefaultHash<Color>, ht::FastHash<Color>>);
    static_assert(std::is_same_v<ht::DefaultHash<int*>, ht::FastHash<int*>>);
    static_assert(std::is_same_v<ht::DefaultHash<const char*>, ht::SeededHash<const char*>>);
    static_assert(std::is_same_v<ht::DefaultHash<std::string>, ht::SeededHash<std::string>>);
    static_assert(std::is_same_v<ht::DefaultHash<>, ht::SeededHash<>>);
    // Stateless hashers cost nothing when stored in a table.
    static_assert(std::is_empty_v<ht::FastHash<int>>);
    static_assert(std::is_empty_v<ht::SeededHash<>>);
    static_assert(sizeof(ht::KeyedHash<>) == sizeof(ht::HashKey));
    HT_CHECK(true);
}

void all() {
    transparent_hashers_all_types();
    typed_hashers();
    engines_differ_and_keys_matter();
    constexpr_hashing();
    identity_hasher();
    heterogeneous_lookup_in_std_containers();
    traits_and_selection();
}

}  // namespace

HT_TEST_MAIN(all)

// FrozenStringMap: tables built by the compiler, checked against a linear search over the same entries.
#include "check.hpp"
#include "ht/ht.hpp"

#include <array>
#include <cstddef>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace {

using Entry = std::pair<std::string_view, int>;

constexpr Entry ONE[]{{"only", 1}};
constexpr Entry NAMES[]{{"", 0}, {"a", 1}, {"b", 2}, {"ab", 3}, {"ba", 4}, {"abc", 5}, {"key-with-17-chars", 6}};
constexpr std::pair<const std::string_view, int> MORE[]{{"more", 7}, {"than", 8}, {"one", 9}, {"array", 10}};
constexpr Entry TWICE[]{{"a", 1}, {"b", 2}, {"a", 3}};
constexpr Entry OVERLAP[]{{"x", 1}, {"ab", 2}};

constexpr ht::FrozenStringMap SINGLE(ONE);
constexpr ht::FrozenStringMap JOINED(NAMES, MORE);

// Lookups in constant expressions.
static_assert(SINGLE.size() == 1 && *SINGLE.get("only") == 1 && !SINGLE.contains("") && !SINGLE.contains("onlx"));
static_assert(JOINED.size() == 11 && JOINED.at("") == 0 && JOINED.at("array") == 10 && !JOINED.contains("arrax"));
static_assert(std::is_same_v<decltype(JOINED)::mapped_type, int> && !JOINED.empty());

// Whether a map can be built from the arrays: a key that occurs twice must be a compile error.
template <const auto&... Lists>
concept Buildable = requires { typename std::integral_constant<int, *ht::FrozenStringMap(Lists...).begin()->first.data()>; };
static_assert(Buildable<ONE> && Buildable<MORE> && Buildable<MORE, OVERLAP>);
static_assert(!Buildable<TWICE>);
static_assert(!Buildable<OVERLAP, ONE, NAMES>);   // "ab" is in two of the arrays

// Characters of generated keys, "k0" to "k<Count - 1>" with a tail that makes some of them long.
template <class Char, std::size_t Count>
struct Generated {
    static constexpr std::size_t WIDTH = 120;
    std::array<std::array<Char, WIDTH>, Count> text{};
    std::array<std::size_t, Count> length{};

    consteval Generated() {
        for (std::size_t i = 0; i < Count; ++i) {
            std::size_t n = 0;
            text[i][n++] = Char('k');
            for (std::size_t rest = i; n == 1 || rest != 0; rest /= 10) { text[i][n++] = static_cast<Char>('0' + rest % 10); }
            for (std::size_t tail = i % 7 == 0 ? i % 100 : 0; tail != 0; --tail) { text[i][n++] = Char('x'); }
            length[i] = n;
        }
    }
};
template <class Char, std::size_t Count>
constexpr Generated<Char, Count> GENERATED{};

template <class Char, std::size_t Count>
struct Pairs {
    std::pair<std::basic_string_view<Char>, std::size_t> list[Count];

    template <std::size_t... I>
    consteval explicit Pairs(std::index_sequence<I...>)
        : list{{std::basic_string_view<Char>(GENERATED<Char, Count>.text[I].data(), GENERATED<Char, Count>.length[I]), I}...} {}
};
template <class Char, std::size_t Count>
constexpr Pairs<Char, Count> PAIRS{std::make_index_sequence<Count>()};
template <class Char, std::size_t Count>
constexpr ht::FrozenStringMap FROZEN(PAIRS<Char, Count>.list);

// Every key is found at run time, although the table was hashed by the compiler; changed keys are not.
template <class Char, std::size_t Count>
void generated() {
    const auto& map = FROZEN<Char, Count>;
    std::size_t next = 0;
    for (const auto& [key, value] : map) {
        HT_CHECK(value == next++);
        std::basic_string<Char> text(key);   // other characters in memory than the ones of the table
        HT_CHECK(map.get(text) != nullptr && *map.get(text) == value);
        text.back() = Char('?');
        HT_CHECK(!map.contains(text));
        text.append(1000, Char('x'));
        HT_CHECK(!map.contains(text));
        HT_CHECK(!map.contains(key.substr(0, 1)));
    }
    HT_CHECK(next == Count);
}

void small() {
    int expected = 0;
    for (const auto& [key, value] : JOINED) {
        HT_CHECK(value == expected++);
        HT_CHECK(JOINED.at(std::string(key)) == value);
    }
    HT_CHECK(expected == 11);
    HT_CHECK(!JOINED.contains(std::string(100'000, 'a')) && !JOINED.contains(std::string_view("a\0", 2)));
    bool threw = false;
    try {
        (void)JOINED.at("absent");
    } catch (const std::out_of_range&) { threw = true; }
    HT_CHECK(threw);
}

// Values without a default constructor, and function pointers as in a command table.
struct Command {
    int (*run)(int);
    int arity;
    constexpr Command(int (*f)(int), int n) : run(f), arity(n) {}
};
int twice(int x) { return 2 * x; }
int negate(int x) { return -x; }
constexpr std::pair<std::u32string_view, Command> COMMANDS[]{{U"twice", {twice, 1}}, {U"negate", {negate, 1}}};
constexpr ht::FrozenStringMap COMMAND_TABLE(COMMANDS);

void body() {
    small();
    generated<char, 1>();
    generated<char, 2>();
    generated<char, 3>();
    generated<char, 64>();
    generated<char8_t, 100>();
    generated<char16_t, 100>();
    generated<wchar_t, 100>();
    generated<char32_t, 400>();
    HT_CHECK(COMMAND_TABLE.at(U"twice").run(4) == 8 && COMMAND_TABLE.at(U"negate").run(4) == -4);
}

}  // namespace

HT_TEST_MAIN(body)

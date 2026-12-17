// M5 containers: StringMap/StringSet, Counter, MultiMap, DenseMap, BiMap, NodeMap/NodeSet.
#include "check.hpp"
#include "ht/ht.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

template <class Char>
std::basic_string<Char> make_key(int i) {
    std::basic_string<Char> s;
    for (const char c : "key" + std::to_string(i)) { s.push_back(static_cast<Char>(c)); }
    return s;
}

template <class Char>
void string_map_for() {
    ht::StringMap<int, Char> map;
    std::map<std::basic_string<Char>, int> model;
    for (int i = 0; i < 2000; ++i) {
        const auto key = make_key<Char>(i % 700);
        map[key] += i;
        model[key] += i;
    }
    HT_CHECK(map.size() == model.size());
    for (const auto& [key, value] : model) {
        std::basic_string_view<Char> view = key;
        HT_CHECK(map.contains(view) && map.at(view) == value && *map.get(view) == value);
    }
    HT_CHECK(!map.contains(make_key<Char>(9999)));
    HT_CHECK(map.erase(make_key<Char>(5)) == 1 && map.erase(make_key<Char>(5)) == 0);
    bool threw = false;
    try {
        (void)std::as_const(map)[make_key<Char>(5)];
    } catch (const std::out_of_range&) {
        threw = true;
    }
    HT_CHECK(threw);
    HT_CHECK(map.try_emplace(make_key<Char>(5), 42).second && map.at(make_key<Char>(5)) == 42);
    map.insert_or_assign(make_key<Char>(5), 43);
    HT_CHECK(map.at(make_key<Char>(5)) == 43);
}

void strings() {
    string_map_for<char>();
    string_map_for<wchar_t>();
    string_map_for<char8_t>();
    string_map_for<char16_t>();
    string_map_for<char32_t>();
    ht::StringMap<int> map;
    map["hello"] = 1;
    const char* c_string = "hello";
    HT_CHECK(map.contains(c_string) && map.contains(std::string("hello")) && map.contains(std::string_view("hello")));
    ht::StringSet set;
    HT_CHECK(set.insert("a") && !set.insert(std::string("a")) && set.insert("b"));
    HT_CHECK(set.contains("a") && set.size() == 2 && set.erase("a") == 1 && !set.contains("a"));
}

void counter() {
    ht::Counter<std::string> counter;
    for (int i = 0; i < 1000; ++i) { counter[std::string(1, static_cast<char>('a' + i % 5))]++; }
    counter.add("a", 10);
    HT_CHECK(counter.get("a") == 210 && counter.get("b") == 200 && counter.get("zzz") == 0);
    HT_CHECK(!counter.contains("zzz") && counter.size() == 5 && counter.total() == 1010);
    const auto top = counter.most_common(2);
    HT_CHECK(top.size() == 2 && top[0].first == "a" && top[0].second == 210 && top[1].second == 200);
    HT_CHECK(counter.most_common(100).size() == 5);
    HT_CHECK(counter.erase("a") == 1 && counter.total() == 800);
}

void multi_map() {
    ht::MultiMap<int, std::string> groups;
    groups.add(1, "a");
    groups.add(2, "b");
    groups[1].push_back("c");
    HT_CHECK(groups.size() == 2 && groups.count(1) == 2 && groups.count(3) == 0 && groups.total_values() == 3);
    HT_CHECK((*groups.get(1) == std::vector<std::string>{"a", "c"}) && groups.get(3) == nullptr);
    HT_CHECK(groups.shift_erase(1) == 1 && !groups.contains(1) && groups.count(2) == 1);
    HT_CHECK(groups.begin()->first == 2);
}

void dense_map() {
    ht::DenseMap<std::string> map(100);
    std::map<std::uint32_t, std::string> model;
    std::mt19937 rng(5);
    for (int i = 0; i < 5000; ++i) {
        const auto key = static_cast<std::uint32_t>(rng() % 3 == 0 ? 100 + rng() % 400 : rng() % 100);
        switch (rng() % 3) {
            case 0: {
                const auto [value, inserted] = map.try_emplace(key, std::to_string(i));
                HT_CHECK(inserted == !model.contains(key));
                if (inserted) { model[key] = std::to_string(i); }
                HT_CHECK(*value == model[key]);
                break;
            }
            case 1:
                HT_CHECK(map.erase(key) == model.erase(key));
                break;
            default:
                HT_CHECK(map.contains(key) == model.contains(key));
                if (model.contains(key)) { HT_CHECK(*map.get(key) == model[key]); }
        }
        HT_CHECK(map.size() == model.size());
    }
    std::map<std::uint32_t, std::string> seen;
    map.for_each([&](std::uint32_t key, const std::string& value) { seen[key] = value; });
    HT_CHECK(seen == model);
    map[7] = "seven";
}

void bi_map() {
    ht::BiMap<std::string, int> map;
    std::map<std::string, int> model;
    std::mt19937 rng(11);
    for (int i = 0; i < 20000; ++i) {
        const std::string left = "L" + std::to_string(rng() % 300);
        const int right = static_cast<int>(rng() % 300);
        switch (rng() % 4) {
            case 0:
            case 1: {
                const bool taken = model.contains(left) ||
                                   std::any_of(model.begin(), model.end(), [&](auto& e) { return e.second == right; });
                HT_CHECK(map.insert(left, right) == !taken);
                if (!taken) { model[left] = right; }
                break;
            }
            case 2:
                HT_CHECK(map.erase_left(left) == (model.erase(left) == 1));
                break;
            default: {
                const auto it = std::find_if(model.begin(), model.end(), [&](auto& e) { return e.second == right; });
                HT_CHECK(map.erase_right(right) == (it != model.end()));
                if (it != model.end()) { model.erase(it); }
            }
        }
        HT_CHECK(map.size() == model.size());
    }
    for (const auto& [left, right] : model) {
        HT_CHECK(*map.get_right(left) == right && *map.get_left(right) == left);
    }
    HT_CHECK(map.get_right("nope") == nullptr && map.get_left(-1) == nullptr);
    std::map<std::string, int> iterated(map.begin(), map.end());
    HT_CHECK(iterated == model);
}

struct Tracked {
    static inline int alive = 0;
    int value;
    explicit Tracked(int v = 0) : value(v) { ++alive; }
    Tracked(const Tracked& o) : value(o.value) { ++alive; }
    ~Tracked() { --alive; }
};

void node_containers() {
    {
        ht::NodeMap<int, Tracked> map;
        std::vector<std::pair<int, Tracked*>> addresses;
        for (int i = 0; i < 5000; ++i) { addresses.emplace_back(i, map.try_emplace(i, i * 2).first); }
        HT_CHECK(Tracked::alive == 5000);  // many rehashes happened; addresses must still be valid
        for (const auto& [key, address] : addresses) { HT_CHECK(map.get(key) == address && address->value == key * 2); }
        HT_CHECK(!map.try_emplace(10, 0).second && map.at(10).value == 20);
        HT_CHECK(map.erase(10) == 1 && Tracked::alive == 4999 && map.get(10) == nullptr);
        int visited = 0;
        map.for_each([&](int, const Tracked&) { ++visited; });
        HT_CHECK(visited == 4999);
    }
    HT_CHECK(Tracked::alive == 0);

    ht::NodeSet<std::string> set;
    std::vector<const std::string*> addresses;
    for (int i = 0; i < 3000; ++i) { addresses.push_back(set.insert("k" + std::to_string(i)).first); }
    for (int i = 0; i < 3000; ++i) {
        HT_CHECK(set.get("k" + std::to_string(i)) == addresses[static_cast<std::size_t>(i)]);
    }
    HT_CHECK(!set.insert("k5").second && set.erase("k5") == 1 && !set.contains("k5") && set.size() == 2999);
    std::size_t visited = 0;
    set.for_each([&](const std::string&) { ++visited; });
    HT_CHECK(visited == 2999);
}

void body() {
    strings();
    counter();
    multi_map();
    dense_map();
    bi_map();
    node_containers();
}

}  // namespace

HT_TEST_MAIN(body)

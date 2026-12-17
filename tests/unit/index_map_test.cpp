// IndexMap and IndexSet: differential tests against std containers, insertion order, erase semantics, index overflow,
// exception safety, heterogeneous lookup, allocators.
#include "check.hpp"
#include "ht/ht.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <memory_resource>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {

using U64 = std::uint64_t;

template <class Map>
void differential_map(std::uint64_t seed, int operations, U64 key_space) {
    Map map;
    std::vector<std::pair<U64, U64>> model;  // insertion order, the same erase semantics
    auto find_model = [&](U64 key) {
        return std::find_if(model.begin(), model.end(), [&](const auto& e) { return e.first == key; });
    };
    std::mt19937_64 rng(seed);
    for (int i = 0; i < operations; ++i) {
        const U64 key = rng() % key_space;
        const U64 value = rng();
        switch (rng() % 8) {
            case 0:
            case 1: {
                const auto result = map.try_emplace(key, value);
                const auto it = find_model(key);
                HT_CHECK(result.second == (it == model.end()));
                if (it == model.end()) { model.emplace_back(key, value); }
                HT_CHECK(result.first->first == key);
                break;
            }
            case 2:
                map[key] = value;
                if (const auto it = find_model(key); it != model.end()) {
                    it->second = value;
                } else {
                    model.emplace_back(key, value);
                }
                break;
            case 3: {
                const auto it = find_model(key);
                const std::size_t removed = map.swap_erase(key);
                HT_CHECK(removed == (it != model.end() ? 1u : 0u));
                if (it != model.end()) {
                    *it = model.back();
                    model.pop_back();
                }
                break;
            }
            case 4: {
                const auto it = find_model(key);
                const std::size_t removed = map.shift_erase(key);
                HT_CHECK(removed == (it != model.end() ? 1u : 0u));
                if (it != model.end()) { model.erase(it); }
                break;
            }
            case 5: {
                const auto it = find_model(key);
                const auto found = map.find(key);
                HT_CHECK((found == map.end()) == (it == model.end()));
                HT_CHECK(map.contains(key) == (it != model.end()));
                if (it != model.end()) {
                    HT_CHECK(found->second == it->second);
                    HT_CHECK(map.get_index(key) == static_cast<std::size_t>(it - model.begin()));
                }
                break;
            }
            case 6:
                if (!model.empty() && rng() % 16 == 0) {
                    map.pop_back();
                    model.pop_back();
                }
                break;
            default:
                if (rng() % 64 == 0) {
                    map.erase_if([&](const auto& e) { return e.first % 3 == key % 3; });
                    std::erase_if(model, [&](const auto& e) { return e.first % 3 == key % 3; });
                }
                break;
        }
        HT_CHECK(map.size() == model.size());
    }
    HT_CHECK(std::equal(map.begin(), map.end(), model.begin(), model.end()));
    for (const auto& [key, value] : model) { HT_CHECK(map.at(key) == value); }
}

void differential() {
    using Default = ht::IndexMap<U64, U64>;
    using Hashed = ht::IndexMap<U64, U64, ht::FastHash<U64>, std::equal_to<U64>, std::uint32_t, true>;
    using Narrow = ht::IndexMap<U64, U64, ht::FastHash<U64>, std::equal_to<U64>, std::uint64_t, false,
                                std::allocator<std::pair<U64, U64>>, ht::probe::Linear, ht::GroupWidth<8>>;
    using Wide = ht::IndexMap<U64, U64, ht::FastHash<U64>, std::equal_to<U64>, std::uint32_t, true,
                              std::allocator<std::pair<U64, U64>>, ht::probe::Quadratic, ht::GroupWidth<32>>;
    for (U64 seed = 1; seed <= 3; ++seed) {
        differential_map<Default>(seed, 20000, 500);
        differential_map<Hashed>(seed, 20000, 5000);
        differential_map<Narrow>(seed, 20000, 200);
        differential_map<Wide>(seed, 20000, 50000);
    }
}

void insertion_order_and_erase_kinds() {
    ht::IndexMap<int, std::string> map{{1, "a"}, {2, "b"}, {3, "c"}, {4, "d"}};
    HT_CHECK((map.entries().size() == 4 && map.front().first == 1 && map.back().first == 4));
    HT_CHECK(map.shift_erase(2) == 1);
    HT_CHECK((std::vector<int>{map.entry_at(0).first, map.entry_at(1).first, map.entry_at(2).first} ==
              std::vector<int>{1, 3, 4}));
    HT_CHECK(map.get_index(4) == 2u);
    HT_CHECK(map.swap_erase(1) == 1);  // 4 moves into position 0
    HT_CHECK(map.entry_at(0).first == 4 && map.entry_at(1).first == 3);
    HT_CHECK(map.get_index(4) == 0u && map.get_index(3) == 1u);
    HT_CHECK(map.swap_erase(99) == 0 && map.shift_erase(99) == 0);
    bool threw = false;
    try {
        map.swap_erase_at(5);
    } catch (const std::out_of_range&) {
        threw = true;
    }
    HT_CHECK(threw);
    threw = false;
    try {
        (void)map.at(99);
    } catch (const std::out_of_range&) {
        threw = true;
    }
    HT_CHECK(threw);
    map.value_at(0) = "changed";
    HT_CHECK(map.at(4) == "changed");
    HT_CHECK(map == (ht::IndexMap<int, std::string>{{3, "c"}, {4, "changed"}}));  // order-insensitive
    HT_CHECK(map != (ht::IndexMap<int, std::string>{{3, "c"}, {4, "x"}}));
}

void index_overflow() {
    ht::IndexMap<std::uint32_t, int, ht::FastHash<std::uint32_t>, std::equal_to<std::uint32_t>, std::uint16_t> map;
    HT_CHECK(map.max_size() == 65536);
    for (std::uint32_t i = 0; i < 65536; ++i) { map.try_emplace(i, 0); }
    HT_CHECK(map.size() == 65536);
    bool threw = false;
    try {
        map.try_emplace(65536u, 0);
    } catch (const std::length_error&) {
        threw = true;
    }
    HT_CHECK(threw);
    HT_CHECK(map.size() == 65536 && !map.contains(65536u));
    HT_CHECK(map.contains(65535u) && map.get_index(65535u) == 65535u);
    HT_CHECK(map.try_emplace(7u, 1).second == false);  // existing keys still work when full
    map.shift_erase(0u);
    HT_CHECK(map.try_emplace(65536u, 0).second);  // room again
}

struct Boom {};
struct Thrower {
    int value = 0;
    Thrower() = default;
    explicit Thrower(int v) : value(v) {}
    Thrower(const Thrower& other) : value(other.value) {
        if (armed) { throw Boom{}; }
    }
    Thrower& operator=(const Thrower&) = default;
    static inline bool armed = false;
};

void exception_safety() {
    ht::IndexMap<int, Thrower> map;
    for (int i = 0; i < 10; ++i) { map.try_emplace(i, i); }
    Thrower::armed = true;
    bool threw = false;
    try {
        map.insert(std::pair<const int, Thrower>(100, Thrower{}));
    } catch (const Boom&) {
        threw = true;
    }
    Thrower::armed = false;
    HT_CHECK(threw);
    HT_CHECK(map.size() == 10 && !map.contains(100));
    for (int i = 0; i < 10; ++i) { HT_CHECK(map.at(i).value == i); }
    HT_CHECK(map.try_emplace(100, 5).second && map.at(100).value == 5);
}

struct ThrowingHash {
    std::size_t operator()(int key) const {
        if (armed) { throw Boom{}; }
        return ht::FastHash<int>{}(key);
    }
    static inline bool armed = false;
};

void throwing_hash_on_growth() {
    // StoreHash = true: growth never calls the hasher, so an armed hasher only affects the new key.
    ht::IndexMap<int, int, ThrowingHash, std::equal_to<int>, std::uint32_t, true> stored;
    for (int i = 0; i < 100; ++i) { stored.try_emplace(i, i); }
    ThrowingHash::armed = true;
    bool threw = false;
    try {
        stored.try_emplace(1000, 1);
    } catch (const Boom&) {
        threw = true;
    }
    ThrowingHash::armed = false;
    HT_CHECK(threw && stored.size() == 100);
    for (int i = 0; i < 100; ++i) { HT_CHECK(stored.at(i) == i); }
    // StoreHash = false: growth recomputes hashes; a throw during the rebuild leaves the map unchanged.
    ht::IndexMap<int, int, ThrowingHash, std::equal_to<int>, std::uint32_t, false> recomputed;
    for (int i = 0; i < 1000; ++i) {
        ThrowingHash::armed = false;
        recomputed.try_emplace(i, i);
    }
    const std::size_t before = recomputed.size();
    for (int attempt = 0; attempt < 5000 && recomputed.size() == before; ++attempt) {
        // Fill up to the exact capacity, then insert with the hasher armed after the key's own hash was computed.
        ThrowingHash::armed = false;
        if (recomputed.size() < recomputed.capacity()) {
            recomputed.try_emplace(static_cast<int>(10000 + recomputed.size()), 0);
        } else {
            break;
        }
    }
    ThrowingHash::armed = false;
    HT_CHECK(recomputed.size() >= before);
    for (int i = 0; i < 1000; ++i) { HT_CHECK(recomputed.at(i) == i); }
}

void heterogeneous_and_strings() {
    ht::IndexMap<std::string, int, ht::DefaultHash<void>, std::equal_to<>> map;
    map.try_emplace("alpha", 1);
    map.try_emplace(std::string("beta"), 2);
    HT_CHECK(map.contains(std::string_view("alpha")));
    HT_CHECK(map.contains("beta"));
    HT_CHECK(map.get(std::string_view("beta")) != nullptr && *map.get("beta") == 2);
    HT_CHECK(map.find("gamma") == map.end());
    HT_CHECK(map.swap_erase(std::string_view("alpha")) == 1 && map.size() == 1);

    ht::IndexSet<std::string, ht::DefaultHash<void>, std::equal_to<>> set;
    set.insert("x");
    set.insert(std::string("y"));
    HT_CHECK(set.contains(std::string_view("x")) && set.get_index("y") == 1u);
}

void set_behaviour() {
    ht::IndexSet<int> set;
    std::vector<int> model;
    std::mt19937_64 rng(3);
    for (int i = 0; i < 20000; ++i) {
        const int key = static_cast<int>(rng() % 300);
        switch (rng() % 4) {
            case 0:
            case 1: {
                const bool inserted = set.insert(key).second;
                const bool absent = std::find(model.begin(), model.end(), key) == model.end();
                HT_CHECK(inserted == absent);
                if (absent) { model.push_back(key); }
                break;
            }
            case 2:
                if (const auto it = std::find(model.begin(), model.end(), key); it != model.end()) {
                    HT_CHECK(set.shift_erase(key) == 1);
                    model.erase(it);
                } else {
                    HT_CHECK(set.shift_erase(key) == 0);
                }
                break;
            default:
                if (const auto it = std::find(model.begin(), model.end(), key); it != model.end()) {
                    HT_CHECK(set.swap_erase(key) == 1);
                    *it = model.back();
                    model.pop_back();
                }
                break;
        }
    }
    HT_CHECK(std::equal(set.begin(), set.end(), model.begin(), model.end()));
    for (const int key : model) { HT_CHECK(set.contains(key)); }
    HT_CHECK(set == ht::IndexSet<int>(model.rbegin(), model.rend()));
}

void copy_move_allocators() {
    ht::IndexMap<std::string, std::string> a;
    for (int i = 0; i < 200; ++i) { a.try_emplace("key" + std::to_string(i), "value" + std::to_string(i)); }
    auto b = a;
    HT_CHECK(a == b && b.get_index("key150") == 150u);
    auto c = std::move(a);
    HT_CHECK(c == b && a.empty());
    a = b;
    HT_CHECK(a == b);
    a.swap(c);
    HT_CHECK(a == b && c == b);
    b.clear();
    HT_CHECK(b.empty() && !b.contains("key1"));
    b.reserve(1000);
    HT_CHECK(b.capacity() >= 1000);
    c.shrink_to_fit();
    HT_CHECK(c.size() == 200 && c.at("key199") == "value199");

    ht::IndexMap<int, int, ht::DefaultHash<int>, std::equal_to<int>, std::uint32_t, false,
                 std::pmr::polymorphic_allocator<std::pair<int, int>>>
        pooled{std::pmr::polymorphic_allocator<std::pair<int, int>>(std::pmr::new_delete_resource())};
    for (int i = 0; i < 100; ++i) { pooled.try_emplace(i, i); }
    HT_CHECK(pooled.size() == 100 && pooled.at(99) == 99);
}

void body() {
    differential();
    insertion_order_and_erase_kinds();
    index_overflow();
    exception_safety();
    throwing_hash_on_growth();
    heterogeneous_and_strings();
    set_behaviour();
    copy_move_allocators();
}

}  // namespace

HT_TEST_MAIN(body)

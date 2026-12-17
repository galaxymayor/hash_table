// InsertOnlyMap: the quizerlib2 FlatMap interface (pointer results, no erase) and its behavior under growth.
#include "check.hpp"
#include "ht/insert_only_map.hpp"

#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {

template <class M, class K, class = void>
struct HasErase : std::false_type {};
template <class M, class K>
struct HasErase<M, K, std::void_t<decltype(std::declval<M&>().erase(std::declval<const K&>()))>> : std::true_type {};

void interface_matches_quizerlib2() {
    ht::InsertOnlyMap<std::string, std::vector<int>> map;
    HT_CHECK(map.empty());
    HT_CHECK(map.find("missing") == nullptr);

    auto [first, inserted] = map.try_emplace("a", std::vector<int>{1, 2, 3});
    HT_CHECK(inserted);
    HT_CHECK(first != nullptr && first->size() == 3);
    auto [again, inserted_again] = map.try_emplace("a", std::vector<int>{9});
    HT_CHECK(!inserted_again);
    HT_CHECK(again->size() == 3);  // the existing value is kept

    auto [defaulted, inserted_default] = map.try_emplace("b");  // value defaults to Value{}
    HT_CHECK(inserted_default && defaulted->empty());
    defaulted->push_back(7);
    HT_CHECK(map.find("b")->front() == 7);

    const auto& view = map;
    HT_CHECK(view.find("a") != nullptr && view.find("zzz") == nullptr);
    HT_CHECK(view.contains("a") && !view.contains("zzz"));
    HT_CHECK(map.size() == 2);
    map["c"].push_back(5);
    HT_CHECK(map.size() == 3);

    static_assert(!HasErase<ht::InsertOnlyMap<int, int>, int>::value, "an insert-only map has no erase");
}

// Pointers may move on growth, but the contents never change.
void growth_keeps_every_entry() {
    ht::InsertOnlyMap<std::uint64_t, std::uint64_t> map;
    std::unordered_map<std::uint64_t, std::uint64_t> reference;
    std::mt19937_64 rng(5);
    for (int i = 0; i < 50000; ++i) {
        const std::uint64_t key = rng() % 20000;
        const auto [value, inserted] = map.try_emplace(key, key * 3);
        HT_CHECK(inserted == reference.emplace(key, key * 3).second);
        HT_CHECK(*value == key * 3);
    }
    HT_CHECK(map.size() == reference.size());
    for (const auto& [key, value] : reference) {
        const std::uint64_t* found = map.find(key);
        HT_CHECK(found != nullptr && *found == value);
    }
    std::size_t counted = 0;
    for (const auto& entry : map) {
        HT_CHECK(reference.at(entry.first) == entry.second);
        ++counted;
    }
    HT_CHECK(counted == reference.size());
    HT_CHECK(map.load_factor() <= 0.875);
}

void tables_never_hold_tombstones() {
    // With no erase, the number of insertions that fit equals capacity() exactly: nothing is lost to tombstones.
    ht::InsertOnlyMap<int, int> map;
    map.reserve(100);
    const std::size_t room = map.capacity();
    HT_CHECK(room >= 100);
    for (int i = 0; i < static_cast<int>(room); ++i) { map.try_emplace(i, i); }
    HT_CHECK(map.capacity() == room);  // filled to the brim without a rehash
    map.try_emplace(-1, 0);
    HT_CHECK(map.capacity() > room);  // one more grows it
    map.clear();
    HT_CHECK(map.empty());
    HT_CHECK(map.find(5) == nullptr);
    map.try_emplace(5, 6);
    HT_CHECK(*map.find(5) == 6);
}

void transparent_lookup_and_probes() {
    ht::InsertOnlyMap<std::string, int, ht::SeededHash<>, std::equal_to<>> map;
    map.try_emplace("alpha", 1);
    HT_CHECK(map.find(std::string_view("alpha")) != nullptr);
    HT_CHECK(map.find("beta") == nullptr);
    HT_CHECK(map.contains(std::string_view("alpha")));

    ht::InsertOnlyMap<int, int, ht::FastHash<int>, std::equal_to<int>, std::allocator<std::pair<const int, int>>,
                      ht::probe::DoubleHash, ht::GroupWidth<8>>
        small;
    for (int i = 0; i < 1000; ++i) { small.try_emplace(i, -i); }
    for (int i = 0; i < 1000; ++i) { HT_CHECK(*small.find(i) == -i); }
}

void swap_maps() {
    ht::InsertOnlyMap<int, int> a, b;
    a.try_emplace(1, 1);
    swap(a, b);
    HT_CHECK(a.empty() && b.size() == 1);
}

void all() {
    interface_matches_quizerlib2();
    growth_keeps_every_entry();
    tables_never_hold_tombstones();
    transparent_lookup_and_probes();
    swap_maps();
}

}  // namespace

HT_TEST_MAIN(all)

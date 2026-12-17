// FlatMap: differential tests against std::unordered_map, value categories, exception safety, allocators.
#include "check.hpp"
#include "ht/flat_map.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <memory_resource>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

template <class Width, class Probe = ht::probe::Triangular>
using Map = ht::FlatMap<std::uint64_t, std::uint64_t, ht::FastHash<std::uint64_t>, std::equal_to<std::uint64_t>,
                        std::allocator<std::pair<const std::uint64_t, std::uint64_t>>, Probe, Width>;

template <class M>
bool same_contents(const M& map, const std::unordered_map<std::uint64_t, std::uint64_t>& reference) {
    if (map.size() != reference.size()) { return false; }
    std::size_t counted = 0;
    for (const auto& [key, value] : map) {
        const auto it = reference.find(key);
        if (it == reference.end() || it->second != value) { return false; }
        ++counted;
    }
    return counted == reference.size();
}

template <class M>
void random_operations(std::uint64_t seed, std::uint64_t key_space, int operations) {
    M map;
    std::unordered_map<std::uint64_t, std::uint64_t> reference;
    std::mt19937_64 rng(seed);
    for (int i = 0; i < operations; ++i) {
        const std::uint64_t key = rng() % key_space;
        const std::uint64_t value = rng();
        switch (rng() % 8) {
            case 0:
            case 1: {
                const auto [it, inserted] = map.insert({key, value});
                HT_CHECK(inserted == reference.insert({key, value}).second);
                HT_CHECK(it->first == key && it->second == reference.at(key));
                break;
            }
            case 2:
                map[key] = value;
                reference[key] = value;
                break;
            case 3: {
                const auto result = map.insert_or_assign(key, value);
                HT_CHECK(result.second == !reference.contains(key));
                reference[key] = value;
                HT_CHECK(result.first->second == value);
                break;
            }
            case 4:
            case 5:
                HT_CHECK(map.erase(key) == reference.erase(key));
                break;
            default: {
                const auto it = reference.find(key);
                const std::uint64_t* got = map.get(key);
                HT_CHECK((got != nullptr) == (it != reference.end()));
                if (got != nullptr) { HT_CHECK(*got == it->second); }
                HT_CHECK(map.contains(key) == (it != reference.end()));
                HT_CHECK((map.find(key) != map.end()) == (it != reference.end()));
            }
        }
        if (i % 1000 == 0) { HT_CHECK(same_contents(map, reference)); }
    }
    HT_CHECK(same_contents(map, reference));
}

template <class Width, class Probe = ht::probe::Triangular>
void behaves_like_unordered_map() {
    random_operations<Map<Width, Probe>>(1, 50, 20000);
    random_operations<Map<Width, Probe>>(2, 5000, 40000);
    random_operations<Map<Width, Probe>>(3, 1000000, 20000);
}

void access_functions() {
    ht::FlatMap<std::string, int> map;
    map["one"] = 1;
    map["two"] = 2;
    HT_CHECK(map.at("one") == 1);
    HT_CHECK(map["three"] == 0);  // inserted default
    HT_CHECK(map.size() == 3);
    bool threw = false;
    try {
        (void)map.at("four");
    } catch (const std::out_of_range&) {
        threw = true;
    }
    HT_CHECK(threw);
    HT_CHECK(map.size() == 3);
    const auto& cmap = map;
    HT_CHECK(cmap.at("two") == 2);
    HT_CHECK(cmap.get("two") != nullptr && *cmap.get("two") == 2);
    HT_CHECK(cmap.get("nope") == nullptr);
    map.at("two") = 22;
    HT_CHECK(map.find("two")->second == 22);

    // try_emplace does not touch its arguments when the key exists.
    std::string payload = "payload";
    HT_CHECK(!map.try_emplace("one", 5).second);
    HT_CHECK(map.at("one") == 1);
    ht::FlatMap<int, std::string> strings;
    HT_CHECK(strings.try_emplace(1, std::move(payload)).second);
    HT_CHECK(payload.empty());  // NOLINT: moved from, by contract of try_emplace on insertion
    std::string kept = "kept";
    HT_CHECK(!strings.try_emplace(1, std::move(kept)).second);
    HT_CHECK(kept == "kept");  // unchanged: the key was present

    // emplace and insert variants.
    HT_CHECK(strings.emplace(2, "two").second);
    HT_CHECK(strings.emplace(std::pair<int, std::string>(3, "three")).second);
    HT_CHECK(strings.insert(std::pair<int, std::string>(4, "four")).second);
    HT_CHECK(strings.emplace(std::piecewise_construct, std::forward_as_tuple(5), std::forward_as_tuple(3, 'x')).second);
    HT_CHECK(strings.at(5) == "xxx");
    HT_CHECK(!strings.emplace(5, "again").second);
    HT_CHECK(strings.size() == 5);
}

void move_only_values() {
    ht::FlatMap<int, std::unique_ptr<int>> map;
    for (int i = 0; i < 2000; ++i) { map.try_emplace(i, std::make_unique<int>(i * 2)); }  // forces many rehashes
    HT_CHECK(map.size() == 2000);
    for (int i = 0; i < 2000; ++i) { HT_CHECK(*map.at(i) == i * 2); }
    for (int i = 0; i < 2000; i += 2) { HT_CHECK(map.erase(i) == 1); }
    for (int i = 2000; i < 3000; ++i) { map.try_emplace(i, std::make_unique<int>(i)); }
    HT_CHECK(map.size() == 2000);
    auto moved = std::move(map);
    HT_CHECK(map.empty());  // NOLINT
    HT_CHECK(*moved.at(1) == 2);
}

void string_keys_and_values() {
    ht::FlatMap<std::string, std::string, ht::SeededHash<>, std::equal_to<>> map;
    for (int i = 0; i < 3000; ++i) { map.emplace("key" + std::to_string(i), "value" + std::to_string(i)); }
    for (int i = 0; i < 3000; i += 3) { HT_CHECK(map.erase("key" + std::to_string(i)) == 1); }
    HT_CHECK(map.size() == 2000);
    for (int i = 0; i < 3000; ++i) {
        const std::string* v = map.get(std::string_view("key" + std::to_string(i)));
        HT_CHECK((v != nullptr) == (i % 3 != 0));
        if (v != nullptr) { HT_CHECK(*v == "value" + std::to_string(i)); }
    }
    HT_CHECK(map.contains("key1"));
    HT_CHECK(map.find("key2") != map.end());
    HT_CHECK(map.erase("key1") == 1);
    HT_CHECK(!map.contains("key1"));
}

void iteration_and_erase() {
    ht::FlatMap<int, int> map;
    for (int i = 0; i < 1000; ++i) { map[i] = i * i; }
    long long sum = 0;
    for (auto& [key, value] : map) {
        value += 1;  // mapped values are mutable
        sum += key;
    }
    HT_CHECK(sum == 999 * 1000 / 2);
    HT_CHECK(map.at(7) == 50);
    HT_CHECK(ht::erase_if(map, [](const auto& entry) { return entry.first % 2 == 0; }) == 500);
    HT_CHECK(map.size() == 500);
    const ht::FlatMap<int, int>& view = map;
    std::size_t n = 0;
    for (const auto& entry : view) {
        HT_CHECK(entry.first % 2 == 1);
        ++n;
    }
    HT_CHECK(n == 500);
    auto [first, last] = map.equal_range(3);
    HT_CHECK(first != last && std::next(first) == last);
    auto none = map.equal_range(4);
    HT_CHECK(none.first == none.second && none.first == map.end());
    map.erase(map.begin(), map.end());
    HT_CHECK(map.empty());
}

void copy_move_compare() {
    ht::FlatMap<int, std::string> a;
    for (int i = 0; i < 300; ++i) { a[i] = std::to_string(i); }
    for (int i = 0; i < 300; i += 2) { a.erase(i); }
    auto b = a;
    HT_CHECK(a == b);
    b[1] = "changed";
    HT_CHECK(!(a == b));
    b = a;
    HT_CHECK(a == b);
    ht::FlatMap<int, std::string> c = {{1, "x"}, {2, "y"}, {1, "dup"}};
    HT_CHECK(c.size() == 2 && c.at(1) == "x");
    c = {{9, "z"}};
    HT_CHECK(c.size() == 1);
    std::vector<std::pair<int, std::string>> source = {{1, "a"}, {2, "b"}};
    ht::FlatMap<int, std::string> d(source.begin(), source.end());
    HT_CHECK(d.size() == 2);
    d.insert_range(source);
    HT_CHECK(d.size() == 2);
    swap(c, d);
    HT_CHECK(c.size() == 2 && d.size() == 1);
}

// --- exception safety -------------------------------------------------------------------------------------------

struct Fragile {
    static inline int live = 0;
    static inline int copy_budget = 1 << 30;  // copies allowed before one throws
    int v = 0;
    Fragile() { ++live; }
    explicit Fragile(int value) : v(value) { ++live; }
    Fragile(const Fragile& other) : v(other.v) {
        if (--copy_budget < 0) { throw std::runtime_error("copy"); }
        ++live;
    }
    Fragile(Fragile&& other) noexcept(false) : v(other.v) { ++live; }  // not noexcept: rehash must copy
    Fragile& operator=(const Fragile&) = default;
    Fragile& operator=(Fragile&&) = default;
    ~Fragile() { --live; }
};

void rehash_is_strongly_exception_safe() {
    {
        ht::FlatMap<int, Fragile> map;
        for (int i = 0; i < 13; ++i) { map.try_emplace(i, i * 10); }  // the 14th insert will rehash (15 slots, 7/8 load)
        const std::size_t slots = map.slot_count();
        Fragile::copy_budget = 5;
        bool threw = false;
        try {
            map.try_emplace(13, 130);
            map.try_emplace(14, 140);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        Fragile::copy_budget = 1 << 30;
        HT_CHECK(threw);
        HT_CHECK(map.slot_count() == slots);  // the failed rehash left the old table in place
        HT_CHECK(map.size() == 13 || map.size() == 14);
        for (int i = 0; i < 13; ++i) { HT_CHECK(map.at(i).v == i * 10); }
        // And the map still works afterwards.
        for (int i = 20; i < 200; ++i) { map.try_emplace(i, i); }
        for (int i = 0; i < 13; ++i) { HT_CHECK(map.at(i).v == i * 10); }
    }
    HT_CHECK(Fragile::live == 0);  // nothing leaked or double-destroyed
}

struct ThrowOnConstruct {
    explicit ThrowOnConstruct(bool fail) {
        if (fail) { throw std::runtime_error("construct"); }
    }
};

void failed_construction_leaves_map_unchanged() {
    ht::FlatMap<int, ThrowOnConstruct> map;
    map.try_emplace(1, false);
    for (int i = 0; i < 100; ++i) {
        bool threw = false;
        try {
            map.try_emplace(1000 + i, true);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        HT_CHECK(threw);
        HT_CHECK(!map.contains(1000 + i));
        HT_CHECK(map.size() == 1);
    }
    map.try_emplace(2, false);
    HT_CHECK(map.size() == 2);
}

struct ThrowingHash {
    std::size_t operator()(int key) const {
        if (key == 13) { throw std::runtime_error("hash"); }
        return ht::FastHash<int>{}(key);
    }
};

void throwing_hash_leaves_map_unchanged() {
    ht::FlatMap<int, int, ThrowingHash> map;
    for (int i = 0; i < 12; ++i) { map[i] = i; }
    bool threw = false;
    try {
        map[13] = 1;
    } catch (const std::runtime_error&) {
        threw = true;
    }
    HT_CHECK(threw);
    HT_CHECK(map.size() == 12);
    HT_CHECK(!map.contains(14));
    for (int i = 0; i < 12; ++i) { HT_CHECK(map.at(i) == i); }
}

// --- allocators -------------------------------------------------------------------------------------------------

struct Counters {
    long long allocations = 0;
    long long deallocations = 0;
    long long bytes_live = 0;
};

template <class T>
struct CountingAllocator {
    using value_type = T;
    Counters* counters;
    explicit CountingAllocator(Counters* c) : counters(c) {}
    template <class U>
    CountingAllocator(const CountingAllocator<U>& other) noexcept : counters(other.counters) {}
    T* allocate(std::size_t n) {
        ++counters->allocations;
        counters->bytes_live += static_cast<long long>(n * sizeof(T));
        return std::allocator<T>{}.allocate(n);
    }
    void deallocate(T* p, std::size_t n) noexcept {
        ++counters->deallocations;
        counters->bytes_live -= static_cast<long long>(n * sizeof(T));
        std::allocator<T>{}.deallocate(p, n);
    }
    template <class U>
    friend bool operator==(const CountingAllocator& a, const CountingAllocator<U>& b) noexcept {
        return a.counters == b.counters;
    }
};

using CountedMap = ht::FlatMap<int, std::string, ht::FastHash<int>, std::equal_to<int>,
                               CountingAllocator<std::pair<const int, std::string>>>;

void allocator_use_is_balanced() {
    Counters counters;
    {
        CountedMap map{CountingAllocator<std::pair<const int, std::string>>(&counters)};
        HT_CHECK(counters.allocations == 0);  // an empty map owns nothing
        for (int i = 0; i < 2000; ++i) { map[i] = "a somewhat long string value that is not in the small buffer"; }
        HT_CHECK(counters.allocations > 3);
        auto copy = map;  // select_on_container_copy_construction returns the same allocator
        HT_CHECK(copy == map);
        map.clear();
        map.shrink_to_fit();
        HT_CHECK(counters.bytes_live > 0);  // the copy is alive
    }
    HT_CHECK(counters.allocations == counters.deallocations);
    HT_CHECK(counters.bytes_live == 0);
}

void unequal_allocators_move_element_wise() {
    Counters one, two;
    using A = CountingAllocator<std::pair<const int, std::string>>;
    CountedMap a{A(&one)};
    CountedMap b{A(&two)};
    for (int i = 0; i < 500; ++i) { a[i] = std::to_string(i) + std::string(40, 'x'); }
    b[-1] = "gone";
    b = std::move(a);  // allocators differ and do not propagate: elements are moved one by one into b's allocator
    HT_CHECK(b.size() == 500);
    HT_CHECK(b.at(499).substr(0, 3) == "499");
    HT_CHECK(b.get_allocator().counters == &two);
    HT_CHECK(a.empty());  // NOLINT
    CountedMap c(std::move(b), A(&one));  // allocator-extended move with an unequal allocator
    HT_CHECK(c.size() == 500 && c.get_allocator().counters == &one);
    CountedMap d(c, A(&two));  // allocator-extended copy
    HT_CHECK(d == c);
    c = {};
    d = {};
    HT_CHECK(one.bytes_live >= 0 && two.bytes_live >= 0);
}

// An allocator that propagates on copy assignment, move assignment and swap, and records which allocator id owns every
// block, so freeing a block with the wrong allocator is detected.
struct OwnerRegistry {
    std::map<void*, int> owner;
    long long wrong_frees = 0;
    static OwnerRegistry& get() {
        static OwnerRegistry registry;
        return registry;
    }
};

template <class T>
struct PropagatingAllocator {
    using value_type = T;
    using propagate_on_container_copy_assignment = std::true_type;
    using propagate_on_container_move_assignment = std::true_type;
    using propagate_on_container_swap = std::true_type;
    int id;
    explicit PropagatingAllocator(int i) : id(i) {}
    template <class U>
    PropagatingAllocator(const PropagatingAllocator<U>& other) noexcept : id(other.id) {}
    T* allocate(std::size_t n) {
        T* p = std::allocator<T>{}.allocate(n);
        OwnerRegistry::get().owner[p] = id;
        return p;
    }
    void deallocate(T* p, std::size_t n) noexcept {
        auto& registry = OwnerRegistry::get();
        const auto it = registry.owner.find(p);
        if (it == registry.owner.end() || it->second != id) { ++registry.wrong_frees; }
        if (it != registry.owner.end()) { registry.owner.erase(it); }
        std::allocator<T>{}.deallocate(p, n);
    }
    template <class U>
    friend bool operator==(const PropagatingAllocator& a, const PropagatingAllocator<U>& b) noexcept {
        return a.id == b.id;
    }
};

void propagating_allocators() {
    using A = PropagatingAllocator<std::pair<const int, std::string>>;
    using M = ht::FlatMap<int, std::string, ht::FastHash<int>, std::equal_to<int>, A>;
    {
        M a{A(1)}, b{A(2)}, c{A(3)}, d{A(4)};
        for (int i = 0; i < 300; ++i) { a[i] = std::string(30, 'a') + std::to_string(i); }
        for (int i = 0; i < 50; ++i) { b[1000 + i] = std::string(30, 'b'); }
        for (int i = 0; i < 20; ++i) { c[2000 + i] = std::string(30, 'c'); }
        d[1] = std::string(30, 'd');

        b = a;  // copy assignment propagates the allocator: b now allocates with id 1, and frees its old memory with id 2
        HT_CHECK(b.get_allocator().id == 1);
        HT_CHECK(b == a);
        c = std::move(a);  // move assignment propagates and steals
        HT_CHECK(c.get_allocator().id == 1 && c.size() == 300);
        HT_CHECK(a.empty());  // NOLINT
        swap(b, d);  // swap exchanges the allocators together with the storage
        HT_CHECK(b.get_allocator().id == 4 && b.size() == 1);
        HT_CHECK(d.get_allocator().id == 1 && d.size() == 300);
        M copy(c);  // copy construction: select_on_container_copy_construction returns the same allocator (id 1)
        HT_CHECK(copy.get_allocator().id == 1 && copy == c);
        M moved_alloc(std::move(copy), A(1));  // equal allocators: steals
        HT_CHECK(moved_alloc == c && copy.empty());  // NOLINT
    }
    HT_CHECK(OwnerRegistry::get().wrong_frees == 0);  // every block was freed by the allocator that made it
    HT_CHECK(OwnerRegistry::get().owner.empty());      // and nothing leaked
}

void class_is_compact_and_nothrow_movable() {
    using M = ht::FlatMap<int, int>;
    static_assert(sizeof(M) == 5 * sizeof(void*));
    static_assert(std::is_nothrow_move_constructible_v<M>);
    static_assert(std::is_nothrow_move_assignable_v<M>);
    static_assert(std::is_nothrow_swappable_v<M>);
    HT_CHECK(true);
}

struct CountingResource : std::pmr::memory_resource {
    long long allocations = 0, deallocations = 0;
    void* do_allocate(std::size_t bytes, std::size_t align) override {
        ++allocations;
        return std::pmr::new_delete_resource()->allocate(bytes, align);
    }
    void do_deallocate(void* p, std::size_t bytes, std::size_t align) override {
        ++deallocations;
        std::pmr::new_delete_resource()->deallocate(p, bytes, align);
    }
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override { return this == &other; }
};

void polymorphic_allocator() {
    CountingResource resource;
    {
        using M = ht::FlatMap<int, std::pmr::string, ht::FastHash<int>, std::equal_to<int>,
                              std::pmr::polymorphic_allocator<std::pair<const int, std::pmr::string>>>;
        M map{std::pmr::polymorphic_allocator<std::pair<const int, std::pmr::string>>(&resource)};
        for (int i = 0; i < 1000; ++i) { map.try_emplace(i, "pmr string long enough to allocate from the resource"); }
        HT_CHECK(resource.allocations > 0);
        HT_CHECK(map.at(999) == "pmr string long enough to allocate from the resource");
    }
    HT_CHECK(resource.allocations == resource.deallocations);
}

template <class Width>
void run_width() {
    behaves_like_unordered_map<Width>();
    behaves_like_unordered_map<Width, ht::probe::Linear>();
    behaves_like_unordered_map<Width, ht::probe::Quadratic>();
    behaves_like_unordered_map<Width, ht::probe::DoubleHash>();
}

void all() {
    run_width<ht::GroupWidth<16>>();
    run_width<ht::GroupWidth<16, ht::backend::Swar>>();
    run_width<ht::GroupWidth<8>>();
    run_width<ht::GroupWidth<32, ht::backend::Swar>>();
    access_functions();
    move_only_values();
    string_keys_and_values();
    iteration_and_erase();
    copy_move_compare();
    rehash_is_strongly_exception_safe();
    failed_construction_leaves_map_unchanged();
    throwing_hash_leaves_map_unchanged();
    allocator_use_is_balanced();
    unequal_allocators_move_element_wise();
    polymorphic_allocator();
    propagating_allocators();
    class_is_compact_and_nothrow_movable();
}

}  // namespace

HT_TEST_MAIN(all)

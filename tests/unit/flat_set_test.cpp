// FlatSet: differential tests against std::unordered_set across widths and backends, tombstones, adversarial hashers.
#include "check.hpp"
#include "ht/flat_set.hpp"

#include <cstdint>
#include <random>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

// One test configuration: a group width (with backend) and a probing strategy.
template <class W, class P>
struct Cfg {
    using Width = W;
    using Probe = P;
};

template <class C, class Hash = ht::FastHash<std::uint64_t>>
using Set = ht::FlatSet<std::uint64_t, Hash, std::equal_to<std::uint64_t>, std::allocator<std::uint64_t>,
                        typename C::Probe, typename C::Width>;

template <class S>
bool same_contents(const S& set, const std::unordered_set<std::uint64_t>& reference) {
    if (set.size() != reference.size()) { return false; }
    std::size_t counted = 0;
    for (std::uint64_t v : set) {
        if (!reference.contains(v)) { return false; }
        ++counted;
    }
    return counted == reference.size();
}

// Random inserts and erases from a small key space (lots of collisions, erases and reinserts).
template <class S>
void random_operations(std::uint64_t seed, std::uint64_t key_space, int operations) {
    S set;
    std::unordered_set<std::uint64_t> reference;
    std::mt19937_64 rng(seed);
    for (int i = 0; i < operations; ++i) {
        const std::uint64_t key = rng() % key_space;
        switch (rng() % 6) {
            case 0:
            case 1:
            case 2: {
                const auto [it, inserted] = set.insert(key);
                HT_CHECK(*it == key);
                HT_CHECK(inserted == reference.insert(key).second);
                break;
            }
            case 3:
            case 4:
                HT_CHECK(set.erase(key) == reference.erase(key));
                break;
            default:
                HT_CHECK(set.contains(key) == reference.contains(key));
                HT_CHECK((set.find(key) != set.end()) == reference.contains(key));
                HT_CHECK(set.count(key) == reference.count(key));
        }
        if (i % 1000 == 0) { HT_CHECK(same_contents(set, reference)); }
    }
    HT_CHECK(same_contents(set, reference));
}

template <class C>
void behaves_like_unordered_set() {
    random_operations<Set<C>>(1, 50, 20000);       // dense: lots of reuse of tombstones
    random_operations<Set<C>>(2, 5000, 40000);     // grows through many sizes
    random_operations<Set<C>>(3, 1000000, 20000);  // mostly new keys
}

template <class C>
void sizes_are_exact_through_growth() {
    Set<C> set;
    for (std::uint64_t i = 0; i < 5000; ++i) {
        HT_CHECK(set.insert(i).second);
        HT_CHECK(set.size() == i + 1);
        HT_CHECK(set.slot_count() >= set.size());
    }
    for (std::uint64_t i = 0; i < 5000; ++i) { HT_CHECK(set.contains(i)); }
    for (std::uint64_t i = 5000; i < 6000; ++i) { HT_CHECK(!set.contains(i)); }
    HT_CHECK(set.load_factor() <= Set<C>::max_load_factor());
    // slot count is 2^k - 1
    HT_CHECK(((set.slot_count() + 1) & set.slot_count()) == 0);
}

// A table with a bounded number of live elements must not grow without bound however many insert/erase cycles run:
// tombstones are purged in place.
template <class C>
void tombstones_do_not_cause_growth() {
    Set<C> set;
    for (std::uint64_t i = 0; i < 100; ++i) { set.insert(i); }
    const std::size_t baseline = set.slot_count();
    for (std::uint64_t i = 100; i < 200000; ++i) {
        set.insert(i);
        HT_CHECK(set.erase(i - 100) == 1);
    }
    HT_CHECK(set.size() == 100);
    HT_CHECK(set.slot_count() <= baseline * 2 + 1);
    for (std::uint64_t i = 199900; i < 200000; ++i) { HT_CHECK(set.contains(i)); }
    HT_CHECK(!set.contains(0));
}

template <class C>
void erase_through_iterators() {
    Set<C> set;
    for (std::uint64_t i = 0; i < 1000; ++i) { set.insert(i); }
    for (auto it = set.begin(); it != set.end();) {
        if (*it % 3 == 0) {
            it = set.erase(it);
        } else {
            ++it;
        }
    }
    HT_CHECK(set.size() == 666);
    for (std::uint64_t i = 0; i < 1000; ++i) { HT_CHECK(set.contains(i) == (i % 3 != 0)); }
    HT_CHECK(ht::erase_if(set, [](std::uint64_t v) { return v % 2 == 0; }) == 333);
    HT_CHECK(set.size() == 333);
    set.erase(set.begin(), set.end());
    HT_CHECK(set.empty());
    HT_CHECK(set.begin() == set.end());
}

// Hashers that make every probe sequence collide, or use only some of the bits.
struct ConstantHash {
    std::size_t operator()(std::uint64_t) const noexcept { return 42; }
};
struct LowBitsHash {
    std::size_t operator()(std::uint64_t x) const noexcept { return x & 0xff; }
};
struct HighBitsHash {
    std::size_t operator()(std::uint64_t x) const noexcept { return x << 56; }
};
struct IdentityHash {
    std::size_t operator()(std::uint64_t x) const noexcept { return x; }
};

template <class C, class Hash>
void survives_bad_hasher(std::uint64_t key_space, int operations) {
    random_operations<Set<C, Hash>>(7, key_space, operations);
}

template <class C>
void adversarial_hashers() {
    survives_bad_hasher<C, ConstantHash>(300, 6000);
    survives_bad_hasher<C, LowBitsHash>(2000, 12000);
    survives_bad_hasher<C, HighBitsHash>(2000, 12000);
    survives_bad_hasher<C, IdentityHash>(5000, 20000);
}

template <class C>
void copy_move_swap() {
    Set<C> a;
    for (std::uint64_t i = 0; i < 500; ++i) { a.insert(i * 7); }
    for (std::uint64_t i = 0; i < 500; i += 2) { a.erase(i * 7); }  // leave tombstones in the copy source
    Set<C> copy = a;
    HT_CHECK(copy == a);
    HT_CHECK(copy.size() == 250);
    copy.insert(1);
    HT_CHECK(!(copy == a));
    HT_CHECK(!a.contains(1));
    Set<C> moved = std::move(copy);
    HT_CHECK(copy.empty());  // NOLINT: moved-from sets are empty by contract
    HT_CHECK(moved.size() == 251);
    Set<C> assigned;
    assigned = a;
    HT_CHECK(assigned == a);
    assigned = std::move(moved);
    HT_CHECK(assigned.size() == 251);
    a.swap(assigned);
    HT_CHECK(a.size() == 251 && assigned.size() == 250);
    const auto& same = a;
    a = same;  // self copy-assign is a no-op
    HT_CHECK(a.size() == 251);
    Set<C> from_list = {1, 2, 3, 2, 1};
    HT_CHECK(from_list.size() == 3);
}

template <class C>
void reserve_and_clear() {
    Set<C> set;
    set.reserve(1000);
    const std::size_t slots = set.slot_count();
    HT_CHECK(set.capacity() >= 1000);
    for (std::uint64_t i = 0; i < 1000; ++i) { set.insert(i); }
    HT_CHECK(set.slot_count() == slots);  // no rehash after reserve
    set.clear();
    HT_CHECK(set.empty());
    HT_CHECK(set.slot_count() == slots);
    HT_CHECK(set.begin() == set.end());
    for (std::uint64_t i = 0; i < 1000; ++i) { HT_CHECK(!set.contains(i)); }
    for (std::uint64_t i = 0; i < 1000; ++i) { set.insert(i); }
    HT_CHECK(set.size() == 1000);
    for (std::uint64_t i = 10; i < 1000; ++i) { set.erase(i); }
    set.shrink_to_fit();
    HT_CHECK(set.slot_count() < slots);
    for (std::uint64_t i = 0; i < 10; ++i) { HT_CHECK(set.contains(i)); }
}

void empty_set_is_safe() {
    ht::FlatSet<int> set;
    HT_CHECK(set.empty() && set.size() == 0 && set.slot_count() == 0);
    HT_CHECK(!set.contains(1));
    HT_CHECK(set.find(1) == set.end());
    HT_CHECK(set.erase(1) == 0);
    HT_CHECK(set.begin() == set.end());
    set.clear();
    set.shrink_to_fit();
    ht::FlatSet<int> other;
    set.swap(other);
    HT_CHECK(set == other);
}

void string_keys_and_heterogeneous_lookup() {
    ht::FlatSet<std::string, ht::SeededHash<>, std::equal_to<>> set;
    for (int i = 0; i < 1000; ++i) { set.insert("key" + std::to_string(i)); }
    HT_CHECK(set.size() == 1000);
    HT_CHECK(set.contains(std::string_view("key500")));
    HT_CHECK(set.contains("key999"));
    HT_CHECK(!set.contains("key1000"));
    HT_CHECK(*set.find(std::string_view("key7")) == "key7");
    HT_CHECK(set.erase(std::string_view("key7")) == 1);
    HT_CHECK(set.erase("key7") == 0);
    HT_CHECK(!set.emplace("key8").second);
    HT_CHECK(set.emplace("fresh").second);
    HT_CHECK(set.emplace(std::size_t{5}, 'x').first->size() == 5);  // std::string(5, 'x')

    ht::FlatSet<std::string> plain;  // default: DefaultHash<std::string>, equal_to<std::string>
    plain.insert("a");
    HT_CHECK(plain.contains("a"));
}

void custom_probe_and_load() {
    // A lower maximum load and a wide group on the portable backend.
    using Wide = ht::GroupWidth<32, ht::backend::Swar>;
    ht::FlatSet<std::uint64_t, ht::FastHash<std::uint64_t>, std::equal_to<std::uint64_t>, std::allocator<std::uint64_t>,
                ht::probe::Triangular, Wide, ht::LoadPolicy<1, 2>>
        set;
    for (std::uint64_t i = 0; i < 3000; ++i) { set.insert(i); }
    HT_CHECK(set.size() == 3000);
    HT_CHECK(set.load_factor() <= 0.5);
}

template <class S, class K>
concept CanContain = requires(const S& set, const K& key) { set.contains(key); };

void heterogeneous_lookup_rules() {
    // Transparent hasher and equality: lookups by other string types, with no key construction.
    ht::FlatSet<std::u32string, ht::SeededHash<>, std::equal_to<>> wide;
    wide.insert(U"alpha");
    wide.insert(U"beta");
    HT_CHECK(wide.contains(std::u32string_view(U"alpha")));
    HT_CHECK(wide.contains(U"beta"));
    HT_CHECK(!wide.contains(U"gamma"));
    HT_CHECK(wide.count(U"beta") == 1);
    HT_CHECK(wide.find(std::u32string_view(U"alpha")) != wide.end());
    HT_CHECK(wide.erase(std::u32string_view(U"alpha")) == 1);
    HT_CHECK(wide.size() == 1);

    // Composite keys through the transparent hasher.
    ht::FlatSet<std::pair<int, std::string>, ht::SeededHash<>, std::equal_to<>> pairs;
    pairs.emplace(1, "a");
    HT_CHECK(pairs.contains(std::pair<int, std::string>(1, "a")));
    HT_CHECK(!pairs.contains(std::pair<int, std::string>(2, "a")));

    // Without a transparent hasher the heterogeneous overloads are not available (they would hash differently).
    static_assert(!CanContain<ht::FlatSet<std::string>, std::string_view>);
    static_assert(CanContain<ht::FlatSet<std::string, ht::SeededHash<>, std::equal_to<>>, std::string_view>);
    // A transparent hasher with a non-transparent equality is not enough either.
    static_assert(!CanContain<ht::FlatSet<std::string, ht::SeededHash<>, std::equal_to<std::string>>, std::string_view>);
    HT_CHECK(true);
}

struct alignas(64) Aligned {
    std::uint64_t value;
    friend bool operator==(const Aligned& a, const Aligned& b) { return a.value == b.value; }
};
struct AlignedHash {
    std::size_t operator()(const Aligned& a) const { return ht::FastHash<std::uint64_t>{}(a.value); }
};

void over_aligned_elements() {
    ht::FlatSet<Aligned, AlignedHash> set;
    for (std::uint64_t i = 0; i < 1000; ++i) { set.insert(Aligned{i}); }
    for (const Aligned& element : set) { HT_CHECK(reinterpret_cast<std::uintptr_t>(&element) % 64 == 0); }
    HT_CHECK(set.size() == 1000);
    set.reserve(5000);
    for (const Aligned& element : set) { HT_CHECK(reinterpret_cast<std::uintptr_t>(&element) % 64 == 0); }
    HT_CHECK(set.contains(Aligned{999}));
}

void class_is_compact_and_nothrow_movable() {
    using S = ht::FlatSet<int>;
    // control pointer, slot pointer, size, slot count, growth left: stateless hasher, equality and allocator add nothing
    static_assert(sizeof(S) == 5 * sizeof(void*));
    static_assert(std::is_nothrow_move_constructible_v<S>);
    static_assert(std::is_nothrow_move_assignable_v<S>);
    static_assert(std::is_nothrow_swappable_v<S>);
    static_assert(std::is_nothrow_default_constructible_v<S>);
    HT_CHECK(true);
}

template <class C>
void run_config() {
    behaves_like_unordered_set<C>();
    sizes_are_exact_through_growth<C>();
    tombstones_do_not_cause_growth<C>();
    erase_through_iterators<C>();
    adversarial_hashers<C>();
    copy_move_swap<C>();
    reserve_and_clear<C>();
}

template <class P>
void run_probe() {
    run_config<Cfg<ht::GroupWidth<16>, P>>();
    run_config<Cfg<ht::GroupWidth<16, ht::backend::Swar>, P>>();
    run_config<Cfg<ht::GroupWidth<8>, P>>();
    run_config<Cfg<ht::GroupWidth<32, ht::backend::Swar>, P>>();
    run_config<Cfg<ht::GroupWidth<32>, P>>();  // two SSE2 halves
#if defined(__AVX2__)
    run_config<Cfg<ht::GroupWidth<32, ht::backend::Avx2>, P>>();
#endif
}

void all() {
    run_probe<ht::probe::Triangular>();
    run_probe<ht::probe::Linear>();
    run_probe<ht::probe::Quadratic>();
    run_probe<ht::probe::DoubleHash>();
    empty_set_is_safe();
    string_keys_and_heterogeneous_lookup();
    custom_probe_and_load();
    heterogeneous_lookup_rules();
    over_aligned_elements();
    class_is_compact_and_nothrow_movable();
}

}  // namespace

HT_TEST_MAIN(all)

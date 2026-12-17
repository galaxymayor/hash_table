// Micro-benchmarks: ht containers against std::unordered_map and quizerlib2's FlatMap (bench/baseline).
// Usage: ht_bench [filter-substring-of-container-name]. Prints median ns per operation.
#include "ht/ht.hpp"
#include "util/flat_map.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
volatile std::uint64_t g_sink;

template <std::size_t Bytes>
struct Payload {
    std::uint64_t head = 0;
    unsigned char rest[Bytes - 8] = {};
    std::uint64_t sum() const { return head; }
};
template <>
struct Payload<8> {
    std::uint64_t head = 0;
    std::uint64_t sum() const { return head; }
};

template <class K>
K make_key(std::uint64_t i);
template <>
std::uint64_t make_key<std::uint64_t>(std::uint64_t i) {
    return i * 0x9E3779B97F4A7C15ull + 1;
}
template <>
std::string make_key<std::string>(std::uint64_t i) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "key-%012llu", static_cast<unsigned long long>(i));
    return buffer;
}

template <class V>
V make_value(std::uint64_t i) {
    V v;
    v.head = i;
    return v;
}

// ---- adapters: one uniform surface over the different containers --------------------------------------------------
template <class K, class V>
struct Hasher {
    using type = ht::DefaultHash<K>;
};

template <class M>
auto* lookup(M& m, const typename M::key_type& k) {
    if constexpr (requires { m.get(k); }) {
        return m.get(k);
    } else {
        auto it = m.find(k);
        return it == m.end() ? nullptr : &it->second;
    }
}
template <class K, class V, class H>
V* lookup(qz::util::FlatMap<K, V, H>& m, const K& k) {
    return m.find(k);
}
template <class K, class V, class H, class... R>
V* lookup(ht::InsertOnlyMap<K, V, H, R...>& m, const K& k) {
    return m.find(k);
}

struct Result {
    double insert = 0, hit = 0, miss = 0, mixed = 0, erase = 0, iterate = 0, copy = 0;
};
constexpr double kNone = -1;

template <class F>
double median_ns(int runs, std::size_t ops, F&& f) {
    std::vector<double> samples;
    for (int r = 0; r < runs; ++r) {
        const auto start = Clock::now();
        f();
        const auto stop = Clock::now();
        samples.push_back(std::chrono::duration<double, std::nano>(stop - start).count() / static_cast<double>(ops));
    }
    std::sort(samples.begin(), samples.end());
    return samples[samples.size() / 2];
}

enum class Kind { Std, Qz, Flat, InsertOnly, Index };

template <class M, class K, class V>
void erase_key(M& m, const K& k) {
    if constexpr (requires { m.swap_erase(k); }) {
        m.swap_erase(k);
    } else if constexpr (requires { m.erase(k); }) {
        m.erase(k);
    }
}

template <class M, class K, class V>
Result run(Kind kind, std::size_t n, int runs, const std::vector<K>& keys, const std::vector<K>& missing,
           const std::vector<std::size_t>& order) {
    Result r;
    const bool can_erase = kind == Kind::Std || kind == Kind::Flat || kind == Kind::Index;
    r.insert = median_ns(runs, n, [&] {
        M m;
        for (std::size_t i : order) { m.try_emplace(keys[i], make_value<V>(i)); }
        g_sink = m.size();
    });
    M base;
    for (std::size_t i = 0; i < n; ++i) { base.try_emplace(keys[i], make_value<V>(i)); }
    r.hit = median_ns(runs, n, [&] {
        std::uint64_t s = 0;
        for (std::size_t i : order) { s += lookup(base, keys[i])->sum(); }
        g_sink = s;
    });
    r.miss = median_ns(runs, n, [&] {
        std::uint64_t s = 0;
        for (const K& k : missing) { s += lookup(base, k) != nullptr; }
        g_sink = s;
    });
    if (can_erase) {
        r.mixed = median_ns(runs, n, [&] {
            M m = base;
            std::mt19937_64 rng(1);
            std::uint64_t s = 0;
            for (std::size_t i = 0; i < n; ++i) {
                const auto dice = rng() % 10;
                const std::size_t j = rng() % n;
                if (dice < 7) {
                    if (auto* v = lookup(m, keys[j])) { s += v->sum(); }
                } else if (dice < 9) {
                    m.try_emplace(keys[j], make_value<V>(j));
                } else {
                    erase_key<M, K, V>(m, keys[j]);
                }
            }
            g_sink = s + m.size();
        });
        r.erase = median_ns(runs, n, [&] {
            M m = base;
            for (std::size_t i : order) { erase_key<M, K, V>(m, keys[i]); }
            g_sink = m.size();
        });
    } else {
        r.mixed = r.erase = kNone;
    }
    if constexpr (requires { base.begin(); }) {
        r.iterate = median_ns(runs, n, [&] {
            std::uint64_t s = 0;
            for (const auto& e : base) { s += e.second.sum(); }
            g_sink = s;
        });
    } else {
        r.iterate = kNone;
    }
    r.copy = median_ns(runs, n, [&] {
        M m = base;
        g_sink = m.size();
    });
    return r;
}

void print(const char* name, const Result& r) {
    auto cell = [](double v) {
        if (v < 0) { std::printf("%9s", "-"); } else { std::printf("%9.1f", v); }
    };
    std::printf("  %-22s", name);
    for (double v : {r.insert, r.hit, r.miss, r.mixed, r.erase, r.iterate, r.copy}) { cell(v); }
    std::printf("\n");
}

template <class K, class V>
void suite(const char* label, std::size_t n, const char* filter) {
    const int runs = n >= 1000000 ? 5 : n >= 50000 ? 9 : 21;
    std::vector<K> keys, missing;
    for (std::size_t i = 0; i < n; ++i) {
        keys.push_back(make_key<K>(i));
        missing.push_back(make_key<K>(i + n * 7 + 1000003));
    }
    std::vector<std::size_t> order(n);
    for (std::size_t i = 0; i < n; ++i) { order[i] = i; }
    std::shuffle(order.begin(), order.end(), std::mt19937_64(42));
    std::printf("\n%s, %zu entries, ns/op (median of %d)\n  %-22s%9s%9s%9s%9s%9s%9s%9s\n", label, n, runs, "", "insert",
                "hit", "miss", "mixed", "erase", "iterate", "copy");
    using H = ht::DefaultHash<K>;
    auto wanted = [&](const char* name) { return filter == nullptr || std::strstr(name, filter) != nullptr; };
    if (wanted("std")) {
        print("std::unordered_map", run<std::unordered_map<K, V, H>, K, V>(Kind::Std, n, runs, keys, missing, order));
    }
    if (wanted("qz")) {
        print("qz::FlatMap (baseline)",
              run<qz::util::FlatMap<K, V, H>, K, V>(Kind::Qz, n, runs, keys, missing, order));
    }
    if (wanted("flat")) {
        print("ht::FlatMap", run<ht::FlatMap<K, V, H>, K, V>(Kind::Flat, n, runs, keys, missing, order));
    }
    if (wanted("insertonly")) {
        print("ht::InsertOnlyMap", run<ht::InsertOnlyMap<K, V, H>, K, V>(Kind::InsertOnly, n, runs, keys, missing, order));
    }
    if (wanted("index")) {
        print("ht::IndexMap", run<ht::IndexMap<K, V, H>, K, V>(Kind::Index, n, runs, keys, missing, order));
    }
}

// Load-factor tuning: ht::FlatMap<u64, 8 B> at width 16 with different maximum loads.
template <class Load>
void tune_one(const char* name, std::size_t n, const std::vector<std::uint64_t>& keys,
              const std::vector<std::uint64_t>& missing, const std::vector<std::size_t>& order) {
    using M = ht::FlatMap<std::uint64_t, Payload<8>, ht::FastHash<std::uint64_t>, std::equal_to<std::uint64_t>,
                          std::allocator<std::pair<const std::uint64_t, Payload<8>>>, ht::probe::Triangular,
                          ht::GroupWidth<16>, Load>;
    print(name, run<M, std::uint64_t, Payload<8>>(Kind::Flat, n, 15, keys, missing, order));
}

void tune() {
    for (const std::size_t n : {std::size_t{1000}, std::size_t{100000}, std::size_t{2000000}}) {
        std::vector<std::uint64_t> keys, missing;
        for (std::size_t i = 0; i < n; ++i) {
            keys.push_back(make_key<std::uint64_t>(i));
            missing.push_back(make_key<std::uint64_t>(i + n * 7 + 1000003));
        }
        std::vector<std::size_t> order(n);
        for (std::size_t i = 0; i < n; ++i) { order[i] = i; }
        std::shuffle(order.begin(), order.end(), std::mt19937_64(42));
        std::printf("\nload tuning, u64 -> 8 B, %zu entries (width 16)\n  %-22s%9s%9s%9s%9s%9s%9s%9s\n", n, "", "insert",
                    "hit", "miss", "mixed", "erase", "iterate", "copy");
        tune_one<ht::LoadPolicy<5, 8>>("max load 5/8", n, keys, missing, order);
        tune_one<ht::LoadPolicy<3, 4>>("max load 3/4", n, keys, missing, order);
        tune_one<ht::LoadPolicy<7, 8>>("max load 7/8 (default)", n, keys, missing, order);
        tune_one<ht::LoadPolicy<15, 16>>("max load 15/16", n, keys, missing, order);
    }
}

}  // namespace

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;
    if (filter != nullptr && std::strcmp(filter, "tune") == 0) {
        tune();
        return 0;
    }
    for (const std::size_t n : {std::size_t{1000}, std::size_t{100000}, std::size_t{2000000}}) {
        suite<std::uint64_t, Payload<8>>("u64 -> 8 B", n, filter);
    }
    for (const std::size_t n : {std::size_t{1000}, std::size_t{100000}}) {
        suite<std::string, Payload<8>>("string(16) -> 8 B", n, filter);
        suite<std::uint64_t, Payload<64>>("u64 -> 64 B", n, filter);
    }
    return 0;
}

// Micro-benchmarks: ht containers against std::unordered_map and quizerlib2's FlatMap (bench/baseline).
// Usage: ht_bench [filter-substring-of-container-name]. Prints median ns per operation.
#include "ht/ht.hpp"
#include "util/flat_map.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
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
std::uint32_t make_key<std::uint32_t>(std::uint64_t i) {
    return static_cast<std::uint32_t>(i * 2654435761u + 1);
}
// A 64-character key whose first characters are shared, so comparisons read most of the string.
std::string long_key(std::uint64_t i) {
    char buffer[80];
    std::snprintf(buffer, sizeof buffer, "https://example.org/a/long/common/prefix/to/read/%012llu",
                  static_cast<unsigned long long>(i));
    return buffer;
}
struct LongString : std::string {
    using std::string::string;
    LongString(const std::string& s) : std::string(s) {}
};
template <>
LongString make_key<LongString>(std::uint64_t i) {
    return LongString(long_key(i));
}
// Views need storage that outlives the table: a deque never moves its elements.
template <>
std::u32string_view make_key<std::u32string_view>(std::uint64_t i) {
    static std::deque<std::u32string> storage;
    std::u32string text = U"k-";
    for (int digit = 0; digit < 12; ++digit, i /= 10) { text.push_back(static_cast<char32_t>(U'0' + i % 10)); }
    storage.push_back(std::move(text));
    return storage.back();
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

// Each sample runs the workload g_reps times, so that tiny tables still take long enough to time.
std::size_t g_reps = 1;

template <class F>
double median_ns(int runs, std::size_t ops, F&& f) {
    std::vector<double> samples;
    for (int r = 0; r < runs; ++r) {
        const auto start = Clock::now();
        for (std::size_t rep = 0; rep < g_reps; ++rep) { f(); }
        const auto stop = Clock::now();
        samples.push_back(std::chrono::duration<double, std::nano>(stop - start).count() /
                          static_cast<double>(ops * g_reps));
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

// The SPEC section 12 gate: ht::FlatMap within 3% of, or faster than, the best baseline in every column.
bool g_gate = false;  // only the --full run reports the gate
int g_cells = 0;
int g_failed_cells = 0;

void check_gate(const char* label, std::size_t n, const Result& flat, const Result& stdm, const Result& qz) {
    const char* names[] = {"insert", "hit", "miss", "mixed", "erase", "iterate", "copy"};
    const double f[] = {flat.insert, flat.hit, flat.miss, flat.mixed, flat.erase, flat.iterate, flat.copy};
    const double a[] = {stdm.insert, stdm.hit, stdm.miss, stdm.mixed, stdm.erase, stdm.iterate, stdm.copy};
    const double b[] = {qz.insert, qz.hit, qz.miss, qz.mixed, qz.erase, qz.iterate, qz.copy};
    for (int i = 0; i < 7; ++i) {
        double best = a[i];
        if (b[i] >= 0 && (best < 0 || b[i] < best)) { best = b[i]; }
        if (f[i] < 0 || best < 0) { continue; }
        ++g_cells;
        if (f[i] > best * 1.03) {
            ++g_failed_cells;
            std::printf("  GATE FAIL  %s, %zu entries, %s: ht::FlatMap %.1f ns vs best baseline %.1f ns (%+.0f%%)\n",
                        label, n, names[i], f[i], best, (f[i] / best - 1) * 100);
        }
    }
}

template <class K, class V>
void suite(const char* label, std::size_t n, const char* filter) {
    g_reps = std::max<std::size_t>(1, 32768 / n);
    const int runs = n >= 5000000 ? 5 : n >= 500000 ? 9 : 15;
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
    Result r_std, r_qz, r_flat;
    if (wanted("std")) {
        print("std::unordered_map", r_std = run<std::unordered_map<K, V, H>, K, V>(Kind::Std, n, runs, keys, missing, order));
    }
    if (wanted("qz")) {
        print("qz::FlatMap (baseline)",
              r_qz = run<qz::util::FlatMap<K, V, H>, K, V>(Kind::Qz, n, runs, keys, missing, order));
    }
    if (wanted("flat")) {
        print("ht::FlatMap", r_flat = run<ht::FlatMap<K, V, H>, K, V>(Kind::Flat, n, runs, keys, missing, order));
    }
    if (g_gate && filter == nullptr) { check_gate(label, n, r_flat, r_std, r_qz); }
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
    // Usage: ht_bench [container-filter] [--full]. Without --full: the short standard run. With --full: the section 12
    // matrix and the gate summary (takes minutes and several GB at 10M entries). `tune` runs the load-factor study.
    const char* filter = nullptr;
    bool full = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--full") == 0) {
            full = true;
        } else if (filter == nullptr) {
            filter = argv[i];
        }
    }
    if (filter != nullptr && std::strcmp(filter, "tune") == 0) {
        tune();
        return 0;
    }
    if (!full) {
        for (const std::size_t n : {std::size_t{1000}, std::size_t{100000}, std::size_t{2000000}}) {
            suite<std::uint64_t, Payload<8>>("u64 -> 8 B", n, filter);
        }
        for (const std::size_t n : {std::size_t{1000}, std::size_t{100000}}) {
            suite<std::string, Payload<8>>("string(16) -> 8 B", n, filter);
            suite<std::uint64_t, Payload<64>>("u64 -> 64 B", n, filter);
        }
        return 0;
    }
    g_gate = true;
    // The SPEC section 12 matrix, limited where memory makes it unreasonable: 10M entries only for integer keys with
    // 8 B values; strings, views and large values up to 100k entries.
    for (const std::size_t n : {std::size_t{16}, std::size_t{1000}, std::size_t{100000}, std::size_t{10000000}}) {
        suite<std::uint64_t, Payload<8>>("u64 -> 8 B", n, filter);
        suite<std::uint32_t, Payload<8>>("u32 -> 8 B", n, filter);
    }
    for (const std::size_t n : {std::size_t{16}, std::size_t{1000}, std::size_t{100000}}) {
        suite<std::string, Payload<8>>("string(16) -> 8 B", n, filter);
        suite<LongString, Payload<8>>("string(64) -> 8 B", n, filter);
        suite<std::u32string_view, Payload<8>>("u32string_view(14) -> 8 B", n, filter);
        suite<std::uint64_t, Payload<64>>("u64 -> 64 B", n, filter);
        suite<std::uint64_t, Payload<512>>("u64 -> 512 B", n, filter);
    }
    if (g_gate && filter == nullptr) {
        std::printf("\nSPEC section 12 gate (ht::FlatMap within 3%% of the best baseline): %d of %d cells fail\n",
                    g_failed_cells, g_cells);
    }
    return 0;
}

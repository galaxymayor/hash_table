// IndexTable: differential tests against a model (a vector of hashes plus a set of live indices), erase / rewrite /
// decrement_above semantics, tombstone purging, exception safety, copy / move / allocators.
#include "check.hpp"
#include "ht/index_table.hpp"

#include <cstdint>
#include <memory>
#include <random>
#include <set>
#include <stdexcept>
#include <vector>

namespace {

// Model: hashes[i] is the hash of "key i"; live holds the indices stored in the table.
struct Model {
    std::vector<std::size_t> hashes;
    std::set<std::uint32_t> live;
};

template <class Table>
bool agrees(const Table& table, const Model& model) {
    if (table.size() != model.live.size()) { return false; }
    std::set<std::uint32_t> seen;
    table.for_each([&](std::uint32_t index) { seen.insert(index); });
    if (seen != model.live) { return false; }
    for (const std::uint32_t index : model.live) {
        const auto found = table.find(model.hashes[index], [&](std::uint32_t candidate) { return candidate == index; });
        if (!found || *found != index) { return false; }
    }
    return true;
}

template <class Table>
void random_operations(std::uint64_t seed, int operations) {
    Table table;
    Model model;
    std::mt19937_64 rng(seed);
    auto hash_of = [&](std::uint32_t i) { return model.hashes[i]; };
    for (int step = 0; step < operations; ++step) {
        const auto action = rng() % 10;
        if (action < 5 || model.live.empty()) {
            const auto index = static_cast<std::uint32_t>(model.hashes.size());
            // Small hash space on purpose: many tag and probe collisions.
            model.hashes.push_back(static_cast<std::size_t>(rng() % 4096) * 0x9E3779B97F4A7C15ull);
            table.insert(model.hashes[index], index, hash_of);
            model.live.insert(index);
        } else if (action < 8) {
            auto it = model.live.begin();
            std::advance(it, static_cast<std::ptrdiff_t>(rng() % model.live.size()));
            const std::uint32_t index = *it;
            HT_CHECK(table.erase(model.hashes[index], index));
            HT_CHECK(!table.erase(model.hashes[index], index));
            model.live.erase(it);
        } else {
            auto it = model.live.begin();
            std::advance(it, static_cast<std::ptrdiff_t>(rng() % model.live.size()));
            const std::uint32_t from = *it;
            const auto to = static_cast<std::uint32_t>(model.hashes.size());
            model.hashes.push_back(model.hashes[from]);
            HT_CHECK(table.rewrite(model.hashes[from], from, to));
            model.live.erase(it);
            model.live.insert(to);
        }
        if (step % 97 == 0) { HT_CHECK(agrees(table, model)); }
    }
    HT_CHECK(agrees(table, model));
}

void differential() {
    using Narrow = ht::IndexTable<std::uint32_t, ht::GroupWidth<8>>;
    using Default = ht::IndexTable<std::uint32_t>;
    using Wide = ht::IndexTable<std::uint32_t, ht::GroupWidth<32>, ht::probe::Linear>;
    using Quad = ht::IndexTable<std::uint32_t, ht::GroupWidth<16, ht::backend::Swar>, ht::probe::Quadratic>;
    using Double = ht::IndexTable<std::uint32_t, ht::GroupWidth<16>, ht::probe::DoubleHash>;
    for (std::uint64_t seed = 1; seed <= 4; ++seed) {
        random_operations<Narrow>(seed, 20000);
        random_operations<Default>(seed, 20000);
        random_operations<Wide>(seed, 20000);
        random_operations<Quad>(seed, 20000);
        random_operations<Double>(seed, 20000);
    }
}

void decrement_above() {
    ht::IndexTable<std::uint32_t> table;
    std::vector<std::size_t> hashes;
    auto hash_of = [&](std::uint32_t i) { return hashes[i]; };
    for (std::uint32_t i = 0; i < 100; ++i) {
        hashes.push_back(i * 0x9E3779B97F4A7C15ull);
        table.insert(hashes[i], i, hash_of);
    }
    // Remove index 40 the way a caller erasing from the middle of a vector would.
    HT_CHECK(table.erase(hashes[40], 40));
    hashes.erase(hashes.begin() + 40);
    table.decrement_above(40);
    HT_CHECK(table.size() == 99);
    for (std::uint32_t i = 0; i < 99; ++i) {
        HT_CHECK(table.find(hashes[i], [&](std::uint32_t c) { return c == i; }).has_value());
    }
}

void tombstones_stay_bounded() {
    ht::IndexTable<std::uint32_t, ht::GroupWidth<16>> table;
    std::vector<std::size_t> hashes;
    auto hash_of = [&](std::uint32_t i) { return hashes[i]; };
    std::mt19937_64 rng(7);
    // Keep ~100 live indices while churning 200k insert/erase cycles; the slot count must not grow without bound.
    std::vector<std::uint32_t> live;
    for (int i = 0; i < 200000; ++i) {
        const auto index = static_cast<std::uint32_t>(hashes.size());
        hashes.push_back(static_cast<std::size_t>(rng()));
        table.insert(hashes[index], index, hash_of);
        live.push_back(index);
        if (live.size() > 100) {
            const std::size_t victim = rng() % live.size();
            HT_CHECK(table.erase(hashes[live[victim]], live[victim]));
            live[victim] = live.back();
            live.pop_back();
        }
    }
    HT_CHECK(table.size() == live.size());
    HT_CHECK(table.slot_count() <= 1023);
}

struct Boom {};

void exception_safety() {
    ht::IndexTable<std::uint32_t, ht::GroupWidth<16>> table;
    std::vector<std::size_t> hashes;
    bool armed = false;
    auto hash_of = [&](std::uint32_t i) {
        if (armed) { throw Boom{}; }
        return hashes[i];
    };
    for (std::uint32_t i = 0; i < 1000; ++i) {
        hashes.push_back(i * 0x9E3779B97F4A7C15ull);
        // Arm the throwing hash function right before an insert that must grow the table.
        armed = table.size() == table.capacity() && table.size() > 0;
        bool threw = false;
        try {
            table.insert(hashes[i], i, hash_of);
        } catch (const Boom&) {
            threw = true;
        }
        armed = false;
        if (threw) {
            // Strong guarantee: unchanged, and a retry succeeds.
            HT_CHECK(table.size() == i);
            for (std::uint32_t j = 0; j < i; ++j) {
                HT_CHECK(table.find(hashes[j], [&](std::uint32_t c) { return c == j; }).has_value());
            }
            table.insert(hashes[i], i, hash_of);
        }
    }
    HT_CHECK(table.size() == 1000);
}

void copy_move_swap_clear() {
    ht::IndexTable<std::uint32_t> a;
    std::vector<std::size_t> hashes;
    auto hash_of = [&](std::uint32_t i) { return hashes[i]; };
    for (std::uint32_t i = 0; i < 500; ++i) {
        hashes.push_back(i * 0x9E3779B97F4A7C15ull);
        a.insert(hashes[i], i, hash_of);
    }
    auto has = [&](const auto& table, std::uint32_t i) {
        return table.find(hashes[i], [&](std::uint32_t c) { return c == i; }).has_value();
    };
    ht::IndexTable<std::uint32_t> b = a;
    HT_CHECK(b.size() == 500 && a.size() == 500 && has(b, 123));
    ht::IndexTable<std::uint32_t> c = std::move(a);
    HT_CHECK(c.size() == 500 && a.size() == 0 && has(c, 499));
    HT_CHECK(!has(a, 5));  // a moved-from table is empty and usable
    a.insert(hashes[5], 5, hash_of);
    HT_CHECK(has(a, 5));
    a.swap(c);
    HT_CHECK(a.size() == 500 && c.size() == 1);
    a.clear();
    HT_CHECK(a.size() == 0 && !has(a, 7));
    b.shrink_to_fit(hash_of);
    HT_CHECK(b.size() == 500 && has(b, 321));
    ht::IndexTable<std::uint32_t> empty;
    HT_CHECK(empty.slot_count() == 0 && empty.size() == 0 && !has(empty, 0));
    empty.reserve(1000, hash_of);
    HT_CHECK(empty.capacity() >= 1000);
}

void body() {
    differential();
    decrement_above();
    tombstones_stay_bounded();
    exception_safety();
    copy_move_swap_clear();
}

}  // namespace

HT_TEST_MAIN(body)

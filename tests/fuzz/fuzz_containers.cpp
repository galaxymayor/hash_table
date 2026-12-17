// Operation-stream fuzzer. Each input byte pair is an (operation, key) step applied to ht::FlatMap, ht::IndexMap and a
// std model at the same time; any disagreement aborts. Built two ways:
//   * with -DHT_LIBFUZZER (Clang, -fsanitize=fuzzer): the libFuzzer entry point;
//   * otherwise: a standalone driver that feeds pseudo-random inputs (registered as a ctest test).
#include "ht/ht.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <unordered_map>
#include <vector>

namespace {

[[noreturn]] void fail(const char* what) {
    std::fprintf(stderr, "fuzz: mismatch: %s\n", what);
    std::abort();
}

// A weak hash on purpose: many collisions and tag clashes.
struct WeakHash {
    std::size_t operator()(std::uint16_t key) const { return static_cast<std::size_t>(key % 37) * 0x10001u; }
};

template <class Probe, class Width>
void run(const std::uint8_t* data, std::size_t size) {
    ht::FlatMap<std::uint16_t, std::uint32_t, WeakHash, std::equal_to<std::uint16_t>,
                std::allocator<std::pair<const std::uint16_t, std::uint32_t>>, Probe, Width>
        flat;
    ht::IndexMap<std::uint16_t, std::uint32_t, WeakHash, std::equal_to<std::uint16_t>, std::uint16_t, true,
                 std::allocator<std::pair<std::uint16_t, std::uint32_t>>, Probe, Width>
        index;
    std::unordered_map<std::uint16_t, std::uint32_t> model;
    for (std::size_t i = 0; i + 2 < size; i += 3) {
        const std::uint8_t op = data[i] % 6;
        const auto key = static_cast<std::uint16_t>(data[i + 1] | ((data[i + 2] & 3u) << 8));
        const auto value = static_cast<std::uint32_t>(i);
        switch (op) {
            case 0:
            case 1:
                if (flat.try_emplace(key, value).second != model.try_emplace(key, value).second) { fail("insert"); }
                index.try_emplace(key, value);
                break;
            case 2:
                flat[key] = value;
                index[key] = value;
                model[key] = value;
                break;
            case 3:
                if (flat.erase(key) != model.erase(key)) { fail("erase"); }
                index.swap_erase(key);
                break;
            case 4:
                if (flat.erase(key) != model.erase(key)) { fail("erase"); }
                index.shift_erase(key);
                break;
            default: {
                const auto it = model.find(key);
                const std::uint32_t* f = flat.get(key);
                const std::uint32_t* x = index.get(key);
                if ((f != nullptr) != (it != model.end()) || (x != nullptr) != (it != model.end())) { fail("lookup"); }
                if (f != nullptr && (*f != it->second || *x != it->second)) { fail("value"); }
            }
        }
        if (flat.size() != model.size() || index.size() != model.size()) { fail("size"); }
    }
    std::size_t counted = 0;
    for (const auto& [key, value] : flat) {
        const auto it = model.find(key);
        if (it == model.end() || it->second != value) { fail("flat contents"); }
        ++counted;
    }
    if (counted != model.size()) { fail("flat count"); }
    for (const auto& [key, value] : index) {
        const auto it = model.find(key);
        if (it == model.end() || it->second != value) { fail("index contents"); }
    }
}

void run_all(const std::uint8_t* data, std::size_t size) {
    run<ht::probe::Triangular, ht::GroupWidth<16>>(data, size);
    run<ht::probe::Linear, ht::GroupWidth<8>>(data, size);
    run<ht::probe::DoubleHash, ht::GroupWidth<16, ht::backend::Swar>>(data, size);
}

}  // namespace

#ifdef HT_LIBFUZZER
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    run_all(data, size);
    return 0;
}
#else
int main() {
    std::mt19937_64 rng(2024);
    for (int round = 0; round < 300; ++round) {
        std::vector<std::uint8_t> input(rng() % 6000);
        // Alternate between uniform bytes and a narrow key range so erase/insert cycles hit the same keys.
        const bool narrow = round % 2 == 1;
        for (auto& byte : input) { byte = static_cast<std::uint8_t>(narrow ? rng() % 24 : rng()); }
        run_all(input.data(), input.size());
    }
    std::puts("ok");
    return 0;
}
#endif

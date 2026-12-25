# ht

A header-only C++23 library of hash tables, so that other projects do not have to write their own.

- Flat SwissTable-style tables with SIMD group probing, tombstone-based erase and selectable probing strategies.
- Insertion-ordered tables whose values live in a `std::vector`.
- Containers for common jobs: string keys, counting, grouping, small integer keys, two-way maps, stable addresses.
- A hashing layer (`ht::hash_value`) covering almost any key type, with SipHash-1-3 as the default for text.
- Every public class and function documents its asymptotic cost (`Time:` / `Space:`), and a lint enforces it.

Status: all six milestones have code, tests and documentation, but the performance gate is **not met** (see
[Performance](#performance)) and the library has only been verified on the toolchains listed under
[Verification](#verification). It has not been used by another project yet. The specification is
[docs/SPEC.md](docs/SPEC.md).

## Requirements

- A C++23 compiler: GCC 13+, Clang 17+ or MSVC 19.38+.
- Linux x86-64 or Windows x64 (other targets should compile but are untested).
- CMake 3.24+ for the tests and benchmarks; the library itself has no dependencies beyond the standard library.

## Using it

```cmake
add_subdirectory(hash_table)
target_link_libraries(my_target PRIVATE ht::ht)
```

```cpp
#include <ht/ht.hpp>

ht::FlatMap<std::uint32_t, int> m;
m[7] = 1;
if (int* v = m.get(7)) { ++*v; }   // get() returns a pointer or nullptr: cheaper than find()
m.erase(7);

ht::IndexMap<std::string, double> prices;   // entries in insertion order, in a std::vector
prices.try_emplace("tea", 3.5);
prices["coffee"] = 4.0;
for (const auto& [name, price] : prices) { /* insertion order, plain vector iteration */ }
prices.swap_erase("tea");                   // O(1), moves the last entry into the hole
prices.shift_erase("coffee");               // O(n), keeps the order; there is no plain erase()

ht::StringMap<int> words;                   // lookup by string_view, no allocation
++words["hello"];
bool seen = words.contains(std::string_view("hello"));

ht::Counter<std::string> counter;
counter["a"]++;
auto top = counter.most_common(3);
```

## Containers

| Type | Use it for |
| --- | --- |
| `FlatMap`, `FlatSet` | The default. Values live in the slots; erase leaves tombstones that are purged in place. Pointers and iterators are invalidated by any insertion that rehashes. |
| `InsertOnlyMap` | Caches without erase: no tombstones. Same interface as quizerlib2's `FlatMap` (`find` returns a pointer, `try_emplace(key, value)`). |
| `IndexMap`, `IndexSet` | Insertion order, fast iteration, large values. Entries in a `std::vector`, a table of 16/32/64-bit indices on the side (`IndexTable`). |
| `StringMap`, `StringSet` | String keys (`char`, `wchar_t`, `char8_t`, `char16_t`, `char32_t`), looked up by view. |
| `Counter` | `counter[key]++`, `most_common(k)`, `total()`. |
| `MultiMap` | Key to a `std::vector` of values (`groups[key].push_back(x)`). |
| `DenseMap` | Small unsigned integer keys indexing a vector directly, with an overflow table for large keys. |
| `BiMap` | One-to-one pairs searchable from both sides. |
| `FrozenStringMap` | A fixed set of string keys known when the program is written. The compiler builds the table: no startup cost, at most one key comparison per lookup, and a key that occurs twice does not compile. |
| `NodeMap`, `NodeSet` | Elements that never move (one allocation each). They offer `get` / `try_emplace` / `for_each` instead of iterators. |

Common policies, as template parameters: hasher, equality, allocator (including `std::pmr`), probing strategy
(`probe::Triangular` by default, `Linear`, `Quadratic`, `DoubleHash`), group width and backend
(`GroupWidth<16>` by default; SSE2 on x86-64, portable SWAR elsewhere; `GroupWidth<32, backend::Avx2>` only when named
explicitly and compiled with AVX2 enabled) and the load policy (`LoadPolicy<7, 8>` by default for width 16).
Width 32 is experimental: it was not faster than 16 in the measurements.

Hashers: `DefaultHash<K>` is the fast non-keyed `FastHash` for integers, enums, floats and non-string pointers, and the
keyed `SeededHash` (SipHash-1-3 under a per-process random key, safe against crafted collisions) for strings and
composite keys. `ht::hash_value` handles integers, enums, floats, pointers, strings and other contiguous ranges, tuples,
optional, variant, chrono types, `std::hash` types and user types through an ADL `ht_hash` function. Hash values of
keyed hashers differ between processes: never store them or let them decide output order.

Guarantees and rules are in the SPEC: invalidation (section 8), exception safety (section 9). In short: insertion has
the strong guarantee; a hasher must not throw for a key that is already stored in a `FlatMap`/`FlatSet`/`InsertOnlyMap`
(the index containers do not need that).

## Building and testing

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

- `ctest` also runs the documentation lint (`tools/check_complexity.py`), which fails if a public class or function
  lacks a `Time: O(...)` comment, and a stand-alone fuzz driver (`tests/fuzz/`).
- `-DHT_SANITIZERS="address;undefined"` builds the tests with sanitizers (GCC, Clang; MSVC supports `address`).
- Debug builds define `HT_DEBUG`, which enables extra assertions.
- On MinGW, `ctest` puts the compiler's directory first on `PATH` so that the matching `libstdc++-6.dll` is loaded;
  running a test executable by hand needs the same.
- With Clang, `-DHT_LIBFUZZER` and `-fsanitize=fuzzer` build `tests/fuzz/fuzz_containers.cpp` as a libFuzzer target.

## Performance

`bench/` compares against `std::unordered_map` and a verbatim copy of quizerlib2's `FlatMap`:

```sh
cmake -S . -B build-bench -G Ninja -DHT_BUILD_BENCH=ON -DHT_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build-bench
build-bench/bench/ht_bench          # short standard set; ht_bench --full: the SPEC matrix; ht_bench flat | qz | std | index | insertonly | tune
```

Results so far (GCC on Windows and on WSL2 Linux; no Clang or MSVC numbers): `FlatMap` is several times faster than `std::unordered_map`. Against quizerlib2's `FlatMap` it is faster on large tables (at 10M entries by 1.6x to 2.7x for insert) but slower on small ones: in the full-matrix run 53 of 161 cells miss the SPEC's "within 3% of the best baseline" gate, 46 of them at 16 and 1k entries (insert, hit, copy, iterate). The gate is therefore not met. `ht_bench` runs a short standard set; `ht_bench --full` runs the matrix. Details, caveats and the load-factor measurements are in [docs/BENCHMARKS.md](docs/BENCHMARKS.md).

## Verification

| Toolchain | Tests |
| --- | --- |
| MinGW GCC 13.2, Windows (Release and Debug) | pass |
| GCC 15.2, Linux (WSL2; Release, and Debug with ASan + UBSan) | pass |
| MSVC (Visual Studio 18, Release, local) | pass |
| Clang | not run locally; CI only, last result unknown |
| GitHub Actions workflow (`.github/workflows/ci.yml`) | an earlier revision failed on Clang and MSVC; fixed locally, not yet re-run |

## Layout

```text
include/ht/        public headers (ht.hpp includes everything); detail/ is internal; hash/ is the hashing layer
tests/unit/        unit and differential tests, with a small in-tree harness (tests/support/check.hpp)
tests/fuzz/        operation-stream fuzzer
bench/             benchmarks and the quizerlib2 baseline copy
tools/             check_complexity.py and its tests
docs/              SPEC.md (normative), BENCHMARKS.md, data/ (raw benchmark output)
```

## License

MIT. See [LICENSE](LICENSE).

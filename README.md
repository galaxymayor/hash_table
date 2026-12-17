# ht

A header-only C++23 library of hash tables, so that other projects do not have to write their own.

Status: milestones M1 (hashing, lint, CI), M2 (`FlatSet`, `FlatMap`) and M3 (probing strategies, AVX2, `InsertOnlyMap`), M4 (`IndexTable`, `IndexMap`, `IndexSet`) and M5 (`StringMap`, `Counter`, `MultiMap`, `DenseMap`, `BiMap`, `NodeMap`) done; M6 (benchmarks, fuzzing) is under way: first results in [docs/BENCHMARKS.md](docs/BENCHMARKS.md), performance gate not yet met. See [docs/SPEC.md](docs/SPEC.md).

## Planned features

- SwissTable-style flat tables (`ht::FlatMap`, `ht::FlatSet`) with SSE2, AVX2 and portable SWAR group probing.
- Tombstone-based erase with in-place rehash.
- Selectable probing strategies (triangular, linear, quadratic, double hashing).
- Hashing for almost any key type (`ht::hash_value`): integers, enums, floats, pointers, strings, ranges, tuples, optional, variant, chrono, `std::hash` types and user types via `ht_hash`.
- Hashers: SipHash-1-3 keyed (`ht::SeededHash`, `ht::KeyedHash`) as the default for string keys, and a fast non-keyed one (`ht::FastHash`). Transparent forms support heterogeneous lookup.
- Index containers (`ht::IndexMap`, `ht::IndexSet`, `ht::IndexTable`): values live in a `std::vector` and the table stores only indices.
- Specialized containers: `InsertOnlyMap`, `StringMap`, `Counter`, `MultiMap`, `DenseMap`, `BiMap`, `NodeMap`.
- Every public function and class documents its asymptotic cost (`Time:` / `Space:`).

## Requirements

- C++23 compiler: GCC 13+, Clang 17+, MSVC 19.38+.
- Linux x86-64 or Windows x64.
- CMake 3.24+ (for tests and benchmarks).

## Usage (planned)

```cmake
add_subdirectory(hash_table)
target_link_libraries(my_target PRIVATE ht::ht)
```

```cpp
#include <ht/ht.hpp>

ht::FlatMap<std::uint32_t, int> m;
m[7] = 1;
if (int* v = m.get(7)) { ++*v; }
m.erase(7);
```

## Building the tests

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

`ctest` also runs the documentation lint (`tools/check_complexity.py`), which fails if a public class or function lacks a
`Time: O(...)` comment. Pass `-DHT_SANITIZERS="address;undefined"` to build the tests with sanitizers (GCC, Clang; MSVC
supports `address`). On MinGW, `ctest` puts the compiler's directory first on `PATH` so the matching `libstdc++-6.dll` is
loaded; running a test executable by hand needs the same.

## License

To be decided.

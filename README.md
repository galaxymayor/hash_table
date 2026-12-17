# ht

A header-only C++23 library of hash tables, so that other projects do not have to write their own.

Status: milestone M1 in progress (SipHash-1-3 done; tables not started). See [docs/SPEC.md](docs/SPEC.md).

## Planned features

- SwissTable-style flat tables (`ht::FlatMap`, `ht::FlatSet`) with SSE2, AVX2 and portable SWAR group probing.
- Tombstone-based erase with in-place rehash.
- Selectable probing strategies (triangular, linear, quadratic, double hashing).
- SipHash-1-3 keyed hashing (`ht::SeededHash`) as the default for string keys, plus a fast non-keyed hasher.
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
```

## Building the tests

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

## License

To be decided.

# ht — Specification

Status: all milestones implemented; the section 12 performance gate is not met (see `docs/BENCHMARKS.md`). This document is normative; where an implementation note below departs from an earlier plan, the note is current. "Must", "should" and "may" are used in the RFC 2119 sense.

## 1. Purpose and scope

`ht` is a header-only C++23 library of hash tables, so that other projects never have to write their own.

- It must be a **superset** of what quizerlib2 needs today (section 11 lists the needs one by one).
- It must **not modify** any other library. Migration is out of scope; consumers adopt `ht` on their own schedule.
- It must perform **no worse** than `std::unordered_map`/`std::unordered_set` and than quizerlib2's `qz::util::FlatMap` (section 12).

Non-goals: ordered containers, concurrent containers, persistence/serialization, Python bindings, the `std::unordered_*` bucket interface and node handles (`extract`, `merge`).

## 2. Toolchain and platforms

| Item | Requirement |
|---|---|
| Language | C++23 (`-std=c++23` / `/std:c++latest`). |
| Platforms | Linux x86-64, Windows x64. Other targets must compile but are untested. |
| Compilers | GCC 13+, Clang 17+, MSVC 19.38+ (VS 2022 17.8). |
| Dependencies | Standard library only. Tests use a small in-tree harness (`tests/support/check.hpp`) and benchmarks a hand-written driver, so building needs no network access. |
| Packaging | CMake `INTERFACE` target `ht::ht`; headers under `include/ht/`. |
| SIMD | The group **width** (a layout property) and the group **backend** (an instruction-set property) are separate. Default width is 16 on every target. Backends: SSE2 (x86-64 baseline), AVX2 (width 32 only, and only when named explicitly as `backend::Avx2`), and a portable SWAR fallback. Backends must produce identical results for a given width. All selection is at compile time; there is no runtime CPU dispatch (section 5.1). |

All public names live in namespace `ht`; implementation details in `ht::detail`.

## 3. Documentation and comment rules

- README, all comments and all documentation are written in **English**.
- Every public class, class template, function, and member function has a comment stating its asymptotic cost in `Time:` and, where it allocates or stores data, `Space:` lines. Costs say whether they are worst case, expected, or amortized. `n` is the element count, `m` the key length, `c` the capacity.
- A CI script (`tools/check_complexity.py`) fails the build if a public declaration lacks a `Time:` line.
- Every comment on an operation that may invalidate iterators, pointers or references says so (section 8).

## 4. Hashing layer (`ht/hash/`)

### 4.1 SipHash-1-3

- `ht::siphash<C, D>(key, bytes)` implements SipHash-C-D; `ht::siphash13` is the `<1, 3>` instance. Time: O(m). Space: O(1).
- Output must match the reference test vectors from the SipHash paper (C=2, D=4) and published 1-3 vectors; both are unit tests.
- `ht::HashKey` is a 128-bit key. `ht::process_hash_key()` returns a per-process random key (thread-safe first use; may throw if no entropy source exists).
- `ht::SeededHash<T>` hashes string-like, integral, enum, pointer, `std::pair`, `std::tuple` and `std::array` keys with SipHash-1-3 under the process key. It is the **default hasher for string-like keys**.
- Hash values differ between processes. They must not be stored, serialized, or decide any output order.

### 4.2 Engines, `hash_value` and hashers

Hashing is split into three layers so that every key type works with every hash function.

- **Engine** (`ht/hash/engines.hpp`): three operations, `bytes(span)`, `integer(uint64)` and `combine(seed, h)`. `FastEngine` is non-keyed (128-bit multiply folds; a wyhash-class byte hash) and not resistant to chosen-key collisions. `SipEngine` is SipHash-1-3 under an explicit key (default key zero, for deterministic tests). `ProcessSipEngine` is SipHash-1-3 under `process_hash_key()`.
- **`ht::hash_value(engine, x)`** (`ht/hash/value.hpp`) hashes a value of any supported type with any engine: integers (sign- or zero-extended), enums, floating point (-0.0 equals +0.0, all NaNs equal), pointers, character strings and arrays, contiguous ranges of integers (as raw bytes, so `std::string`, `std::string_view`, `const char*` and string literals hash identically), tuple-like types, `optional`, `variant`, `monostate`, chrono durations and time points, anything with `std::hash`, and ordered or unordered ranges (the latter order-independently). Types of your own opt in through an ADL function `ht_hash(const Engine&, const T&)` built from `ht::hash_all`. Anything else is a compile error. The exact rules are in the header comment.
- **Hashers** (`ht/hash/hashers.hpp`): `FastHash<T>`, `SeededHash<T>`, `KeyedHash<T>` (stateful), `Identity<T>`, and `DefaultHash<T>` (fast for numbers, enums and object pointers; keyed SipHash for strings and composites). `T = void` gives a transparent hasher that enables heterogeneous lookup. Stateless hashers are empty classes.
- `ht::hash_combine(seed, h)` is the hand-written combiner for composite keys.

Scalars, tuples of scalars, `fast_hash_bytes` and `siphash` are usable in constant expressions; hashing text and ranges is not (`std::as_bytes` is not constexpr).

## 5. Core design (SwissTable style)

### 5.1 Layout

`ht::detail::RawTable` is the engine shared by every set/map in this library.

- The slot count is `c = 2^k - 1` with `c >= Width - 1` (15, 31, 63, ... for width 16). Probe positions are taken modulo `2^k = c + 1`, so the position `c` acts as one extra, never-full slot that holds the sentinel. This is the layout Abseil uses; it lets iteration stop at a sentinel byte and lets a group load at any position read the next bytes without wrapping.
- A **control byte array** of `c + Width` bytes: one per slot, `control[c] = SENTINEL`, and `Width - 1` cloned bytes `control[c + 1 + i] = control[i]` after it.
- Control byte values: `EMPTY = 0b1000'0000`, `DELETED = 0b1111'1110` (tombstone), `SENTINEL = 0b1111'1111`, **full = 0b0hhh'hhhh** where `h` is the 7 low-order bits of the hash (H2). The slot index comes from the remaining bits (H1).
- A **slot array** after the control bytes, in the same allocation. A table that never held an element owns no memory: its control pointer is a static group `{SENTINEL, EMPTY, ...}`, so lookups on it need no special case.
- Group width `Width` is a template parameter: 16 (default), 8 or 32. **The default never depends on compiler flags or the target**, so the type `ht::FlatMap<K, V>` has the same layout in every translation unit (no ODR hazard).
- The backend is the second argument of `GroupWidth<Width, Backend>`. `backend::Auto` (the default) is SSE2 on x86-64 and the portable SWAR code elsewhere, whatever the width and whatever flags the translation unit is built with. `backend::Avx2` (width 32 only) must be named explicitly and needs `-mavx2` or `/arch:AVX2`; it is never chosen automatically, because that would make one type mean different code in translation units built with and without AVX2. Asking for `Avx2` or `Sse2` where the target lacks it is a compile error. All backends give identical results.
- Rationale for no runtime dispatch: a per-call indirect call prevents inlining of a ~1-2 ns operation, and a runtime-chosen width would make layout a runtime property of every table.
- **Load policy.** The maximum load factor is the compile-time template argument `ht::LoadPolicy<Num, Den>`; there is no runtime `max_load_factor` setter (the limit is folded into the `growth_left` arithmetic, and a runtime value would cost a field and a division). The library chooses the default from the group width:

  | Width | Default maximum load | Why |
  |---|---|---|
  | 8 | 3/4 | keeps P(group full) near 12% |
  | 16 | 7/8 | the Abseil value |
  | 32 | 15/16 | keeps P(group full) near 12% |

  Rationale: an unsuccessful lookup stops at the first group that contains an `EMPTY` byte. If each slot is full with probability `a`, a group of `W` slots is full with probability about `a^W`, and the expected number of groups visited is `1 / (1 - a^W)`. Choosing `a <= 0.12^(1/W)` bounds that probability near 12%, about 1.13 groups per miss. This is an approximation (displaced elements make neighboring groups correlated, so the true probability is somewhat higher), and tombstones count as full. The values above are therefore **starting defaults, to be tuned against the section 12 benchmarks in M6**, not proven optima. `InsertOnlyMap` (no tombstones) and `IndexTable` (4-byte slots, cheaper to keep sparse) may get different defaults from the same benchmarks.
- **No automatic lower bound.** `erase` never shrinks the table. Automatic shrinking would make an erase/insert cycle at the boundary rehash repeatedly, and it would invalidate iterators during erase loops, which the standard containers allow. Shrinking is explicit: `shrink_to_fit()` and `rehash(n)`.

### 5.2 Lookup

1. Compute `h = hasher(key)`; `H1 = h >> 7`, `H2 = h & 0x7f`.
2. Probe groups (section 6). In each group compare all control bytes with `H2` in one instruction, iterate set bits, and compare keys for candidates.
3. If the group contains an `EMPTY` byte, the key is absent. Otherwise continue probing.

Time: expected O(1) hash probes plus one O(m) key comparison per H2 match; worst case O(c).

### 5.3 Insertion, erasure and tombstones

- Insertion takes the first `EMPTY` or `DELETED` slot found along the probe sequence after confirming the key is absent.
- Erasure writes `EMPTY` if the group around the slot already contains an `EMPTY` byte in a way that cannot break any probe chain, otherwise `DELETED` (a tombstone). This matches Abseil's rule and is specified in the implementation notes.
- `growth_left` counts insertions possible before a rehash. Tombstones do not give growth back, except when they are reused.
- When `growth_left` reaches 0: if `size <= (max_load - 3/32) * capacity` (many tombstones; 25/32 for the width-16 default of 7/8), **rehash in place** at the same capacity to purge tombstones; otherwise **grow** to `2 * capacity`. The `3/32` margin is part of `LoadPolicy` (`ht::LoadPolicy<Num, Den, InPlaceMargin>`). Time: amortized O(1) per insertion, O(c) for the rehash itself.
- Why the margin: an in-place rehash costs O(c) and frees at least `3c/32` slots, so it is amortized over at least `3c/32` insertions, at most about 10.7 slot moves per insertion. This holds for any width.
- `erase`, `clear` and `shrink_to_fit` are provided; `reserve(n)` guarantees no rehash for the next `n` insertions.

### 5.4 Small tables

There is no special path for small tables: the smallest allocation has `Width - 1` slots (15 for width 16), and the first insertion allocates it. An empty table owns no memory (section 5.1).

## 6. Probing strategies (selectable)

A probing strategy is a policy type passed as a template argument and satisfies `ht::ProbeStrategy`:

```cpp
struct Probe {                       // per-lookup state, O(1) to construct
    std::size_t start(std::size_t h1, std::size_t mask) const noexcept;
    std::size_t next(std::size_t mask) noexcept;   // returns the next group offset
};
```

Built-in strategies, all operating at group granularity:

| Name | Sequence | Notes |
|---|---|---|
| `ht::probe::Triangular` (default) | `+W, +2W, +3W, ...` | Visits every group exactly once when the group count is a power of two. Same as Abseil. |
| `ht::probe::Linear` | `+W, +W, +W, ...` | Best locality, most vulnerable to clustering. |
| `ht::probe::Quadratic` | `+W*(3, 10, 21, 36, ...)`, i.e. `W*(i + 2i^2)` | Hexagonal numbers. Plain `i^2` is **not** a permutation modulo a power of two (it skips groups), so it cannot be used; a polynomial with an odd linear and an even quadratic coefficient is. |
| `ht::probe::DoubleHash` | step `W * s` with `s` odd, derived from the hash | Least clustering, worst locality. An odd multiplier is coprime with the group count, so every group is visited. |

A custom strategy must visit every group before repeating one; the library asserts this in debug builds and tests it for all built-in strategies at every capacity up to 2^16.

## 7. Containers

Every container accepts `Hash`, `KeyEqual`, `Allocator`, `ProbeStrategy` and `GroupWidth` template arguments after the key/value types, with the defaults above. All are allocator-aware (`std::allocator_traits`, propagation traits respected, `std::pmr` usable).

### 7.1 Flat containers (values stored in the slots)

| Type | Description |
|---|---|
| `ht::FlatSet<K>` | Set; keys live in slots. |
| `ht::FlatMap<K, V>` | Map; `std::pair<const K, V>`-like entries live in slots. |
| `ht::NodeMap<K, V>`, `ht::NodeSet<K>` | Same table, but each element is a separate heap node so addresses stay stable across rehash. |

API: the `std::unordered_map` surface (`insert`, `emplace`, `try_emplace`, `insert_or_assign`, `operator[]`, `at`, `find`, `contains`, `count`, `erase` (key, iterator, range), `clear`, `reserve`, `swap`, `size`, `empty`, `capacity`, iteration, `operator==`, range and initializer-list construction, `insert_range` (C++23), `erase_if` free function), without bucket interface and node handles. Additional lookups, for callers that do not want iterators:

- `V* get(const K&) noexcept` and `const V* get(const K&) const noexcept`: pointer or null (this is what quizerlib2's `FlatMap::find` returns).
- `try_emplace` and `insert_or_assign` construct in place and return an iterator and a flag, as in the standard; `emplace` builds a temporary `std::pair<K, V>` first, so prefer `try_emplace`.

All lookups are heterogeneous when both `Hash` and `KeyEqual` are transparent.

### 7.2 Index containers (values stored in a vector)

The "light table" requested for large or heavy values. The table stores **only indices** into a `std::vector`; the vector owns the data.

- `ht::IndexTable<Index = std::uint32_t, Width, Probe, Load, Alloc>`: the low-level building block. Each slot is one `Index`; the table stores no keys and does not know what the indices refer to. `find(hash, matches)` takes a predicate that compares the key stored at a candidate index, so the same table can index any external array. A slot's control byte keeps the 7-bit H2, so most mismatches are rejected without touching the caller's storage. `insert(hash, index, hash_of)`, `erase(hash, index)` (found by tag and index value, no key comparison), `rewrite(hash, from, to)` and `decrement_above(threshold)` (O(slot count), for erasing from the middle of the caller's vector) support the two erase styles. Growth and tombstone purging need each key's hash again, so `insert`, `reserve` and `shrink_to_fit` take a `hash_of(index)` callback. Every rebuild (growth and purge alike) fills fresh arrays and swaps them in on success, so all of these have the strong guarantee even if `hash_of` throws; unlike `FlatMap`, `IndexMap` therefore needs no "hasher must not throw" precondition. There is no tag-only mode: the index array is the table's purpose.
- `ht::IndexMap`/`ht::IndexSet` take a `StoreHash` template flag. When true, each entry also stores its 64-bit hash, so a rehash costs O(c) with no key access and no `Hash` call; when false, rehash recomputes hashes in O(c + total key length). The default is true unless the key is an integral, enum or pointer type (where hashing is cheaper than the extra 8 bytes of memory traffic).
- `ht::IndexMap<K, V, Hash, KeyEq, Index, StoreHash, Alloc, Probe, Width, Load>` and `ht::IndexSet<K, ...>`: own a `std::vector<Entry>` (`std::pair<K, V>` / `K`), an optional parallel `std::vector<size_t>` of hashes, and an `IndexTable`. Iterators are vector iterators (insertion order, identical in every process). Keys must not be modified through iterators (documented, not enforced); `IndexSet` iterators are const. Erasure has no ambiguous `erase`: `swap_erase[_at]` is O(1) and moves the last entry into the hole (requires nothrow move assignment); `shift_erase[_at]` is O(n) and keeps the order; `erase_if(pred)` is a stable O(n) compaction that evaluates `pred` on every entry before changing anything. Inserting beyond `numeric_limits<Index>::max() + 1` entries throws `std::length_error`. Insertion has the strong guarantee. Also provided: `get(key) -> Value*`, `get_index(key) -> optional<size_t>`, `entries()` span, `entry_at`, `value_at`, `front`/`back`/`pop_back`, heterogeneous lookup when `Hash` and `KeyEq` are transparent, order-insensitive `operator==`.
  - Iteration is in **insertion order** and is **deterministic across processes** (unaffected by seeded hashing).
  - Entries are contiguous: `entries()` returns a `std::span<Entry>`; `get_index(key)` returns the position.
  - `erase(key)` is O(1) expected using swap-with-last (`swap_erase`, changes order) or O(n) order-preserving (`shift_erase`). Both are provided and named explicitly; there is no ambiguous `erase`.
  - `Index` may be `std::uint16_t`, `std::uint32_t` or `std::uint64_t`; inserting past `numeric_limits<Index>::max()` throws `std::length_error`.
  - Reallocation of the vector invalidates pointers to entries; indices stay valid until erased.

### 7.3 Specialized containers

| Type | Description |
|---|---|
| `ht::InsertOnlyMap<K, V>` | No erase, no tombstones; smallest control logic; for caches. API-compatible with quizerlib2 `FlatMap` (`find` returns `V*`, `try_emplace(key, value)`). |
| `ht::StringMap<V>` | String keys; lookup by `std::basic_string_view<C>` or `const C*` without allocating; `operator[](view)` inserts, `const operator[](view)` throws `std::out_of_range`. Replaces quizerlib2 `WstringMap`. Works for `char`, `wchar_t`, `char8_t`, `char16_t`, `char32_t`. |
| `ht::StringSet` | Same for sets. Replaces `unordered_set<String, Transparent...>`. |
| `ht::Counter<K, N = std::size_t>` | `counter[key]++`, `most_common(k)` (O(n log k)), `total()`. |
| `ht::MultiMap<K, V>` | Key to `std::vector<V>` grouping (`groups[key].push_back(x)`), built on `IndexMap`. |
| `ht::DenseMap<V>` | Unsigned integer keys. Keys below a threshold index a vector directly; others go to an overflow `FlatMap`. |
| `ht::FrozenStringMap<V, C, N>` | Read-only, string-view keys fixed at compile time (`constexpr ht::FrozenStringMap MAP(ENTRIES);`, one or more arrays of pairs). `get`, `contains`, `at`, iteration in array order. A duplicate key is a compile error. |
| `ht::BiMap<L, R>` | Two `IndexTable`s over one vector, lookup in both directions. Erase moves the last pair into the hole. |

Implementation notes (M5): `StringMap`/`StringSet` wrap `FlatMap`/`FlatSet` with `std::basic_string` keys, transparent hashing and `string_view` lookups; the key string is allocated only on insertion. `Counter::total()` is O(n) (so `operator[]` can return a plain reference). `MultiMap` is an `IndexMap<K, std::vector<V>>`. `DenseMap` keeps `std::optional<V>` slots below a configurable `dense_limit` (default 65536) and uses a `FlatMap` overflow above it. `NodeMap`/`NodeSet` store `unique_ptr` nodes in a `FlatMap`/`FlatSet`; they expose `get`/`try_emplace` returning stable addresses and `for_each` instead of iterators.

`FrozenStringMap` uses perfect hashing with one displacement per bucket ("hash and displace") instead of `RawTable`, which cannot be built in a constant expression. Keys are hashed with the non-keyed `fast_hash_bytes`, since the process key only exists at run time. That is safe for untrusted lookups: each lookup probes one slot and compares at most one key, and a text longer than every key is rejected before hashing. The constructor is `consteval`, so there is no path that builds a table at run time.

## 8. Invalidation rules

| Container | Insert (no rehash) | Insert (rehash) | Erase |
|---|---|---|---|
| FlatMap/FlatSet/InsertOnlyMap | none | all iterators, pointers, references | only the erased element |
| NodeMap/NodeSet | none | iterators only; pointers/references stay valid | only the erased element |
| IndexMap/IndexSet | none | iterators/pointers if the vector reallocates; indices stay valid | `swap_erase`: erased index and the last index; `shift_erase`: all indices after the erased one |

## 9. Error handling and guarantees

- `at()` throws `std::out_of_range`. Allocation failure throws `std::bad_alloc` and leaves the table unchanged (strong guarantee for all insertions that do not throw from user types).
- Throwing from `Hash`, `KeyEqual` or an element constructor during insertion leaves the table unchanged (strong guarantee), including when the insertion triggers a rehash that then fails.
- A rehash moves elements when `K` and `V` are nothrow-move-constructible (or not copyable), and copies them into the new table otherwise, so a throwing copy leaves the old table in place. Purging tombstones in place needs nothrow moves and is replaced by a copying rebuild of the same size when moves may throw.
- **Hasher requirement:** `Hash` must not throw for a key that is already stored in the table. A rehash hashes every stored key and cannot be rolled back half way; if the hasher throws there the table is left in an unspecified state (elements may be lost or leaked). `ht`'s own hashers satisfy this: the process key is initialized by the first key hashed, before any rehash.
- Debug builds (`HT_DEBUG`) assert iterator validity (generation counter) and probe-sequence completeness. Release builds have no such overhead.
- No function calls `abort`, `exit` or writes to streams.

## 10. Source layout

```
include/ht/
  ht.hpp                  umbrella header
  hash/siphash.hpp        SipHash-C-D, siphash13, HashKey, process_hash_key
  hash/mix.hpp            fast_mix, fast_hash_bytes, hash_combine (non-keyed primitives)
  hash/engines.hpp        FastEngine, SipEngine, ProcessSipEngine
  hash/value.hpp          hash_value, hash_all, HashEngine, the ht_hash customization point
  hash/hashers.hpp        BasicHasher, FastHash, SeededHash, KeyedHash, Identity, DefaultHash
  concepts.hpp            Hasher, KeyEqual, ProbeStrategy
  probe.hpp               Triangular, Linear, Quadratic, DoubleHash
  detail/group.hpp        SSE2 / AVX2 / SWAR group operations
  detail/raw_table.hpp    control bytes, probing, rehash
  index_table.hpp         IndexTable
  load_policy.hpp         LoadPolicy, DefaultLoadPolicy
  detail/config.hpp       compiler macros (HT_NO_UNIQUE_ADDRESS, HT_ASSERT, ...)
  detail/index_store.hpp  engine shared by IndexMap and IndexSet
  flat_map.hpp  flat_set.hpp  insert_only_map.hpp
  index_map.hpp  index_set.hpp
  string_map.hpp (StringMap, StringSet)  counter.hpp  multi_map.hpp  dense_map.hpp  bi_map.hpp
  node_map.hpp (NodeMap, NodeSet)
  frozen_string_map.hpp   FrozenStringMap, built by the compiler
tests/unit/   tests/support/   tests/fuzz/   bench/   tools/   docs/
```

## 11. quizerlib2 coverage (superset check)

Needs read from quizerlib2 as of this writing. Each must be a documented, tested use case:

| quizerlib2 usage | ht replacement |
|---|---|
| `qz::util::FlatMap<K,V>`: insert-only, `find` returns `V*`, `try_emplace(key, value)`, string keys, process-seeded hash | `ht::InsertOnlyMap`, also `ht::FlatMap::get` |
| `qz::util::SeededHash`, `HashKey`, `process_hash_key`, `siphash<C,D>` | `ht::SeededHash`, `ht::HashKey`, `ht::process_hash_key`, `ht::siphash<C,D>` |
| `WstringTransparentHash/Equal`, `WstringTransparentMap`, `WstringMap` (`operator[]` insert, const `operator[]` throws) | `ht::StringMap`, transparent hashers |
| `unordered_set<String, Transparent...>` (word list) | `ht::StringSet` |
| `unordered_map<StringView, WordAttributesView>` (views as keys) | `ht::FlatMap<std::u32string_view, ...>` (key type is a view; the caller guarantees lifetime) |
| `unordered_map<uint32_t, std::array<Known,2>>` (dense or sparse ids) | `ht::DenseMap` |
| Static lookup tables (`command_table`, `format_table`) | `ht::FrozenStringMap` |
| Large values or order-sensitive iteration | `ht::IndexMap` |

Also covered, because sibling libraries need them: stateful hash/equality functors, and `key -> count` and `key -> vector` maps (`Counter`, `MultiMap`).

## 12. Performance requirements

Benchmarks live in `bench/` and compare against `std::unordered_map`/`std::unordered_set` and a verbatim copy of quizerlib2's `FlatMap` (copied into `bench/baseline/`; quizerlib2 itself is never touched).

Workloads: insert-only; lookup hit; lookup miss; erase-heavy; mixed 70/20/10; iteration; copy; reserve then fill. Key types: `uint32_t`, `uint64_t`, short and long `std::string`, `std::u32string_view`. Sizes: 16, 1k, 100k, 10M entries. Value sizes: 8, 64, 512 bytes.

Acceptance gate: for every (workload, key, size) cell, the median of 15 runs of `ht::FlatMap` (default policies) is **at least as fast as** both baselines, within a 3% noise margin, on Linux x86-64 (GCC and Clang) and Windows x64 (MSVC). Memory per element must not exceed the baselines. `InsertOnlyMap` is compared against quizerlib2's `FlatMap` on its own workloads. A regression fails CI.

The gate for `IndexMap` is: lookup within 10% of `FlatMap` for values over 64 bytes, and iteration faster than `FlatMap` for all sizes.

Status: measurements are in `docs/BENCHMARKS.md`. The full-matrix run on Linux (GCC 15, WSL2; `ht_bench --full`) fails the gate in 53 of 161 cells: 46 of them at 16 and 1k entries (insert, hit, copy, iterate against `qz::FlatMap`), 6 at 100k entries (large values and views) and 1 at 10M entries. Larger tables are mostly faster than both baselines. Not measured: Clang, MSVC, the 10M row for strings and large values, repeated runs on a quiet machine. `IndexMap` hit lookups at 100k entries and above are also slower than the 10% target.

## 13. Testing

- **Differential tests**: random operation sequences checked against `std::unordered_map` for every container, with key spaces chosen to force collisions, tombstones and rehash in place.
- **Adversarial hashers**: constant hash, only-high-bits hash, only-low-bits hash, identity hash (all in the `FlatSet` tests), a weak hash in the fuzzer, and a throwing hash in the `IndexMap` tests.
- **Probe strategies**: every built-in strategy is checked to visit every group of the ring exactly once, at every power-of-two ring size up to 2^14, for widths 8, 16 and 32 and several start positions; the table tests are templated over all strategies and over width and backend configurations.
- **Compile-time tables**: `FrozenStringMap` lookups in `static_assert` and at run time for every character type, and a check that duplicate keys do not compile.
- **SipHash**: reference vectors, plus cross-check that SSE2/AVX2/SWAR group backends agree.
- **Fuzzing**: `tests/fuzz/fuzz_containers.cpp` applies byte-encoded operation streams to `FlatMap`, `IndexMap` and a `std::unordered_map` model with a deliberately weak hasher. It runs as a stand-alone driver in ctest and, built with Clang and `-DHT_LIBFUZZER`, as a libFuzzer target (CI job `fuzz`).
- **Sanitizers**: ASan and UBSan with GCC on Linux have been run clean; the CI workflow also requests them with Clang and ASan with MSVC. TSan for the process-key initialization is **not done**.
- **Allocator tests**: counting allocator (no leaks, all allocations balanced), stateful and propagating allocators, `std::pmr`.
- **Complexity lint**: `tools/check_complexity.py` (section 3).

## 14. Development process

- Git, branch `main`; commits are small, imperative and in English. Commit messages carry **no** `Co-Authored-By` trailer.
- Each milestone below ends with all tests green on both platforms.

## 15. Milestones

| ID | Content |
|---|---|
| M1 (done) | Repository skeleton, CMake, CI, `hash/` (SipHash-1-3, SeededHash, FastHash), complexity lint |
| M2 (done) | `detail/group.hpp` (SWAR, SSE2), `RawTable`, `probe::Triangular`, `LoadPolicy`, `FlatSet`/`FlatMap` with erase, tombstones, in-place purge, allocator support |
| M3 (done) | Remaining probe strategies, AVX2 backend for width 32, `InsertOnlyMap`, heterogeneous lookup and allocator-propagation tests |
| M4 (done) | `IndexTable`, `IndexMap`, `IndexSet` |
| M5 (done) | `StringMap`, `StringSet`, `Counter`, `MultiMap`, `DenseMap`, `BiMap`, `NodeMap`/`NodeSet` |
| M6 (code done, gate not met) | Benchmark harness and baseline copy, load-factor measurements, fuzz target, documentation. Full benchmark matrix run and CI green on all jobs. Open: the section 12 gate (53 of 161 cells fail, see `docs/BENCHMARKS.md`). |

## 16. Decisions and open questions

Resolved:

- AVX2 is selected at compile time only, and only by naming `GroupWidth<32, backend::Avx2>`; the default width is fixed at 16 and the default backend never depends on compiler flags (sections 2 and 5.1).
- `IndexTable` has no tag-only mode; the real trade-off is whether to store hashes in entries, controlled by `StoreHash` (section 7.2).

- The maximum load factor is a compile-time `LoadPolicy` whose default depends on group width; there is no automatic shrinking (section 5.1).
- The library is no longer required to be header-only (2026-12-25). Everything still is, and `FrozenStringMap` has to be: its table is built where it is declared.

Open:

- The load defaults in section 5.1 stayed at their starting values: the one tuning run (width 16, triangular, `FlatMap`) found no change justified. Other widths, probes and containers were not measured.
- `GroupWidth<32>` did not beat width 16 in the informal timings, so it is documented as experimental; it is not part of the benchmark runs in `docs/BENCHMARKS.md`.
- The section 12 gate: hit lookups are not clearly faster than quizerlib2's `FlatMap`, `IndexMap` hits at 100k entries and above are 30% to 50% slower than `FlatMap`'s, and the full matrix of sizes, key types and compilers has not been measured.
- Whether `IndexTable`'s `Index` width should be picked automatically from `reserve()` hints (default: no, it is an explicit template argument).

## 17. Implementation notes and pitfalls

- **MSVC and empty members.** MSVC places an empty `[[msvc::no_unique_address]]` member at offset 0, overlapping the first real member, and value-initializing it writes a byte there. Classes that hold empty hasher, equality or allocator members therefore declare them **before** every other data member (`RawTable`, `IndexTable`, `IndexStore`). Do not reorder them.
- **Empty tables** share one static group of control bytes (`detail::kEmptyGroup`, a namespace-scope `constexpr` array; a function-local `static constexpr` initialized by a lambda was zero-filled by MSVC), so a lookup in an empty table needs no special case and an empty table never allocates.
- **Allocator member** is default-initialized, not value-initialized, so tables work with allocators that have no default constructor (such as a counting allocator holding a pointer).
- **Prefetch.** `find_index` prefetches the slot at the first probe position while it reads the control bytes. It helps hit-heavy workloads on large tables and costs a little on misses (`docs/BENCHMARKS.md`).
- **Iteration** checks the next control byte before falling back to a group scan.
- **Portability.** `-Wconversion` and `-Wsign-conversion` differ between compilers and data models (for example `std::mt19937::result_type` is 64-bit on LP64 Linux), so warnings-as-errors can fail on one platform only.


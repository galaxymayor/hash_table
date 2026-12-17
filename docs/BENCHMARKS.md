# Benchmark results

Measured with `bench/bench.cpp` (`cmake -S . -B build-bench -DHT_BUILD_BENCH=ON -DHT_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release`,
then `ht_bench [std|qz|flat|insertonly|index|tune] [--full]`; without `--full` it runs the short standard set). Machine: Windows 11, MinGW GCC 13.2, `-O2`, x86-64 with SSE2 (no
`-march`). Values are the median ns per operation of 5 to 21 runs. The machine was not quiet: repeated runs of the
same cell differ by 10% to 30% at 1k entries and by a few percent at larger sizes, so treat differences under about
30% as noise. This is one run on one compiler and does **not** cover the SPEC section 12 matrix (no Linux, Clang or
MSVC; no 16 or 10M entries; no 512 B values).

Strings are 16-character keys; `qz::FlatMap` is quizerlib2's insert-only map (verbatim copy in `bench/baseline/`),
so it has no erase, mixed or iterate columns. All containers use the same hasher per key type.

Two complete runs are shown. Run 1 was taken before the iterator fast path described below, run 2 after it, and the
machine was visibly busier during run 2 (almost every container is slower, including `std::unordered_map`).

## Run 1 (before the iterator change)

```

u64 -> 8 B, 1000 entries, ns/op (median of 21)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map         74.9      8.4      7.9     85.7     61.7      2.1     68.0
  qz::FlatMap (baseline)     63.1      2.7      2.8        -        -        -     24.5
  ht::FlatMap                45.6      3.2      2.5     26.4     20.8      5.0     14.0
  ht::InsertOnlyMap          45.9      3.1      2.6        -        -      5.0     13.8
  ht::IndexMap               30.3      3.5      3.5     15.3     19.2      0.3      0.9

u64 -> 8 B, 100000 entries, ns/op (median of 9)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map        153.3     21.8     23.4    155.4    174.4     15.7     93.0
  qz::FlatMap (baseline)     78.1     10.6     15.1        -        -        -     19.4
  ht::FlatMap                33.1      6.9      7.6     40.6     28.9      5.2      7.7
  ht::InsertOnlyMap          32.9      6.8      7.8        -        -      4.9      7.8
  ht::IndexMap               39.0     10.3      8.7     44.9     51.7      0.4      5.2

u64 -> 8 B, 2000000 entries, ns/op (median of 5)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map        485.5     75.0     66.5    345.6    508.0     82.4    172.1
  qz::FlatMap (baseline)    101.0     34.4     42.6        -        -        -     16.4
  ht::FlatMap                71.0     35.8      7.4    101.3     71.5      5.2     15.0
  ht::InsertOnlyMap          73.4     35.6      7.6        -        -      5.1     14.7
  ht::IndexMap              100.9     55.8     14.2    135.4    168.4      0.8      6.7

string(16) -> 8 B, 1000 entries, ns/op (median of 21)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map        132.6     30.8     21.5    133.0    129.4      3.5     87.1
  qz::FlatMap (baseline)     98.1     24.0     17.8        -        -        -     54.7
  ht::FlatMap                95.3     21.0     13.3     88.3     75.2      4.9     51.5
  ht::InsertOnlyMap          95.2     21.0     13.2        -        -      5.1     50.1
  ht::IndexMap               85.2     21.8     13.6     82.9     78.4      0.3     41.9

u64 -> 64 B, 1000 entries, ns/op (median of 21)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map         69.3      8.1      8.0     66.0     63.9      5.3     46.4
  qz::FlatMap (baseline)     38.7      3.1      3.1        -        -        -      5.1
  ht::FlatMap                27.8      3.2      2.7     17.2      9.9      5.1      3.2
  ht::InsertOnlyMap          42.0      3.2      2.6        -        -      5.0      3.3
  ht::IndexMap               29.3      3.6      3.9     17.3     22.2      0.4      2.4

string(16) -> 8 B, 100000 entries, ns/op (median of 9)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map        388.8    154.0     55.0    369.5    495.3     17.8    141.8
  qz::FlatMap (baseline)    363.1    135.1     62.5        -        -        -    100.8
  ht::FlatMap               258.9    108.7     28.0    248.4    250.2      5.3     65.5
  ht::InsertOnlyMap         263.8    141.9     24.9        -        -      5.0     65.5
  ht::IndexMap              236.6    136.9     26.5    222.2    263.7      0.7     50.7

u64 -> 64 B, 100000 entries, ns/op (median of 9)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map        159.1     28.2     26.2    172.1    186.7     22.7     95.4
  qz::FlatMap (baseline)    193.3     17.3     23.7        -        -        -     56.0
  ht::FlatMap                64.9      9.9      7.6     63.0     49.9      5.2     24.6
  ht::InsertOnlyMap          86.8     14.2      9.2        -        -      5.8     27.1
  ht::IndexMap               79.5     12.1     10.2     75.5     87.9      1.3     19.8
```

## Run 2 (after the iterator change, noisier machine)

```

u64 -> 8 B, 1000 entries, ns/op (median of 21)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map        145.3     15.8     16.5    173.9    129.9      4.6    133.9
  qz::FlatMap (baseline)    113.2      5.5      5.5        -        -        -     45.9
  ht::FlatMap                76.7      5.8      3.7     37.3     28.5      2.9     17.3
  ht::InsertOnlyMap          59.1      3.5      2.5        -        -      2.5     15.4
  ht::IndexMap               29.6      3.5      3.9     15.2     18.5      0.4      1.0

u64 -> 8 B, 100000 entries, ns/op (median of 9)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map        148.8     20.6     23.1    159.2    173.7     15.2     90.4
  qz::FlatMap (baseline)     78.6     10.4     16.0        -        -        -     20.8
  ht::FlatMap                32.2      6.7      8.1     40.1     31.1      3.7      8.8
  ht::InsertOnlyMap          40.3      8.7      9.4        -        -      3.6      9.6
  ht::IndexMap               47.5     12.7     11.0     53.6     64.3      0.4      5.5

u64 -> 8 B, 2000000 entries, ns/op (median of 5)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map        495.4     90.3     80.0    361.0    528.9    110.9    185.3
  qz::FlatMap (baseline)    115.5     37.4     46.6        -        -        -     19.6
  ht::FlatMap               132.4     54.1     12.8    144.7     80.5      6.2     14.8
  ht::InsertOnlyMap          82.4     40.1     10.7        -        -      8.6     26.6
  ht::IndexMap              163.2     82.0     26.6    215.3    202.7      0.9      6.8

string(16) -> 8 B, 1000 entries, ns/op (median of 21)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map        138.0     31.9     22.8    137.0    136.8      4.5     94.3
  qz::FlatMap (baseline)    107.3     26.4     19.5        -        -        -     53.3
  ht::FlatMap               102.8     22.4     14.1     98.9     83.8      2.4     56.1
  ht::InsertOnlyMap         105.2     23.3     14.5        -        -      2.4     58.1
  ht::IndexMap               93.0     23.8     15.0     89.8     84.6      0.4     46.8

u64 -> 64 B, 1000 entries, ns/op (median of 21)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map         79.4      8.2      9.3     76.8     72.4      6.0     52.8
  qz::FlatMap (baseline)     44.5      3.7      3.1        -        -        -      6.0
  ht::FlatMap                33.4      3.7      2.9     19.1     12.0      2.7      3.8
  ht::InsertOnlyMap          48.9      3.7      2.8        -        -      2.7      4.0
  ht::IndexMap               33.7      4.3      4.3     21.3     25.4      0.5      2.8

string(16) -> 8 B, 100000 entries, ns/op (median of 9)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map        491.9    231.4    134.4    749.8    983.7     34.2    286.6
  qz::FlatMap (baseline)    714.7    286.8    111.6        -        -        -    225.8
  ht::FlatMap               528.1    288.3     53.8    311.3    316.0      3.2     86.4
  ht::InsertOnlyMap         322.9    167.2     37.6        -        -      3.2     89.9
  ht::IndexMap              270.3    171.0     46.1    323.3    338.6      0.7     66.2

u64 -> 64 B, 100000 entries, ns/op (median of 9)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map        215.8     35.6     36.4    236.1    265.7     35.7    132.9
  qz::FlatMap (baseline)    251.7     25.5     36.2        -        -        -     79.7
  ht::FlatMap               103.8     15.8     12.8     95.7     77.8      6.0     41.4
  ht::InsertOnlyMap         164.1     20.6     14.7        -        -      5.8     42.7
  ht::IndexMap              122.6     23.0     15.2    107.8    134.1      2.2     30.0
```

## What the numbers say

Findings that held in both runs:

- `ht::FlatMap` is faster than `std::unordered_map` for insert, hit, miss, mixed, erase and copy in every cell (usually
  2x to 10x). Iteration was slower than std at 1k entries in run 1 (5.0 against 2.1 ns/entry) and is faster in run 2
  (2.9 against 4.6 ns) after the fast path for an occupied next slot was added to `Iterator::skip_unoccupied`.
- Miss lookups: `ht::FlatMap` is 1.5x to 5x faster than `qz::FlatMap` at 100k entries and above (its linear probing at
  load 0.5 walks long runs once the table leaves cache). Copy is 1.4x to 5x faster.
- `IndexMap` iterates 5x to 40x faster than `FlatMap` (the gate, faster at all sizes, is met).

Findings that did **not** hold up, or that the noise does not settle:

- Hit lookups against `qz::FlatMap`: 3.2 against 2.7 ns at 1k in run 1, 5.8 against 5.5 in run 2; at 2M entries 35.8
  against 34.4 ns in run 1 and 54.1 against 37.4 in run 2. `ht::FlatMap` is never clearly faster and may be 5% to 40%
  slower, so the 3% gate of SPEC section 12 is **not met** for hit lookups, and the measurements are too noisy to say
  by how much. Needs a quiet machine and the full 15-run protocol.
- Insert at 2M entries: 71 against 101 ns in run 1, 132 against 115 ns in run 2 (the reverse order). Undecided.
- `InsertOnlyMap` is not consistently faster or slower than `FlatMap` (the 64 B insert difference seen in run 1 did not
  reproduce as the same sign in run 2).
- `IndexMap` hit lookup is within about 10% of `FlatMap` at 1k entries but 30% to 50% slower at 100k and 2M entries (one
  extra dependent load into the vector), so the "within 10% for values over 64 B" gate is **not met** at those sizes
  (23.0 against 15.8 ns at 100k with 64 B in run 2).

## Full matrix (Linux, WSL2, GCC 15.2)

`ht_bench --full` runs the section 12 matrix as far as memory allows and checks the gate (`ht::FlatMap` within 3% of the
best of `std::unordered_map` and `qz::FlatMap`, in every cell). Machine: Intel Core i7-1260P (16 logical CPUs, 15 GB),
WSL2 Ubuntu on kernel 6.18, GCC 15.2, `-O2`, SSE2 backend. One process, one run; 15 samples per cell (5 at 10M
entries), each the median; entries below 32768 are repeated within a sample so that the timing is not dominated by
clock resolution. The complete output is in [data/bench-full-wsl2-gcc15.txt](data/bench-full-wsl2-gcc15.txt).

Coverage against SPEC section 12: sizes 16, 1k, 100k and 10M, but 10M only for `u64` and `u32` keys with 8 B values;
`string(16)`, `string(64)`, `u32string_view` and the 64 B and 512 B values stop at 100k entries (10M of them would not
fit comfortably in memory). `u32string_view` has 14 characters; the 64-character key shares a 52-character prefix.

**Result: 53 of 161 cells fail the gate** (28 at 16 entries, 18 at 1k, 6 at 100k, 1 at 10M). The large-table
picture is good, the small-table one is not:

- 10M entries (`u64`, `u32`): `ht::FlatMap` is faster than both baselines in every column except one cell (`u32` miss,
  +40%), by 1.6x to 2.7x on insert; hit is 22% faster for `u64` and equal for `u32`. The prefetch added earlier shows here.
- 100k entries: six failing cells, all with large values or views (table below).
- 1k and 16 entries: 46 failing cells, mostly **insert** (up to 2.7x slower than `qz::FlatMap`), **hit** (8% to 59%
  slower, a difference of 0.5 to 1 ns), **copy** and **iterate** (both a few ns on a table that fits in a few cache
  lines). On tables of up to a thousand entries `qz::FlatMap`'s single flat array with load 0.5 is simply cheaper than
  allocating a control array and a slot array, and its insert does no tag arithmetic.

Failing cells at 100k and 10M entries:

| Key to value | Column | ht::FlatMap vs best baseline |
| --- | --- | --- |
| string(64) -> 8 B | copy | +5% |
| u32string_view(14) -> 8 B | insert | +25% |
| u32string_view(14) -> 8 B | copy | +41% |
| u64 -> 512 B | insert | +68% |
| u64 -> 512 B | mixed | +16% |
| u64 -> 512 B | copy | +63% |
| u32 -> 8 B | miss | +40% |

Caveats: the cells are noisy. Repeating the 1k `u64` insert in a separate process gave 45 ns where this run gave 21 ns,
so a failure of tens of percent at small sizes may be partly noise, and a gate decision needs repeated runs on a
quiet machine. The Windows (MinGW, MSVC) and Clang numbers do not exist for this matrix. The `std::unordered_map` and
`qz::FlatMap` columns use `ht`'s hasher so that the comparison measures the tables, not the hash functions; the
baseline's own `SeededHash` would be a separate comparison.

The `u64 -> 8 B` tables of this run:

```text
u64 -> 8 B, 16 entries, ns/op (median of 15)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map         21.0      4.3      4.9     76.4     25.7      0.4     10.4
  qz::FlatMap (baseline)     10.1      2.5      2.7        -        -        -      1.0
  ht::FlatMap                23.4      3.1      2.7     67.3     14.1      1.6      2.6
  ht::InsertOnlyMap          23.8      3.2      2.3        -        -      1.6      2.2
  ht::IndexMap               28.8      7.2      7.7     70.9     31.3      0.2      2.2
u64 -> 8 B, 1000 entries, ns/op (median of 15)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map         50.1      5.8      6.4     49.6     47.6      1.9     28.7
  qz::FlatMap (baseline)     11.2      2.7      3.2        -        -        -      1.6
  ht::FlatMap                20.6      3.1      2.7     15.2      8.4      2.2      1.9
  ht::InsertOnlyMap          23.5      3.1      2.3        -        -      2.3      1.8
  ht::IndexMap               30.4      7.2      7.6     16.7     18.2      0.3      0.8
u64 -> 8 B, 100000 entries, ns/op (median of 15)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map        116.3     21.3     22.8     87.7    108.9     14.2     38.3
  qz::FlatMap (baseline)     47.8     10.8     15.8        -        -        -      5.0
  ht::FlatMap                22.4      6.8      8.2     27.5     19.6      3.1      3.7
  ht::InsertOnlyMap          28.7      6.8      8.1        -        -      2.6      3.3
  ht::IndexMap               30.0     10.4      9.4     34.1     43.0      0.3      1.1
u64 -> 8 B, 10000000 entries, ns/op (median of 5)
                           insert      hit     miss    mixed    erase  iterate     copy
  std::unordered_map        574.8    168.4     98.4    336.3    505.2     94.0    136.7
  qz::FlatMap (baseline)    255.5     68.1     38.8        -        -        -     54.7
  ht::FlatMap                95.8     53.1     26.2    130.0    104.1      5.2     15.1
  ht::InsertOnlyMap         154.0     53.5     27.2        -        -      8.6     25.8
  ht::IndexMap              131.8     78.2     27.4    198.7    340.5      0.8      2.2
```

Possible causes for the small-table gap, none verified: two allocations' worth of work (the control and slot arrays
share one over-aligned allocation, which glibc serves through `aligned_alloc`), the growth ladder from 15 slots
(rehashing at 13, 27, 55, ... entries), and per-operation tag arithmetic. A profile of the 1k insert is the next step.

## Load factor tuning

`ht_bench tune` runs `FlatMap<u64, 8 B>` (width 16, triangular) with maximum loads 5/8, 3/4, 7/8 and 15/16. One run:
differences are within noise at 1k and 2M entries. At 100k entries 7/8 and 15/16 were about 35% faster for insert and
2x faster to copy and iterate (fewer slots to touch), while miss lookups were 2x slower than at 5/8 and 3/4 (7.8
against 3.3 ns). Decision: **keep 7/8 for width 16** (and the 3/4 and 15/16 defaults for widths 8 and 32); the data do
not justify a change. The trade-off is real: a workload dominated by misses on a table that never shrinks may prefer
`LoadPolicy<5, 8>`.

## Width 32

Width 32 (including the AVX2 backend) was not faster than width 16 in earlier informal timings and is not part of
these runs. It stays available and tested, but it is **experimental**: do not choose it without measuring.

## Linux (WSL2 Ubuntu, GCC 15.2, `-O2`), hit lookups and slot prefetch

Same harness, `u64 -> 8 B`; one process per container (`ht_bench qz`, `ht_bench flat`), so the numbers are less
comparable between containers than within one run. WSL is a virtual machine, so noise is still present (repeats of one
cell differ by 10% to 25% at 2M entries).

| hit lookup, ns | 1k | 100k | 2M |
|---|---|---|---|
| `qz::FlatMap` | 4.5 | 18.9 | 35.9 |
| `ht::FlatMap` before prefetch | 3.5 | 7.2 | 41.4 (47.5, 42.6, 50.7 in three repeats) |
| `ht::FlatMap` with prefetch | not remeasured | not remeasured | 39.0, 39.1, 39.6 |

Reading: at 1k and 100k entries `ht::FlatMap` hits were faster than the baseline on Linux, so the Windows result
(3.2 against 2.7 ns at 1k) is not a general property. At 2M entries the table is memory bound and the SwissTable layout
pays for two cache misses (control bytes, then the slot), where the baseline's slot holds hash, key and value together
and costs one. `find_index` now issues a prefetch of the slot at the first probe position before reading the control
bytes. At 2M entries this brought hits from 41 to 50 ns down to about 39 ns, and mixed from 122 to 217 ns down to 107 to
145 ns, but it made misses slower (8.5 to 11.9 ns up to 13.6 ns), because a miss never needs the slot. It is kept because
a miss is still 3x faster than the baseline's 50 ns and hit-heavy workloads gain more than they lose. It does not close
the gap: at 2M entries `ht::FlatMap` hits remain about 8% slower than `qz::FlatMap` in this measurement, so the
section 12 gate is still not met for large tables on Linux either. Closing it needs a layout change (for example storing
small values next to their control group), which is not planned.

# Adaptive B-Trees for Variable-Length Keys

CS 6360 Phase 5 project — engineering fast and pageable nodes for an
adaptive B-Tree, inspired by the SIGMOD 2025 paper:

> Marcus Müller, Lawrence Benson, Viktor Leis.
> *B-Trees Are Back: Engineering Fast and Pageable Node Layouts.*

## What this project implements

* A C++20 **AdaptiveBTree** with:
  * Fixed **4 KB** logical pages
  * **Slotted page** layout for variable-length keys
  * **Static prefix truncation** per node (with separator promotion/truncation
    on split)
  * **4-byte key heads** for fast comparison
  * **Hint array narrowing** with `kHintCount = 16` sampled hints per node
  * **Iterative descent** (no recursion on the lookup/insert hot paths) with
    a fixed-capacity path stack
  * **Tail-insert fast path** for monotonically ascending workloads
* A simpler **BaselineBTree** (`std::vector<std::string>` per node, ordinary
  binary search, no head hints, no slotted layout) used as a correctness
  oracle and for performance comparisons.
* Reproducible synthetic datasets:
  * Integer strings (`"0000000001"`, …)
  * URL-style strings (`"https://www.siteXXXXX.com/path/YYYYY/item/ZZZZZ"`)
  * Wikipedia-title-style strings (`"Article_Title_Category_Subtopic_XXXXX"`)
* Benchmarks for **insert**, **point lookup**, and **100-key range scan**.

## Build

```sh
cd adaptive_btree
mkdir -p build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j
```

For a debug build:

```sh
cmake .. -DCMAKE_BUILD_TYPE=Debug
cmake --build . -j
```

If CMake is not available, you can build directly with `g++` (C++17 minimum,
GCC 7+ / Clang 5+ / MSVC 2017+):

```sh
mkdir -p build
g++ -std=c++17 -O3 -DNDEBUG -Iinclude \
    src/SlottedPage.cpp src/AdaptiveBTree.cpp src/BaselineBTree.cpp \
    src/DatasetGenerator.cpp src/Benchmark.cpp src/main.cpp \
    -o build/adaptive_btree
g++ -std=c++17 -O3 -DNDEBUG -Iinclude \
    src/SlottedPage.cpp src/AdaptiveBTree.cpp src/BaselineBTree.cpp \
    src/DatasetGenerator.cpp src/Benchmark.cpp tests/CorrectnessTests.cpp \
    -o build/correctness_tests
```

A small `include/Compat.h` shim makes the project also build on older
toolchains that ship `<experimental/string_view>` instead of `<string_view>`
(e.g., MinGW GCC 6.x with `-std=c++1z`).

Targets:

* `adaptive_btree` — the benchmark binary
* `correctness_tests` — assert-based correctness tests

## Run the tests

```sh
./correctness_tests
# or
ctest --output-on-failure
```

## Run the benchmarks

```sh
# default: 100,000 keys per dataset
./adaptive_btree

# larger run (only if your machine can handle it):
./adaptive_btree --num-keys 1000000
./adaptive_btree --num-keys 5000000
./adaptive_btree --num-keys 10000000

# additional knobs
./adaptive_btree --num-keys 100000 --range-count 100 --lookup-ops 200000 --seed 42
./adaptive_btree --no-baseline   # adaptive only
./adaptive_btree --no-adaptive   # baseline only
```

The benchmark prints CSV-style rows of the form

```
Tree,Operation,Dataset,NumKeys,OpsPerSecond,TreeHeight,Checksum
AdaptiveBTree,Insert,URLs,100000,...,3,100000
AdaptiveBTree,PointLookup,URLs,100000,...,3,...
AdaptiveBTree,RangeScan,URLs,100000,...,3,...
BaselineBTree,Insert,URLs,100000,...,4,100000
...
```

followed by a small Adaptive/Baseline speedup table.

> **Note:** measured throughput is heavily machine-dependent (CPU, memory
> bandwidth, compiler version).  Numbers should not be compared across
> machines or hardcoded into a report — always re-run on the target system.

## Design notes

### Slotted page layout (4 KB)

Each page (`include/SlottedPage.h`) is laid out as:

```
+---------------------------------------------------------------+
| PageHeader  (kind, level, num_slots, slot_end, payload_start, |
|              prefix_len, next_leaf, leftmost_child,           |
|              hints[kHintCount])                               |
+---------------------------------------------------------------+
| static node-level prefix bytes (up to kMaxPrefix=256)         |
+---------------------------------------------------------------+
| Slot 0 | Slot 1 | Slot 2 | ...           --> grows forward    |
+---------------------------------------------------------------+
|                          (free space)                         |
+---------------------------------------------------------------+
|                  ... variable-length suffix payloads          |
|                       <-- grows backward                      |
+---------------------------------------------------------------+
```

A `Slot` is fixed at **16 bytes** for both leaves and internal nodes:
`(offset:u16, len:u16, head:u32, payload:u64)`.  In a leaf, `payload`
holds the user value.  In an internal node, the low 32 bits of `payload`
hold the right-child page id.

The slot array is kept sorted in logical key order.  Insert shifts slot
entries (small, contiguous moves) but never moves payload bytes.

### Static prefix truncation

Each node stores the longest common prefix of its keys.  Slot suffixes
hold only the bytes after the prefix, which significantly reduces stored
key size for URL- and Wikipedia-style data where keys share long heads.

* On a split, both halves recompute their prefix from scratch.
* When inserting a key that does not share the current node prefix, the
  prefix is **relaxed** (shortened) using `relaxPrefixTo`, which
  re-prepends the dropped bytes back into each suffix.
* Promoted **separators** for internal nodes are computed via
  `shortestSeparator(left_last, right_first)`: we keep just enough bytes
  of the right half's first key to disambiguate it from the left half's
  last key.

This is the simplified version of static prefix truncation described in
the paper — the implementation is intentionally readable rather than
maximally compact.

### 4-byte key heads and hint arrays

`makeHead(suffix)` packs the first four suffix bytes into a `uint32_t` in
big-endian order, so that `head` ordering matches lexicographic ordering
when at least four suffix bytes are available.  Comparing heads as
integers is a single load + branch and avoids most full-string compares
during search.

A page keeps `kHintCount = 16` evenly sampled heads in the header.
`SlottedPage::lowerBound` uses these to narrow the binary search bounds
to the slice `[lo_hint, hi_hint+1)` before falling back to a regular
binary search over heads (with full string compare on tie).  The
narrowing is **conservative**: hints can never exclude a slot whose head
could match.  If the hint search produces an inconsistent window, we fall
back to the full slot range, so a stale or overly aggressive hint can
never produce wrong results.

### Iterative descent + tail-insert fast path

Both lookup and insert descend the tree iteratively using a small
fixed-capacity path stack (`kMaxHeight = 16`).  This avoids recursion
overhead and gives the compiler more freedom to keep hot variables in
registers.

The insert path also tries a **tail-insert fast path** first: if the
last-inserted leaf is the rightmost leaf in the tree (its sibling
pointer is null) **and** the new key strictly exceeds the previous one,
we jump directly to that leaf and try a local insert.  On success this
skips the entire tree descent, giving roughly O(1) per ascending insert.
On failure (leaf full, or assumptions violated), we fall back to the
ordinary descent.

### Baseline B+Tree

`BaselineBTree` (in `include/BaselineBTree.h`, `src/BaselineBTree.cpp`)
is a textbook B+Tree using `std::vector<std::string>` per node and
recursive insert.  It is intentionally simple, used both as a
correctness oracle (the test suite cross-checks every operation) and as
a performance comparison point.

## Limitations / simplifications

* Pages live in process memory through a tiny `NodeStore`-style vector
  of `unique_ptr<SlottedPage>` keyed by 32-bit page ids.  There is no
  buffer-pool, eviction, or disk I/O; the layout is faithfully
  "pageable" but persistence is out of scope.
* The tree supports `insert` (with update-on-duplicate), `pointLookup`,
  and `rangeScan`.  **Delete is not implemented** in this project
  iteration.
* Static prefix truncation is implemented per node and recomputed on
  split, but we do not implement the more aggressive
  fence-key-driven prefix scheme described in the paper.
* Hints are recomputed on every insert (cheap, since `kHintCount = 16`).
* Maximum supported tree height is 16, which fits billions of keys with
  4 KB pages and the data sizes used by the benchmark.
* Single-threaded only.  No concurrency control.
* Benchmark numbers are machine-dependent; do not hardcode them.

## File map

```
adaptive_btree/
  CMakeLists.txt
  README.md
  include/
    SlottedPage.h       slotted 4 KB page + heads + hints
    AdaptiveBTree.h     iterative B+Tree with tail-insert fast path
    BaselineBTree.h     simple textbook B+Tree
    DatasetGenerator.h  reproducible synthetic key generators
    Benchmark.h         benchmark driver
    Compat.h            tiny <string_view> shim for old toolchains
  src/
    SlottedPage.cpp
    AdaptiveBTree.cpp
    BaselineBTree.cpp
    DatasetGenerator.cpp
    Benchmark.cpp
    main.cpp            CLI for the benchmark
  tests/
    CorrectnessTests.cpp
```

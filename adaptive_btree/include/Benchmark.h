// Benchmark.h
// Driver for measuring insert / point-lookup / range-scan throughput on the
// adaptive and baseline trees.  Output is CSV-style.

#pragma once

#include "DatasetGenerator.h"

#include <cstddef>
#include <string>
#include <vector>

namespace adb {

struct BenchConfig {
    size_t   num_keys     = 100000;
    size_t   range_count  = 100;
    size_t   lookup_ops   = 0;     // 0 = num_keys
    uint64_t seed         = 42;
    bool     run_adaptive = true;
    bool     run_baseline = true;
};

// Runs the full benchmark sweep across {Integers, URLs, Wikipedia} datasets
// and prints a CSV table to stdout.  Returns 0 on success.
int runBenchmarks(const BenchConfig& cfg);

// Prints why the numbers differ instead of how fast they are: heap bytes per
// tree and comparisons per point lookup.  Returns 0 on success.
int runExplain(const BenchConfig& cfg);

} // namespace adb

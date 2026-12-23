// Benchmark.cpp -- measure insert / lookup / range-scan throughput.

#include "Benchmark.h"

#include "AdaptiveBTree.h"
#include "BaselineBTree.h"

#if defined(__APPLE__)
  #include <malloc/malloc.h>
#elif defined(__GLIBC__)
  #if __GLIBC_PREREQ(2, 33)
    #include <malloc.h>
    #define ADB_HAVE_MALLINFO2 1
  #endif
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace adb {

namespace {

using clk = std::chrono::steady_clock;

double secondsBetween(clk::time_point a, clk::time_point b) {
    return std::chrono::duration<double>(b - a).count();
}

// Volatile sink to defeat dead-code elimination.
volatile uint64_t g_sink = 0;

struct Result {
    std::string tree, op, dataset;
    size_t      num_keys = 0;
    double      ops_per_second = 0.0;
    size_t      tree_height = 0;
    uint64_t    checksum = 0;
};

void printHeader() {
    std::printf("Tree,Operation,Dataset,NumKeys,OpsPerSecond,TreeHeight,Checksum\n");
}

void printRow(const Result& r) {
    std::printf("%s,%s,%s,%zu,%.0f,%zu,%llu\n",
        r.tree.c_str(), r.op.c_str(), r.dataset.c_str(),
        r.num_keys, r.ops_per_second, r.tree_height,
        static_cast<unsigned long long>(r.checksum));
    std::fflush(stdout);
}

template <typename Tree>
Result benchInsert(const std::string& tree_name, const char* dataset_name,
                   const std::vector<std::string>& keys, Tree& tree) {
    auto t0 = clk::now();
    for (size_t i = 0; i < keys.size(); ++i) {
        tree.insert(keys[i], static_cast<uint64_t>(i + 1));
    }
    auto t1 = clk::now();
    double s = secondsBetween(t0, t1);
    Result r;
    r.tree = tree_name; r.op = "Insert"; r.dataset = dataset_name;
    r.num_keys = keys.size();
    r.ops_per_second = (s > 0) ? keys.size() / s : 0.0;
    r.tree_height = tree.height();
    r.checksum = tree.size();
    return r;
}

template <typename Tree>
Result benchPointLookup(const std::string& tree_name, const char* dataset_name,
                        const std::vector<std::string>& keys,
                        const std::vector<uint32_t>& probe,
                        const Tree& tree) {
    uint64_t acc = 0;
    auto t0 = clk::now();
    for (uint32_t idx : probe) {
        uint64_t v = 0;
        if (tree.pointLookup(keys[idx], v)) {
            acc += v;
        }
    }
    auto t1 = clk::now();
    g_sink = acc; // prevent DCE
    double s = secondsBetween(t0, t1);
    Result r;
    r.tree = tree_name; r.op = "PointLookup"; r.dataset = dataset_name;
    r.num_keys = keys.size();
    r.ops_per_second = (s > 0) ? probe.size() / s : 0.0;
    r.tree_height = tree.height();
    r.checksum = acc;
    return r;
}

template <typename Tree>
Result benchRangeScan(const std::string& tree_name, const char* dataset_name,
                      const std::vector<std::string>& keys,
                      const std::vector<uint32_t>& probe,
                      size_t range_count,
                      const Tree& tree) {
    uint64_t acc = 0;
    size_t total_scanned = 0;
    auto t0 = clk::now();
    for (uint32_t idx : probe) {
        auto pairs = tree.rangeScan(keys[idx], range_count);
        for (auto& p : pairs) acc += p.second;
        total_scanned += pairs.size();
    }
    auto t1 = clk::now();
    g_sink = acc;
    double s = secondsBetween(t0, t1);
    Result r;
    r.tree = tree_name; r.op = "RangeScan"; r.dataset = dataset_name;
    r.num_keys = keys.size();
    // ops/sec measured per range-scan call (not per scanned tuple)
    r.ops_per_second = (s > 0) ? probe.size() / s : 0.0;
    r.tree_height = tree.height();
    r.checksum = acc + total_scanned;
    return r;
}

// Row callbacks for the zero-copy scan.  Both read the value and key length.
struct SumRows {
    uint64_t acc = 0;
    void operator()(std::string_view prefix, std::string_view suffix, uint64_t v) {
        acc += v + prefix.size() + suffix.size();
    }
    void operator()(const std::string& key, uint64_t v) { acc += v + key.size(); }
};

template <typename Tree>
Result benchRangeScanView(const std::string& tree_name, const char* dataset_name,
                          const std::vector<std::string>& keys,
                          const std::vector<uint32_t>& probe,
                          size_t range_count,
                          const Tree& tree) {
    SumRows rows;
    auto t0 = clk::now();
    for (uint32_t idx : probe) tree.scan(keys[idx], range_count, rows);
    auto t1 = clk::now();
    g_sink = rows.acc;
    double s = secondsBetween(t0, t1);
    Result r;
    r.tree = tree_name; r.op = "RangeScanView"; r.dataset = dataset_name;
    r.num_keys = keys.size();
    r.ops_per_second = (s > 0) ? probe.size() / s : 0.0;
    r.tree_height = tree.height();
    r.checksum = rows.acc;
    return r;
}

} // namespace

int runBenchmarks(const BenchConfig& cfg) {
    printHeader();

    Dataset datasets[] = {Dataset::Integers, Dataset::URLs, Dataset::Wikipedia};

    struct Pair { Result a, b; };
    std::vector<Pair> all_pairs;

    for (Dataset d : datasets) {
        const char* dname = datasetName(d);
        std::vector<std::string> keys = generateKeys(d, cfg.num_keys, cfg.seed);

        // Pre-randomize a probe order.
        std::mt19937_64 rng(cfg.seed ^ 0x9E3779B97F4A7C15ULL);
        size_t lookups = cfg.lookup_ops ? cfg.lookup_ops : keys.size();
        std::vector<uint32_t> probe(lookups);
        std::uniform_int_distribution<uint32_t> dist(0,
            static_cast<uint32_t>(keys.size() - 1));
        for (auto& p : probe) p = dist(rng);

        // Range probes use a smaller count so total work doesn't explode.
        size_t range_probes = std::min<size_t>(lookups, 10000);
        std::vector<uint32_t> rprobe(range_probes);
        for (auto& p : rprobe) p = dist(rng);

        // -------- AdaptiveBTree --------
        Result a_ins, a_get, a_scan, a_view;
        if (cfg.run_adaptive) {
            AdaptiveBTree at;
            a_ins = benchInsert("AdaptiveBTree", dname, keys, at);
            printRow(a_ins);
            a_get = benchPointLookup("AdaptiveBTree", dname, keys, probe, at);
            printRow(a_get);
            a_scan = benchRangeScan("AdaptiveBTree", dname, keys, rprobe,
                                    cfg.range_count, at);
            printRow(a_scan);
            a_view = benchRangeScanView("AdaptiveBTree", dname, keys, rprobe,
                                        cfg.range_count, at);
            printRow(a_view);
        }

        // -------- BaselineBTree --------
        Result b_ins, b_get, b_scan, b_view;
        if (cfg.run_baseline) {
            BaselineBTree bt;
            b_ins = benchInsert("BaselineBTree", dname, keys, bt);
            printRow(b_ins);
            b_get = benchPointLookup("BaselineBTree", dname, keys, probe, bt);
            printRow(b_get);
            b_scan = benchRangeScan("BaselineBTree", dname, keys, rprobe,
                                    cfg.range_count, bt);
            printRow(b_scan);
            b_view = benchRangeScanView("BaselineBTree", dname, keys, rprobe,
                                        cfg.range_count, bt);
            printRow(b_view);
        }

        if (cfg.run_adaptive && cfg.run_baseline) {
            all_pairs.push_back({a_ins,  b_ins});
            all_pairs.push_back({a_get,  b_get});
            all_pairs.push_back({a_scan, b_scan});
            all_pairs.push_back({a_view, b_view});
        }
    }

    // Speedup summary.
    if (!all_pairs.empty()) {
        std::printf("\n# Speedup summary (Adaptive / Baseline)\n");
        std::printf("Dataset,Operation,Adaptive,Baseline,Speedup\n");
        for (auto& p : all_pairs) {
            double sp = (p.b.ops_per_second > 0)
                ? p.a.ops_per_second / p.b.ops_per_second : 0.0;
            std::printf("%s,%s,%.0f,%.0f,%.2fx\n",
                p.a.dataset.c_str(), p.a.op.c_str(),
                p.a.ops_per_second, p.b.ops_per_second, sp);
        }
        std::fflush(stdout);
    }
    return 0;
}

namespace {

// Bytes currently allocated, or 0 where the allocator cannot say.
size_t heapInUse() {
#if defined(__APPLE__)
    malloc_statistics_t st;
    malloc_zone_statistics(nullptr, &st);
    return st.size_in_use;
#elif defined(ADB_HAVE_MALLINFO2)
    struct mallinfo2 m = mallinfo2();
    return m.uordblks + m.hblkhd;
#else
    return 0;
#endif
}

template <typename Tree>
std::unique_ptr<Tree> buildMeasured(const std::vector<std::string>& keys,
                                    double& megabytes) {
    size_t before = heapInUse();
    auto tree = std::make_unique<Tree>();
    for (size_t i = 0; i < keys.size(); ++i) tree->insert(keys[i], i + 1);
    megabytes = static_cast<double>(heapInUse() - before) / 1e6;
    return tree;
}

} // namespace

int runExplain(const BenchConfig& cfg) {
    std::printf("Dataset,NumKeys,AdaptiveMB,BaselineMB,"
                "AdaptiveHeadCompares,AdaptiveTextCompares,BaselineTextCompares\n");
    for (Dataset d : {Dataset::Integers, Dataset::URLs, Dataset::Wikipedia}) {
        auto keys = generateKeys(d, cfg.num_keys, cfg.seed);
        double a_mb = 0, b_mb = 0;
        auto at = buildMeasured<AdaptiveBTree>(keys, a_mb);
        auto bt = buildMeasured<BaselineBTree>(keys, b_mb);

        std::mt19937_64 rng(cfg.seed);
        std::uniform_int_distribution<size_t> pick(0, keys.size() - 1);
        const size_t lookups = 20000;
        size_t by_head = 0, by_text = 0, base_text = 0;
        for (size_t i = 0; i < lookups; ++i) {
            const std::string& key = keys[pick(rng)];
            for (const auto& step : at->traceLookup(key)) {
                for (const auto& p : step.search.probes) {
                    if (p.read_suffix) ++by_text; else ++by_head;
                }
            }
            ++by_text; // the equality check on the slot it lands on
            base_text += bt->traceLookup(key).string_compares;
        }
        const double n = static_cast<double>(lookups);
        std::printf("%s,%zu,%.1f,%.1f,%.1f,%.1f,%.1f\n", datasetName(d),
                    keys.size(), a_mb, b_mb, by_head / n, by_text / n,
                    base_text / n);
    }
    return 0;
}

} // namespace adb

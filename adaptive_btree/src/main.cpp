// main.cpp -- benchmark entry point.

#include "Benchmark.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static void usage(const char* prog) {
    std::fprintf(stderr,
        "Usage: %s [--num-keys N] [--range-count N] [--lookup-ops N]\n"
        "          [--seed N] [--no-adaptive] [--no-baseline] [--explain]\n"
        "Defaults: num-keys=100000, range-count=100, lookup-ops=num-keys, seed=42\n",
        prog);
}

int main(int argc, char** argv) {
    adb::BenchConfig cfg;
    bool explain = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&](size_t& dst) {
            if (i + 1 >= argc) { usage(argv[0]); std::exit(2); }
            dst = std::strtoull(argv[++i], nullptr, 10);
        };
        auto nextU64 = [&](uint64_t& dst) {
            if (i + 1 >= argc) { usage(argv[0]); std::exit(2); }
            dst = std::strtoull(argv[++i], nullptr, 10);
        };
        if      (a == "--num-keys")    next(cfg.num_keys);
        else if (a == "--range-count") next(cfg.range_count);
        else if (a == "--lookup-ops")  next(cfg.lookup_ops);
        else if (a == "--seed")        nextU64(cfg.seed);
        else if (a == "--no-adaptive") cfg.run_adaptive = false;
        else if (a == "--no-baseline") cfg.run_baseline = false;
        else if (a == "--explain")     explain = true;
        else if (a == "-h" || a == "--help") { usage(argv[0]); return 0; }
        else { usage(argv[0]); return 2; }
    }
    return explain ? adb::runExplain(cfg) : adb::runBenchmarks(cfg);
}

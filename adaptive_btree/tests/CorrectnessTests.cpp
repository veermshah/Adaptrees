// CorrectnessTests.cpp -- assert-based correctness tests.

#include "AdaptiveBTree.h"
#include "BaselineBTree.h"
#include "DatasetGenerator.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace adb;

namespace {

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        std::abort(); \
    } \
} while (0)

void test_empty_lookup() {
    AdaptiveBTree t;
    uint64_t v = 0;
    CHECK(!t.pointLookup("anything", v));
    CHECK(t.size() == 0);
    std::printf("[ok] empty lookup\n");
}

void test_single_insert() {
    AdaptiveBTree t;
    t.insert("hello", 42);
    uint64_t v = 0;
    CHECK(t.pointLookup("hello", v));
    CHECK(v == 42);
    CHECK(!t.pointLookup("world", v));
    CHECK(t.size() == 1);
    std::printf("[ok] single insert\n");
}

void test_duplicate_insert_updates() {
    AdaptiveBTree t;
    t.insert("foo", 1);
    t.insert("foo", 7);
    uint64_t v = 0;
    CHECK(t.pointLookup("foo", v));
    CHECK(v == 7);
    CHECK(t.size() == 1);
    std::printf("[ok] duplicate insert updates value\n");
}

void test_multiple_inserts_sorted() {
    AdaptiveBTree t;
    std::vector<std::string> keys =
        {"banana", "apple", "cherry", "date", "elderberry", "fig"};
    for (size_t i = 0; i < keys.size(); ++i) t.insert(keys[i], i + 1);

    auto pairs = t.rangeScan("", 100);
    CHECK(pairs.size() == keys.size());
    for (size_t i = 1; i < pairs.size(); ++i) {
        CHECK(pairs[i - 1].first < pairs[i].first);
    }
    std::printf("[ok] multiple inserts return sorted scan\n");
}

void test_split_behavior() {
    // Insert enough keys that the leaf must split many times.
    AdaptiveBTree t;
    const size_t N = 5000;
    for (size_t i = 0; i < N; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "k%08zu", i);
        t.insert(buf, i + 1);
    }
    CHECK(t.size() == N);
    CHECK(t.height() >= 2); // must have split at least once

    // Random lookups
    std::mt19937 rng(1);
    std::uniform_int_distribution<size_t> d(0, N - 1);
    // Verify EVERY key is found with the correct value.
    for (size_t idx = 0; idx < N; ++idx) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "k%08zu", idx);
        uint64_t v = 0;
        CHECK(t.pointLookup(buf, v));
        CHECK(v == idx + 1);
    }
    std::printf("[ok] split behavior with %zu keys, height=%zu\n",
                N, t.height());
}

void test_random_against_baseline(Dataset d, size_t n, const char* tag) {
    auto keys = generateKeys(d, n, /*seed=*/123);

    AdaptiveBTree at;
    BaselineBTree bt;

    // Insert in shuffled order to exercise non-monotonic paths.
    std::vector<size_t> order(n);
    for (size_t i = 0; i < n; ++i) order[i] = i;
    std::shuffle(order.begin(), order.end(), std::mt19937(7));
    for (size_t i : order) {
        at.insert(keys[i], i + 1);
        bt.insert(keys[i], i + 1);
    }
    CHECK(at.size() == bt.size());

    // Random point lookups
    std::mt19937 rng(99);
    std::uniform_int_distribution<size_t> dist(0, n - 1);
    for (int i = 0; i < 2000; ++i) {
        size_t idx = dist(rng);
        uint64_t va = 0, vb = 0;
        bool ok_a = at.pointLookup(keys[idx], va);
        bool ok_b = bt.pointLookup(keys[idx], vb);
        CHECK(ok_a == ok_b);
        CHECK(va == vb);
    }

    // Negative lookups
    for (int i = 0; i < 500; ++i) {
        std::string nk = keys[dist(rng)] + "_NOT_PRESENT";
        uint64_t va = 0, vb = 0;
        CHECK(at.pointLookup(nk, va) == bt.pointLookup(nk, vb));
    }

    // Range scans
    for (int i = 0; i < 200; ++i) {
        size_t idx = dist(rng);
        auto ra = at.rangeScan(keys[idx], 100);
        auto rb = bt.rangeScan(keys[idx], 100);
        CHECK(ra.size() == rb.size());
        for (size_t k = 0; k < ra.size(); ++k) {
            CHECK(ra[k].first  == rb[k].first);
            CHECK(ra[k].second == rb[k].second);
        }
        // Confirm sortedness
        for (size_t k = 1; k < ra.size(); ++k) {
            CHECK(ra[k - 1].first < ra[k].first);
        }
    }
    std::printf("[ok] %s: random AdaptiveBTree == BaselineBTree (n=%zu)\n",
                tag, n);
}

void test_ascending_inserts_tail_path() {
    AdaptiveBTree t;
    const size_t N = 20000;
    for (size_t i = 1; i <= N; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%010zu", i);
        t.insert(buf, i);
    }
    CHECK(t.size() == N);
    auto pairs = t.rangeScan("0000000000", 25);
    CHECK(pairs.size() == 25);
    for (size_t i = 0; i < 25; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%010zu", i + 1);
        CHECK(pairs[i].first == buf);
        CHECK(pairs[i].second == i + 1);
    }
    // Every key must still be reachable.  Ascending inserts force prefix
    // relaxation on nearly full leaves, which previously dropped keys.
    for (size_t i = 1; i <= N; ++i) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%010zu", i);
        uint64_t v = 0;
        CHECK(t.pointLookup(buf, v));
        CHECK(v == i);
    }
    CHECK(t.rangeScan("0000000000", N + 10).size() == N);
    std::printf("[ok] ascending inserts (tail-insert path) preserve order\n");
}

void test_baseline_basic() {
    BaselineBTree b;
    uint64_t v;
    CHECK(!b.pointLookup("x", v));
    b.insert("x", 1);
    b.insert("y", 2);
    b.insert("z", 3);
    b.insert("a", 4);
    CHECK(b.pointLookup("x", v) && v == 1);
    CHECK(b.pointLookup("y", v) && v == 2);
    CHECK(b.pointLookup("a", v) && v == 4);
    auto r = b.rangeScan("a", 10);
    CHECK(r.size() == 4);
    CHECK(r[0].first == "a" && r[1].first == "x");
    std::printf("[ok] baseline basic\n");
}

} // namespace

int main() {
    test_empty_lookup();
    test_single_insert();
    test_duplicate_insert_updates();
    test_multiple_inserts_sorted();
    test_split_behavior();
    test_baseline_basic();
    test_ascending_inserts_tail_path();
    test_random_against_baseline(Dataset::Integers,  2000, "Integers");
    test_random_against_baseline(Dataset::URLs,      2000, "URLs");
    test_random_against_baseline(Dataset::Wikipedia, 2000, "Wikipedia");
    std::printf("\nAll correctness tests passed.\n");
    return 0;
}

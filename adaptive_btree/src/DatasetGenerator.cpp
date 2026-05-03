// DatasetGenerator.cpp -- reproducible synthetic key generation.

#include "DatasetGenerator.h"

#include <algorithm>
#include <cstdio>
#include <random>
#include <unordered_set>

namespace adb {

const char* datasetName(Dataset d) {
    switch (d) {
        case Dataset::Integers:  return "Integers";
        case Dataset::URLs:      return "URLs";
        case Dataset::Wikipedia: return "Wikipedia";
    }
    return "?";
}

namespace {

std::string padInt(uint64_t v, int width) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%0*llu", width,
                  static_cast<unsigned long long>(v));
    return std::string(buf);
}

std::string makeUrl(std::mt19937_64& rng) {
    std::uniform_int_distribution<uint64_t> sites(0, 99999);
    std::uniform_int_distribution<uint64_t> paths(0, 99999);
    std::uniform_int_distribution<uint64_t> items(0, 99999);
    char buf[96];
    std::snprintf(buf, sizeof(buf),
        "https://www.site%05llu.com/path/%05llu/item/%05llu",
        static_cast<unsigned long long>(sites(rng)),
        static_cast<unsigned long long>(paths(rng)),
        static_cast<unsigned long long>(items(rng)));
    return std::string(buf);
}

std::string makeWiki(std::mt19937_64& rng) {
    static const char* kArticles[] = {
        "Algorithm", "Database", "Storage", "Index", "Theorem",
        "Compiler", "Network", "Graph", "Quantum", "Linguistics"
    };
    static const char* kCats[] = {
        "Computing", "Science", "History", "Math", "Engineering",
        "Physics", "Biology", "Chemistry", "Geography", "Music"
    };
    static const char* kSubs[] = {
        "Overview", "Variants", "Applications", "Critique", "Origins",
        "Methods", "Examples", "Notation", "Theory", "Survey"
    };
    std::uniform_int_distribution<size_t> aD(0, 9), cD(0, 9), sD(0, 9);
    std::uniform_int_distribution<uint64_t> nD(0, 99999);
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%s_Title_%s_%s_%05llu",
        kArticles[aD(rng)], kCats[cD(rng)], kSubs[sD(rng)],
        static_cast<unsigned long long>(nD(rng)));
    return std::string(buf);
}

} // namespace

std::vector<std::string>
generateKeys(Dataset d, size_t n, uint64_t seed) {
    std::vector<std::string> out;
    out.reserve(n);

    if (d == Dataset::Integers) {
        // Deterministic dense integer strings.  Width chosen so all values
        // lex-sort as expected.
        int width = 10;
        for (size_t i = 0; i < n; ++i) out.push_back(padInt(i + 1, width));
        return out;
    }

    std::mt19937_64 rng(seed);
    std::unordered_set<std::string> seen;
    seen.reserve(n * 2);
    while (out.size() < n) {
        std::string k = (d == Dataset::URLs) ? makeUrl(rng) : makeWiki(rng);
        if (seen.insert(k).second) out.push_back(std::move(k));
    }
    return out;
}

} // namespace adb

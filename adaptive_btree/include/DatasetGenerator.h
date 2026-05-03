// DatasetGenerator.h
// Reproducible synthetic key generators.  All datasets are seeded with a
// fixed seed so that two runs produce identical inputs.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace adb {

enum class Dataset {
    Integers,    // zero-padded integer strings, e.g. "0000000001"
    URLs,        // synthetic URLs
    Wikipedia    // Wikipedia-title-style strings
};

const char* datasetName(Dataset d);

// Returns `n` keys for the chosen dataset, one per element, deterministic
// for a fixed (n, seed).  Keys may include duplicates only for very small
// random spaces; for the workloads here all returned vectors are unique.
std::vector<std::string> generateKeys(Dataset d, size_t n, uint64_t seed = 42);

} // namespace adb

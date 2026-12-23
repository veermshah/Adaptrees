// AdaptiveBTree.h
// B+Tree-style index built on top of SlottedPage.
//
// Implements:
//   * fixed 4 KB slotted pages
//   * static prefix truncation per node
//   * 4-byte key heads + 16-entry head-hint array
//   * iterative descent with a small fixed-capacity path stack
//   * tail-insert fast path for monotonically ascending workloads
//   * leaf sibling pointers for fast range scans
//
// Pages are owned by an in-memory NodeStore that hands out 32-bit page ids,
// mimicking a buffer-pool layout without the disk I/O.  This keeps the
// data structure faithfully "pageable" while avoiding the complexity of an
// actual buffer manager (per the project simplifications noted in the README).

#pragma once

#include "SlottedPage.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace adb {

class AdaptiveBTree {
public:
    AdaptiveBTree();

    // Inserts (key, value).  If the key exists, the value is overwritten.
    // Throws std::length_error, leaving the tree unchanged, if the key is
    // longer than kMaxKeySize.
    void insert(const std::string& key, uint64_t value);

    // Looks up `key`; on success returns true and writes the value.
    bool pointLookup(const std::string& key, uint64_t& value) const;

    // Returns up to `count` (key, value) pairs starting at the smallest key
    // that is >= `start_key`, in ascending key order.
    std::vector<std::pair<std::string, uint64_t>>
    rangeScan(const std::string& start_key, size_t count) const;

    // Like rangeScan, but calls visit(prefix, suffix, value) for each row
    // instead of building a std::string.  The full key is prefix + suffix;
    // both views point into the page and are valid until the next insert.
    // Returns the number of rows visited.
    template <typename Visitor>
    size_t scan(const std::string& start_key, size_t count, Visitor&& visit) const {
        size_t   seen = 0;
        uint32_t leaf_id = descendForLookup(start_key);
        uint16_t pos = page(leaf_id).lowerBound(start_key).first;
        while (leaf_id != kInvalid && seen < count) {
            const SlottedPage& leaf = page(leaf_id);
            const std::string_view prefix = leaf.prefix();
            for (uint16_t i = pos; i < leaf.numSlots() && seen < count; ++i, ++seen) {
                visit(prefix, leaf.suffix(i), leaf.value(i));
            }
            leaf_id = leaf.nextLeaf();
            pos = 0;
        }
        return seen;
    }

    // The pages a lookup visits, root first, with what each search did.
    struct TraceStep {
        uint32_t    page_id;
        SearchTrace search;
    };
    std::vector<TraceStep> traceLookup(const std::string& key) const;

    // Read-only page access, for inspection.
    uint32_t rootId()    const { return root_; }
    size_t   pageCount() const { return pages_.size(); }
    const SlottedPage& pageAt(uint32_t id) const { return *pages_.at(id); }

    size_t height() const;
    size_t size() const { return num_keys_; }

    // Debug helper: dump the whole tree to stdout.
    void debugDump() const;

private:
    // Fixed cap on tree height for the iterative path stack.  4 KB pages
    // with ~30-byte keys hold > 80 entries each -> 16 levels easily covers
    // billions of keys.
    static constexpr size_t kMaxHeight = 16;

    SlottedPage&       page(uint32_t id)       { return *pages_[id]; }
    const SlottedPage& page(uint32_t id) const { return *pages_[id]; }

    uint32_t newPage();

    // Descend from the root to the leaf that should contain `key`, recording
    // the (page_id, slot_index) on the way down.  Returns the leaf id.
    uint32_t descendForInsert(const std::string& key,
                              std::array<uint32_t, kMaxHeight>& path,
                              std::array<uint16_t, kMaxHeight>& path_slot,
                              size_t& path_len) const;

    uint32_t descendForLookup(const std::string& key) const;

    // Insert (sep, child) into internal node `node_id`, splitting if needed.
    // Recursively walks back up the path captured by the leaf insert.
    void insertIntoParent(const std::array<uint32_t, kMaxHeight>& path,
                          const std::array<uint16_t, kMaxHeight>& path_slot,
                          size_t path_len,
                          const std::string& sep,
                          uint32_t left_child,
                          uint32_t right_child);

    // Leaf split helper: split `leaf_id`, return (separator, new_right_id).
    std::pair<std::string, uint32_t> splitLeafPage(uint32_t leaf_id,
                                                   size_t incoming);

    // Replace the root with a new one over `left` and `right`.
    void growRoot(uint32_t left, const std::string& sep, uint32_t right);

    std::vector<std::unique_ptr<SlottedPage>> pages_;
    uint32_t root_;
    size_t   num_keys_;

    // Tail-insert fast path bookkeeping.
    uint32_t    last_inserted_leaf_;
    std::string last_inserted_key_;
    bool        have_last_;
};

} // namespace adb

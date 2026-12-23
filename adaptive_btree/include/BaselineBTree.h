// BaselineBTree.h
// Simple textbook B+Tree used as a correctness oracle and a baseline for
// performance comparisons.  Uses heap-allocated std::string keys, plain
// std::vector storage per node, and ordinary binary search.  No prefix
// truncation, no head hints, no slotted page layout.

#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace adb {

class BaselineBTree {
public:
    explicit BaselineBTree(size_t fanout = 64);

    void insert(const std::string& key, uint64_t value);
    bool pointLookup(const std::string& key, uint64_t& value) const;
    std::vector<std::pair<std::string, uint64_t>>
    rangeScan(const std::string& start_key, size_t count) const;

    // Calls visit(key, value) for each row without copying the key.
    template <typename Visitor>
    size_t scan(const std::string& start_key, size_t count, Visitor&& visit) const {
        size_t seen = 0;
        const Node* leaf = findLeaf(start_key);
        size_t i = static_cast<size_t>(
            std::lower_bound(leaf->keys.begin(), leaf->keys.end(), start_key) -
            leaf->keys.begin());
        while (leaf && seen < count) {
            for (; i < leaf->keys.size() && seen < count; ++i, ++seen) {
                visit(leaf->keys[i], leaf->values[i]);
            }
            leaf = leaf->next;
            i = 0;
        }
        return seen;
    }

    // Runs a lookup and counts its work: every comparison reads key text.
    struct TraceCounts {
        size_t nodes = 0;
        size_t string_compares = 0;
        bool   found = false;
    };
    TraceCounts traceLookup(const std::string& key) const;

    // All keys of the leaf that would hold `key`.
    std::vector<std::string> leafKeys(const std::string& key) const {
        return findLeaf(key)->keys;
    }

    size_t height() const;
    size_t size() const { return num_keys_; }

private:
    struct Node {
        bool                    is_leaf = true;
        std::vector<std::string> keys;       // sorted
        // Leaf payload:
        std::vector<uint64_t>     values;
        Node*                     next = nullptr;
        // Internal payload: children.size() == keys.size() + 1
        std::vector<std::unique_ptr<Node>> children;
    };

    Node* findLeaf(const std::string& key) const;

    // Returns (separator, new_right_node) if the insert caused a split
    // that needs to bubble up; the returned node ownership transfers
    // to the caller (the parent).
    struct SplitResult {
        bool                  did_split = false;
        std::string           sep;
        std::unique_ptr<Node> right;
    };

    SplitResult insertRec(Node* node, const std::string& key, uint64_t value);

    std::unique_ptr<Node> root_;
    size_t fanout_;   // max keys per node
    size_t num_keys_;
};

} // namespace adb

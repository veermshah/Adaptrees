// BaselineBTree.h
// Simple textbook B+Tree used as a correctness oracle and a baseline for
// performance comparisons.  Uses heap-allocated std::string keys, plain
// std::vector storage per node, and ordinary binary search.  No prefix
// truncation, no head hints, no slotted page layout.

#pragma once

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

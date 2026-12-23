// BaselineBTree.cpp -- straightforward textbook B+Tree.

#include "BaselineBTree.h"

#include <algorithm>
#include <cassert>

namespace adb {

BaselineBTree::BaselineBTree(size_t fanout)
    : root_(std::make_unique<Node>()), fanout_(fanout), num_keys_(0) {
    root_->is_leaf = true;
}

size_t BaselineBTree::height() const {
    size_t h = 0;
    const Node* n = root_.get();
    while (n && !n->is_leaf) {
        ++h;
        n = n->children.empty() ? nullptr : n->children.front().get();
    }
    return h + 1; // include the leaf level
}

BaselineBTree::Node* BaselineBTree::findLeaf(const std::string& key) const {
    Node* n = root_.get();
    while (!n->is_leaf) {
        // First child whose separator is > key  -> we descend into the child
        // immediately to the left of that separator.  Equivalently, the
        // last child with separator <= key (i.e. upper_bound).
        auto it = std::upper_bound(n->keys.begin(), n->keys.end(), key);
        size_t idx = static_cast<size_t>(it - n->keys.begin());
        n = n->children[idx].get();
    }
    return n;
}

bool BaselineBTree::pointLookup(const std::string& key, uint64_t& value) const {
    Node* leaf = findLeaf(key);
    auto it = std::lower_bound(leaf->keys.begin(), leaf->keys.end(), key);
    if (it == leaf->keys.end() || *it != key) return false;
    value = leaf->values[static_cast<size_t>(it - leaf->keys.begin())];
    return true;
}

BaselineBTree::TraceCounts BaselineBTree::traceLookup(const std::string& key) const {
    TraceCounts c;
    auto less = [&c](const std::string& a, const std::string& b) {
        ++c.string_compares;
        return a < b;
    };
    const Node* n = root_.get();
    ++c.nodes;
    while (!n->is_leaf) {
        auto it = std::upper_bound(n->keys.begin(), n->keys.end(), key, less);
        n = n->children[static_cast<size_t>(it - n->keys.begin())].get();
        ++c.nodes;
    }
    auto it = std::lower_bound(n->keys.begin(), n->keys.end(), key, less);
    if (it != n->keys.end()) {
        ++c.string_compares; // the final equality check
        c.found = (*it == key);
    }
    return c;
}

std::vector<std::pair<std::string, uint64_t>>
BaselineBTree::rangeScan(const std::string& start_key, size_t count) const {
    std::vector<std::pair<std::string, uint64_t>> out;
    if (count == 0) return out;
    out.reserve(count);
    Node* leaf = findLeaf(start_key);
    auto it = std::lower_bound(leaf->keys.begin(), leaf->keys.end(), start_key);
    size_t i = static_cast<size_t>(it - leaf->keys.begin());
    while (leaf && out.size() < count) {
        for (; i < leaf->keys.size() && out.size() < count; ++i) {
            out.emplace_back(leaf->keys[i], leaf->values[i]);
        }
        leaf = leaf->next;
        i = 0;
    }
    return out;
}

BaselineBTree::SplitResult
BaselineBTree::insertRec(Node* node, const std::string& key, uint64_t value) {
    SplitResult result;

    if (node->is_leaf) {
        auto it = std::lower_bound(node->keys.begin(), node->keys.end(), key);
        size_t idx = static_cast<size_t>(it - node->keys.begin());
        if (it != node->keys.end() && *it == key) {
            node->values[idx] = value; // update
            return result;
        }
        node->keys.insert(it, key);
        node->values.insert(node->values.begin() + idx, value);
        ++num_keys_;
        if (node->keys.size() <= fanout_) return result;

        // Split leaf in half.
        size_t mid = node->keys.size() / 2;
        auto right = std::make_unique<Node>();
        right->is_leaf = true;
        right->keys.assign(node->keys.begin() + mid, node->keys.end());
        right->values.assign(node->values.begin() + mid, node->values.end());
        node->keys.resize(mid);
        node->values.resize(mid);
        right->next = node->next;
        node->next  = right.get();
        result.did_split = true;
        result.sep   = right->keys.front();
        result.right = std::move(right);
        return result;
    }

    // Internal node.
    auto it = std::upper_bound(node->keys.begin(), node->keys.end(), key);
    size_t idx = static_cast<size_t>(it - node->keys.begin());
    auto child_split = insertRec(node->children[idx].get(), key, value);
    if (!child_split.did_split) return result;

    node->keys.insert(node->keys.begin() + idx, child_split.sep);
    node->children.insert(node->children.begin() + idx + 1, std::move(child_split.right));
    if (node->keys.size() <= fanout_) return result;

    // Split internal node.
    size_t mid = node->keys.size() / 2;
    auto right = std::make_unique<Node>();
    right->is_leaf = false;
    // The mid key is promoted; right inherits keys [mid+1, end) and
    // children [mid+1, end).
    result.did_split = true;
    result.sep   = node->keys[mid];
    right->keys.assign(node->keys.begin() + mid + 1, node->keys.end());
    right->children.reserve(node->children.size() - mid - 1);
    for (size_t j = mid + 1; j < node->children.size(); ++j) {
        right->children.push_back(std::move(node->children[j]));
    }
    node->keys.resize(mid);
    node->children.resize(mid + 1);
    result.right = std::move(right);
    return result;
}

void BaselineBTree::insert(const std::string& key, uint64_t value) {
    auto split = insertRec(root_.get(), key, value);
    if (!split.did_split) return;
    auto new_root = std::make_unique<Node>();
    new_root->is_leaf = false;
    new_root->keys.push_back(split.sep);
    new_root->children.push_back(std::move(root_));
    new_root->children.push_back(std::move(split.right));
    root_ = std::move(new_root);
}

} // namespace adb

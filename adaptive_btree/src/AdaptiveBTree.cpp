// AdaptiveBTree.cpp -- iterative B+Tree on top of SlottedPage.

#include "AdaptiveBTree.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <stdexcept>

namespace adb {

AdaptiveBTree::AdaptiveBTree()
    : root_(0), num_keys_(0),
      last_inserted_leaf_(kInvalid), have_last_(false) {
    // Allocate the initial root as an empty leaf.
    pages_.push_back(std::make_unique<SlottedPage>());
    pages_.back()->initLeaf(0);
    root_ = 0;
}

uint32_t AdaptiveBTree::newPage() {
    uint32_t id = static_cast<uint32_t>(pages_.size());
    pages_.push_back(std::make_unique<SlottedPage>());
    return id;
}

void AdaptiveBTree::debugDump() const {
    std::vector<uint32_t> q = {root_};
    while (!q.empty()) {
        std::vector<uint32_t> nq;
        for (uint32_t id : q) {
            const SlottedPage& p = page(id);
            std::string pfx(p.prefix());
            std::printf("page %u %s level=%u num=%u prefix=\"%s\" next=%u lc=%u\n",
                id, p.isLeaf()?"LEAF":"INTERNAL", p.level(), p.numSlots(),
                pfx.c_str(), p.nextLeaf(), p.leftmostChild());
            for (uint16_t i = 0; i < p.numSlots(); ++i) {
                std::string k = p.fullKey(i);
                if (p.isLeaf()) {
                    std::printf("   slot[%u] key=%s val=%llu head=%08x\n",
                        i, k.c_str(), (unsigned long long)p.value(i), p.slotHead(i));
                } else {
                    std::printf("   slot[%u] sep=%s child=%u head=%08x\n",
                        i, k.c_str(), p.child(i), p.slotHead(i));
                    nq.push_back(p.child(i));
                }
            }
            if (!p.isLeaf() && p.leftmostChild() != kInvalid) {
                nq.insert(nq.begin(), p.leftmostChild());
            }
        }
        q = nq;
    }
}

size_t AdaptiveBTree::height() const {
    // Height = root.level + 1 (leaves are level 0).
    return static_cast<size_t>(page(root_).level()) + 1;
}

// ---------------------------------------------------------------------------
// Descent helpers
// ---------------------------------------------------------------------------

uint32_t AdaptiveBTree::descendForLookup(const std::string& key) const {
    uint32_t cur = root_;
    while (!page(cur).isLeaf()) {
        const SlottedPage& p = page(cur);
        auto lb = p.lowerBound(key);
        uint16_t pos = lb.first;
        bool exact = lb.second;
        uint32_t next;
        if (exact) {
            // Separator equals key; convention puts equal keys in the right
            // subtree, so take this slot's child.
            next = p.child(pos);
        } else if (pos == 0) {
            next = p.leftmostChild();
        } else {
            next = p.child(static_cast<uint16_t>(pos - 1));
        }
        cur = next;
    }
    return cur;
}

uint32_t AdaptiveBTree::descendForInsert(
    const std::string& key,
    std::array<uint32_t, kMaxHeight>& path,
    std::array<uint16_t, kMaxHeight>& path_slot,
    size_t& path_len) const {
    path_len = 0;
    uint32_t cur = root_;
    while (!page(cur).isLeaf()) {
        const SlottedPage& p = page(cur);
        auto lb = p.lowerBound(key);
        uint16_t pos = lb.first;
        bool exact = lb.second;
        uint16_t taken_slot;
        uint32_t next;
        if (exact) {
            taken_slot = pos;
            next = p.child(pos);
        } else if (pos == 0) {
            taken_slot = 0;            // 0 = "leftmost child"
            next = p.leftmostChild();
        } else {
            taken_slot = pos;          // remember where the new sep goes
            next = p.child(static_cast<uint16_t>(pos - 1));
        }
        if (path_len >= kMaxHeight) {
            throw std::runtime_error("AdaptiveBTree: path stack overflow");
        }
        path[path_len]      = cur;
        path_slot[path_len] = taken_slot;
        ++path_len;
        cur = next;
    }
    return cur;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

bool AdaptiveBTree::pointLookup(const std::string& key, uint64_t& value) const {
    uint32_t leaf_id = descendForLookup(key);
    const SlottedPage& leaf = page(leaf_id);
    auto lb = leaf.lowerBound(key);
    if (!lb.second) return false;
    value = leaf.value(lb.first);
    return true;
}

std::vector<AdaptiveBTree::TraceStep>
AdaptiveBTree::traceLookup(const std::string& key) const {
    std::vector<TraceStep> steps;
    uint32_t cur = root_;
    for (;;) {
        const SlottedPage& p = page(cur);
        TraceStep step{cur, {}};
        auto lb = p.lowerBound(key, step.search);
        steps.push_back(std::move(step));
        if (p.isLeaf()) return steps;
        if (lb.second)          cur = p.child(lb.first);
        else if (lb.first == 0) cur = p.leftmostChild();
        else                    cur = p.child(static_cast<uint16_t>(lb.first - 1));
    }
}

std::vector<std::pair<std::string, uint64_t>>
AdaptiveBTree::rangeScan(const std::string& start_key, size_t count) const {
    std::vector<std::pair<std::string, uint64_t>> out;
    if (count == 0) return out;
    out.reserve(count);

    uint32_t leaf_id = descendForLookup(start_key);
    uint16_t pos = page(leaf_id).lowerBound(start_key).first;
    while (leaf_id != kInvalid && out.size() < count) {
        const SlottedPage& leaf = page(leaf_id);
        for (uint16_t i = pos; i < leaf.numSlots() && out.size() < count; ++i) {
            out.emplace_back(leaf.fullKey(i), leaf.value(i));
        }
        leaf_id = leaf.nextLeaf();
        pos = 0;
    }
    return out;
}

void AdaptiveBTree::insert(const std::string& key, uint64_t value) {
    if (key.size() > kMaxKeySize) {
        // Checked before anything changes, so the tree stays intact.
        throw std::length_error("AdaptiveBTree: key longer than kMaxKeySize");
    }

    // ---- Tail-insert fast path ----------------------------------------------
    // Only fires when:
    //   * we have a remembered last-inserted leaf
    //   * the new key strictly exceeds the previous one (monotonic ascending)
    //   * that leaf is the rightmost leaf (no successor), so the new key
    //     cannot belong to a different subtree
    //   * the leaf has room AND the key shares the leaf's static prefix
    if (have_last_ && key > last_inserted_key_) {
        SlottedPage& leaf = page(last_inserted_leaf_);
        if (leaf.isLeaf() && leaf.nextLeaf() == kInvalid) {
            auto p = leaf.prefix();
            if (key.size() >= p.size() &&
                std::memcmp(key.data(), p.data(), p.size()) == 0) {
                bool updated = false;
                if (leaf.insertLeaf(key, value, &updated)) {
                    if (!updated) num_keys_++;
                    last_inserted_key_ = key;
                    return;
                }
                // Fell through: leaf full; fall back to the slow path.
            }
        }
    }

    // ---- Slow path: iterative descent --------------------------------------
    std::array<uint32_t, kMaxHeight> path;
    std::array<uint16_t, kMaxHeight> path_slot;
    size_t path_len = 0;

    uint32_t leaf_id = descendForInsert(key, path, path_slot, path_len);
    SlottedPage& leaf = page(leaf_id);

    // Possibly relax the leaf's prefix so the key can be inserted.
    {
        auto p = leaf.prefix();
        if (key.size() < p.size() ||
            std::memcmp(key.data(), p.data(), p.size()) != 0) {
            size_t cp = std::min(p.size(), key.size());
            size_t i = 0;
            while (i < cp && p[i] == key[i]) ++i;
            std::string new_prefix(p.substr(0, i));
            // relaxPrefixTo may fail if rewriting overflows the page; in that
            // case we treat it as "no space" and fall through to split.
            if (!leaf.relaxPrefixTo(new_prefix)) {
                // Force a split path by trying insert (which will fail)
                // followed by split & retry below.
            }
        }
    }

    bool updated = false;
    if (leaf.insertLeaf(key, value, &updated)) {
        if (!updated) num_keys_++;
        have_last_ = true;
        last_inserted_leaf_ = leaf_id;
        last_inserted_key_  = key;
        return;
    }

    // Leaf is full, and the key does not share its prefix.  Shortening the
    // prefix would give every suffix those bytes back, which even half a page
    // may not have room for.  Such a key sorts before or after everything in
    // the leaf, so it can simply start a page of its own.
    if (!leaf.sharesPrefix(key) && !leaf.halfFitsAfterRelax(key)) {
        uint32_t right_id = newPage();
        const bool below = key < leaf.fullKey(0);
        std::string sep;
        if (below) {
            sep = shortestSeparator(key, leaf.fullKey(0));
            page(right_id) = leaf;               // keeps the sibling pointer
            leaf.initLeaf(leaf.level());
        } else {
            sep = shortestSeparator(
                leaf.fullKey(static_cast<uint16_t>(leaf.numSlots() - 1)), key);
            page(right_id).initLeaf(leaf.level());
            page(right_id).setNextLeaf(leaf.nextLeaf());
        }
        leaf.setNextLeaf(right_id);
        last_inserted_leaf_ = below ? leaf_id : right_id;
        page(last_inserted_leaf_).insertLeaf(key, value);
        last_inserted_key_ = key;
        have_last_ = true;
        num_keys_++;
        insertIntoParent(path, path_slot, path_len, sep, leaf_id, right_id);
        return;
    }

    // Leaf is full -> split.
    auto split_pair = splitLeafPage(leaf_id, kSlotSize + key.size());
    const std::string& sep = split_pair.first;
    uint32_t right_id      = split_pair.second;
    page(leaf_id).setNextLeaf(right_id); // patch sibling pointer

    // Now retry the insert into the appropriate half.
    SlottedPage& left_after  = page(leaf_id);
    SlottedPage& right_after = page(right_id);

    SlottedPage* target = (key < sep) ? &left_after : &right_after;

    // Relax prefix on the target if necessary.
    {
        auto p = target->prefix();
        if (key.size() < p.size() ||
            std::memcmp(key.data(), p.data(), p.size()) != 0) {
            size_t cp = std::min(p.size(), key.size());
            size_t i = 0;
            while (i < cp && p[i] == key[i]) ++i;
            std::string new_prefix(p.substr(0, i));
            target->relaxPrefixTo(new_prefix);
        }
    }
    bool ok = target->insertLeaf(key, value, &updated);
    if (!ok) {
        // Unreachable while kMaxKeySize holds; throw rather than corrupt.
        throw std::runtime_error("AdaptiveBTree: insert failed after split");
    }
    if (!updated) num_keys_++;

    have_last_ = true;
    last_inserted_leaf_ = (target == &right_after) ? right_id : leaf_id;
    last_inserted_key_  = key;

    // Walk back up: insert (sep, right_id) into the parent.
    insertIntoParent(path, path_slot, path_len, sep, leaf_id, right_id);
}

// ---------------------------------------------------------------------------
// Split helpers
// ---------------------------------------------------------------------------

std::pair<std::string, uint32_t> AdaptiveBTree::splitLeafPage(uint32_t leaf_id,
                                                             size_t incoming) {
    uint32_t right_id = newPage();
    page(right_id).initLeaf(page(leaf_id).level());
    std::string sep = page(leaf_id).splitLeaf(page(right_id), incoming);
    return {std::move(sep), right_id};
}

void AdaptiveBTree::growRoot(uint32_t left, const std::string& sep,
                             uint32_t right) {
    uint32_t new_root = newPage();
    page(new_root).initInternal(static_cast<uint8_t>(page(left).level() + 1));
    page(new_root).setLeftmostChild(left);
    bool ok = page(new_root).insertInternal(sep, right);
    (void)ok; assert(ok);
    root_ = new_root;
}

void AdaptiveBTree::insertIntoParent(
    const std::array<uint32_t, kMaxHeight>& path,
    const std::array<uint16_t, kMaxHeight>& /*path_slot*/,
    size_t path_len,
    const std::string& sep_in,
    uint32_t left_child,
    uint32_t right_child) {
    std::string sep = sep_in;
    uint32_t left  = left_child;
    uint32_t right = right_child;

    // If the split happened at the root, grow a new root.
    if (path_len == 0) {
        growRoot(left, sep, right);
        return;
    }

    // Walk path bottom-up, inserting (sep, right) and splitting as needed.
    for (int level = static_cast<int>(path_len) - 1; level >= 0; --level) {
        uint32_t parent_id = path[level];
        SlottedPage& parent = page(parent_id);

        // Relax the parent's prefix if needed for the new separator.
        {
            auto p = parent.prefix();
            if (sep.size() < p.size() ||
                std::memcmp(sep.data(), p.data(), p.size()) != 0) {
                size_t cp = std::min(p.size(), sep.size());
                size_t i = 0;
                while (i < cp && p[i] == sep[i]) ++i;
                std::string new_prefix(p.substr(0, i));
                parent.relaxPrefixTo(new_prefix);
            }
        }

        if (parent.insertInternal(sep, right)) {
            return; // done, no further split
        }

        // Parent full -> split internal.
        uint32_t new_right = newPage();
        page(new_right).initInternal(parent.level());

        if (!parent.sharesPrefix(sep) && !parent.halfFitsAfterRelax(sep)) {
            // Same case as in insert(): `sep` sorts outside this whole node.
            // Promote it as is and leave `left` and `right` on either side.
            if (sep < parent.fullKey(0)) {
                page(new_right) = parent;
                parent.initInternal(parent.level());
                parent.setLeftmostChild(left);
            }
            page(new_right).setLeftmostChild(right);
            left  = parent_id;
            right = new_right;
            if (level == 0) growRoot(left, sep, right);
            continue;
        }

        uint32_t promoted_child = kInvalid;
        std::string promoted = parent.splitInternal(
            page(new_right), promoted_child, kSlotSize + sep.size());

        // Decide where the new (sep, right) belongs.
        SlottedPage& left_after  = page(parent_id);
        SlottedPage& right_after = page(new_right);
        SlottedPage* target = (sep < promoted) ? &left_after : &right_after;

        // Relax target prefix as needed.
        {
            auto p = target->prefix();
            if (sep.size() < p.size() ||
                std::memcmp(sep.data(), p.data(), p.size()) != 0) {
                size_t cp = std::min(p.size(), sep.size());
                size_t i = 0;
                while (i < cp && p[i] == sep[i]) ++i;
                std::string new_prefix(p.substr(0, i));
                target->relaxPrefixTo(new_prefix);
            }
        }
        bool ok = target->insertInternal(sep, right);
        if (!ok) {
            throw std::runtime_error("AdaptiveBTree: internal insert failed after split");
        }

        // Continue bubbling up.
        sep   = promoted;
        left  = parent_id;
        right = new_right;

        if (level == 0) {
            growRoot(left, sep, right);
            return;
        }
    }
}

} // namespace adb

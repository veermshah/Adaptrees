// SlottedPage.h
// Fixed 4 KB slotted page layout for the Adaptive B-Tree.
//
// Layout (all little-endian, in-buffer):
//   [PageHeader]          fixed-size header
//   [prefix bytes ...]    static prefix bytes (up to kMaxPrefix)
//   [Slot 0][Slot 1]...   slot directory grows toward higher addresses
//                         ... free space ...
//   [variable suffix payloads grows toward lower addresses]
//
// A slot is 16 bytes for both leaves and internal nodes.  In a leaf slot,
// the payload field holds the user value (uint64).  In an internal slot,
// the payload holds the right-child page index (uint32) plus padding.
//
// Each slot stores a 4-byte "head" computed from the suffix (after stripping
// the node-level prefix).  Comparing heads first lets us avoid most full
// string comparisons during search.
//
// kHintCount = 16 evenly-sampled head hints are kept in the header so that
// binary search inside a node can be narrowed quickly using only the hints.

#pragma once

#include "Compat.h"

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace adb {

constexpr size_t kPageSize    = 4096;
constexpr size_t kHintCount   = 16;
constexpr size_t kMaxPrefix   = 256;          // hard cap on stored prefix length
constexpr uint32_t kInvalid   = 0xFFFFFFFFu;  // "no page" sentinel

#pragma pack(push, 1)
struct PageHeader {
    uint8_t  is_leaf;          // 1 if leaf, 0 if internal
    uint8_t  level;            // 0 for leaves, increases toward the root
    uint16_t num_slots;        // number of slots currently in use
    uint16_t slot_end;         // byte offset just past the last slot
    uint16_t payload_start;    // byte offset of the lowest payload byte
    uint16_t prefix_len;       // length of the stored node-level prefix
    uint32_t next_leaf;        // sibling pointer for leaves (kInvalid otherwise)
    uint32_t leftmost_child;   // leftmost child for internal nodes
    uint32_t hints[kHintCount];// sampled head hints across the slot directory
};
#pragma pack(pop)

constexpr size_t kHeaderSize = sizeof(PageHeader);
constexpr size_t kSlotSize   = 16;
constexpr size_t kSlotsStart = kHeaderSize + kMaxPrefix;

// Bytes a page has for slots and suffixes, and the longest key it accepts.
// Capping an entry at a third of a page guarantees that a split always leaves
// room for the key that caused it.
constexpr size_t kPageCapacity = kPageSize - kSlotsStart;
constexpr size_t kMaxKeySize   = kPageCapacity / 3 - kSlotSize;

#pragma pack(push, 1)
struct Slot {
    uint16_t offset;   // suffix offset within the page buffer
    uint16_t len;      // suffix length in bytes
    uint32_t head;     // 4-byte head of the suffix (big-endian load)
    uint64_t payload;  // leaf: user value; internal: child index in low 32 bits
};
#pragma pack(pop)

static_assert(sizeof(Slot) == kSlotSize, "Slot must be 16 bytes");

// Compute a 4-byte head from a suffix.  Bytes are loaded big-endian and
// missing bytes are zero so that head ordering matches lexicographic order
// for keys with at least four suffix bytes; for shorter keys we fall back
// to a full string compare.
uint32_t makeHead(std::string_view suffix);

// What one in-node search did.  Filled only by the traced lowerBound overload,
// which the demo and the tests use; normal lookups record nothing.
struct SearchTrace {
    struct Probe {
        uint16_t slot;
        int      cmp;          // sign of (slot key - search key)
        bool     read_suffix;  // heads tied, so the key bytes were compared
        uint16_t bytes;        // suffix bytes available to that comparison
    };
    bool     prefix_miss = false;  // settled by the node prefix alone
    uint16_t window_lo   = 0;      // slot range left after the hints
    uint16_t window_hi   = 0;
    uint16_t pos         = 0;
    bool     exact       = false;
    std::vector<Probe> probes;
};

class SlottedPage {
public:
    SlottedPage();

    void initLeaf(uint8_t level = 0);
    void initInternal(uint8_t level);

    bool     isLeaf()       const { return header().is_leaf != 0; }
    uint8_t  level()        const { return header().level; }
    uint16_t numSlots()     const { return header().num_slots; }
    uint32_t nextLeaf()     const { return header().next_leaf; }
    uint32_t leftmostChild()const { return header().leftmost_child; }

    void setNextLeaf(uint32_t idx)      { header().next_leaf = idx; }
    void setLeftmostChild(uint32_t idx) { header().leftmost_child = idx; }

    std::string_view prefix() const;
    void setPrefix(std::string_view p);

    // Slot accessors.  fullKey = prefix + suffix.
    std::string_view suffix(uint16_t i) const;
    std::string      fullKey(uint16_t i) const;
    uint32_t         slotHead(uint16_t i) const;
    uint64_t         value(uint16_t i)  const; // leaf
    uint32_t         child(uint16_t i)  const; // internal (right child of slot)

    // Free space available for one new slot + its payload (after compaction).
    uint16_t freeSpace() const;

    // Lower bound: returns (index, exact_match) where index is the smallest
    // slot whose full key is >= search_key.  The full search key (NOT yet
    // prefix-stripped) is passed in.
    std::pair<uint16_t, bool> lowerBound(std::string_view search_key) const;
    std::pair<uint16_t, bool> lowerBound(std::string_view search_key,
                                         SearchTrace& trace) const;

    // True if `key` starts with this node's prefix.
    bool sharesPrefix(std::string_view key) const;

    // For a full page and a `key` outside its prefix: would the half that
    // receives `key` still fit once its prefix is shortened?  If not, the key
    // needs a page of its own.
    bool halfFitsAfterRelax(std::string_view key) const;

    // Insert (key, value) into a leaf.  Returns false if it does not fit.
    // If the key already exists, updates the value in place and returns true.
    bool insertLeaf(std::string_view key, uint64_t value, bool* updated_out = nullptr);

    // Insert (separator, child) into an internal node.  Returns false if
    // it does not fit.
    bool insertInternal(std::string_view sep, uint32_t child);

    // Split this node into two roughly equal halves.  The upper half is
    // moved into `right` (which is initialized here with the same kind/level)
    // and the separator key (the first key of the right half for leaves,
    // the promoted key for internals) is returned.  For internals,
    // `promoted_child_out` receives the child index that should become the
    // new right node's leftmost child (and is removed from this page).
    // `incoming` is the size of the entry that will be inserted next.
    std::string splitLeaf(SlottedPage& right, size_t incoming);
    std::string splitInternal(SlottedPage& right, uint32_t& promoted_child_out,
                              size_t incoming);

    // True if `key` strictly exceeds the largest key in this leaf.
    bool keyGreaterThanLast(std::string_view key) const;

    // Recompute the static prefix from the current keys and rewrite suffixes
    // accordingly.  Caller is responsible for ensuring this fits.
    void recomputePrefixAndCompact();

    // Force the node-level prefix to `new_prefix`, which MUST itself be a
    // prefix of the current stored prefix.  All suffixes are extended at the
    // front by the freshly exposed bytes.  Used to shorten a page's prefix
    // so that a new key (which does not share the current prefix) can be
    // inserted.  Returns false if the rewritten payloads no longer fit.
    bool relaxPrefixTo(std::string_view new_prefix);

    // Recompute the kHintCount sampled hints based on current slots.
    void rebuildHints();

    // Raw buffer access for low-level debugging only.
    const uint8_t* raw() const { return buf_; }

private:
    PageHeader&        header()       { return *reinterpret_cast<PageHeader*>(buf_); }
    const PageHeader&  header() const { return *reinterpret_cast<const PageHeader*>(buf_); }

    Slot*       slots()       { return reinterpret_cast<Slot*>(buf_ + kSlotsStart); }
    const Slot* slots() const { return reinterpret_cast<const Slot*>(buf_ + kSlotsStart); }

    template <typename Trace>
    std::pair<uint16_t, bool> search(std::string_view search_key,
                                     Trace& trace) const;

    // Slot index at which to split so that either side can take `incoming`.
    uint16_t splitPoint(size_t incoming) const;

    // Slot + suffix bytes used by slots [from, to).
    size_t bytesInRange(uint16_t from, uint16_t to) const;

    // Compact payloads to the back of the buffer to reclaim fragmentation.
    void compact();

    // Append a payload of `len` bytes copied from `src`.  Updates payload_start.
    // Returns the offset of the new payload.
    uint16_t writePayload(const uint8_t* src, uint16_t len);

    uint8_t buf_[kPageSize];
};

// Length of the longest common prefix of `a` and `b`.
size_t commonPrefixLen(std::string_view a, std::string_view b);

// Shortest separator that is > `left_last` and <= `right_first`, suitable for
// promotion into an internal node.  Returns `right_first` itself if no
// shortening is possible.
std::string shortestSeparator(std::string_view left_last,
                              std::string_view right_first);

} // namespace adb

// SlottedPage.cpp -- implementation of the 4 KB slotted page.

#include "SlottedPage.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <vector>

namespace adb {

uint32_t makeHead(std::string_view s) {
    // Big-endian load of up to 4 bytes; missing bytes are zero so that ordering
    // of heads matches the lexicographic order of (zero-padded) suffixes.
    uint32_t h = 0;
    size_t n = std::min<size_t>(4, s.size());
    if (n == 0) return 0; // shifting a uint32_t by 32 is undefined
    for (size_t i = 0; i < n; ++i) {
        h = (h << 8) | static_cast<uint8_t>(s[i]);
    }
    h <<= (4 - n) * 8;
    return h;
}

size_t commonPrefixLen(std::string_view a, std::string_view b) {
    size_t n = std::min(a.size(), b.size());
    size_t i = 0;
    while (i < n && a[i] == b[i]) ++i;
    return i;
}

std::string shortestSeparator(std::string_view left_last,
                              std::string_view right_first) {
    // Find the first byte where they differ; cut right_first there + 1.
    size_t cp = commonPrefixLen(left_last, right_first);
    if (cp + 1 < right_first.size()) {
        return std::string(right_first.substr(0, cp + 1));
    }
    // right_first is a strict extension of left_last (or equal): nothing to
    // shorten safely.
    return std::string(right_first);
}

SlottedPage::SlottedPage() {
    std::memset(buf_, 0, kPageSize);
}

void SlottedPage::initLeaf(uint8_t lvl) {
    std::memset(buf_, 0, kPageSize);
    auto& h = header();
    h.is_leaf = 1;
    h.level = lvl;
    h.num_slots = 0;
    h.slot_end = static_cast<uint16_t>(kSlotsStart);
    h.payload_start = static_cast<uint16_t>(kPageSize);
    h.prefix_len = 0;
    h.next_leaf = kInvalid;
    h.leftmost_child = kInvalid;
}

void SlottedPage::initInternal(uint8_t lvl) {
    std::memset(buf_, 0, kPageSize);
    auto& h = header();
    h.is_leaf = 0;
    h.level = lvl;
    h.num_slots = 0;
    h.slot_end = static_cast<uint16_t>(kSlotsStart);
    h.payload_start = static_cast<uint16_t>(kPageSize);
    h.prefix_len = 0;
    h.next_leaf = kInvalid;
    h.leftmost_child = kInvalid;
}

std::string_view SlottedPage::prefix() const {
    return {reinterpret_cast<const char*>(buf_ + kHeaderSize), header().prefix_len};
}

void SlottedPage::setPrefix(std::string_view p) {
    assert(p.size() <= kMaxPrefix);
    header().prefix_len = static_cast<uint16_t>(p.size());
    if (!p.empty()) std::memcpy(buf_ + kHeaderSize, p.data(), p.size());
}

std::string_view SlottedPage::suffix(uint16_t i) const {
    const Slot& s = slots()[i];
    return {reinterpret_cast<const char*>(buf_ + s.offset), s.len};
}

std::string SlottedPage::fullKey(uint16_t i) const {
    auto p = prefix();
    auto s = suffix(i);
    std::string out;
    out.reserve(p.size() + s.size());
    out.append(p.data(), p.size());
    out.append(s.data(), s.size());
    return out;
}

uint32_t SlottedPage::slotHead(uint16_t i) const { return slots()[i].head; }

uint64_t SlottedPage::value(uint16_t i) const { return slots()[i].payload; }

uint32_t SlottedPage::child(uint16_t i) const {
    return static_cast<uint32_t>(slots()[i].payload & 0xFFFFFFFFu);
}

uint16_t SlottedPage::freeSpace() const {
    const auto& h = header();
    if (h.payload_start < h.slot_end) return 0;
    return static_cast<uint16_t>(h.payload_start - h.slot_end);
}

uint16_t SlottedPage::writePayload(const uint8_t* src, uint16_t len) {
    auto& h = header();
    assert(h.payload_start >= len);
    h.payload_start = static_cast<uint16_t>(h.payload_start - len);
    if (len) std::memcpy(buf_ + h.payload_start, src, len);
    return h.payload_start;
}

void SlottedPage::compact() {
    // Move all live suffix payloads to the back of the buffer.
    const auto& h = header();
    std::vector<uint8_t> tmp(kPageSize);
    uint16_t write = static_cast<uint16_t>(kPageSize);
    Slot* sl = slots();
    for (int i = h.num_slots - 1; i >= 0; --i) {
        uint16_t len = sl[i].len;
        write = static_cast<uint16_t>(write - len);
        if (len) std::memcpy(tmp.data() + write, buf_ + sl[i].offset, len);
        sl[i].offset = write;
    }
    if (write < kPageSize) {
        std::memcpy(buf_ + write, tmp.data() + write, kPageSize - write);
    }
    header().payload_start = write;
}

void SlottedPage::rebuildHints() {
    auto& h = header();
    if (h.num_slots == 0) {
        for (size_t i = 0; i < kHintCount; ++i) h.hints[i] = 0;
        return;
    }
    // Sample kHintCount evenly-spaced heads.  Hint[i] = head of slot at
    //   floor(i * (num_slots-1) / (kHintCount-1)).
    const Slot* sl = slots();
    uint32_t n = h.num_slots;
    if (n == 1) {
        for (size_t i = 0; i < kHintCount; ++i) h.hints[i] = sl[0].head;
        return;
    }
    for (size_t i = 0; i < kHintCount; ++i) {
        uint32_t pos = static_cast<uint32_t>(
            (static_cast<uint64_t>(i) * (n - 1)) / (kHintCount - 1));
        h.hints[i] = sl[pos].head;
    }
}

namespace {

// Search is written once and compiled twice: with NoTrace every hook is an
// empty inline call, so the normal path pays nothing for the traced one.
struct NoTrace {
    void prefixMiss() {}
    void window(uint32_t, uint32_t) {}
    void probe(uint32_t, int, bool, size_t) {}
};

struct RecordTrace {
    SearchTrace& t;
    void prefixMiss() { t.prefix_miss = true; }
    void window(uint32_t lo, uint32_t hi) {
        t.window_lo = static_cast<uint16_t>(lo);
        t.window_hi = static_cast<uint16_t>(hi);
    }
    void probe(uint32_t slot, int cmp, bool read_suffix, size_t bytes) {
        t.probes.push_back({static_cast<uint16_t>(slot), cmp, read_suffix,
                            static_cast<uint16_t>(bytes)});
    }
};

} // namespace

std::pair<uint16_t, bool>
SlottedPage::lowerBound(std::string_view search_key) const {
    NoTrace trace;
    return search(search_key, trace);
}

std::pair<uint16_t, bool>
SlottedPage::lowerBound(std::string_view search_key, SearchTrace& out) const {
    out = SearchTrace{};
    RecordTrace trace{out};
    auto r = search(search_key, trace);
    out.pos = r.first;
    out.exact = r.second;
    return r;
}

template <typename Trace>
std::pair<uint16_t, bool>
SlottedPage::search(std::string_view search_key, Trace& trace) const {
    const auto& h = header();
    if (h.num_slots == 0) return {0, false};

    // Strip the node-level prefix.  If search_key < prefix, all keys here are
    // larger -> position 0.  If search_key > prefix-extended-to-infinity,
    // all keys here are smaller -> position num_slots.
    auto p = prefix();
    if (!p.empty()) {
        size_t cp = std::min(p.size(), search_key.size());
        int cmp = std::memcmp(search_key.data(), p.data(), cp);
        if (cmp < 0 || (cmp == 0 && search_key.size() < p.size())) {
            trace.prefixMiss();
            return {0, false};
        }
        if (cmp > 0) {
            trace.prefixMiss();
            return {h.num_slots, false};
        }
        // cmp == 0 and search_key.size() >= p.size(): drop the prefix.
        search_key = search_key.substr(p.size());
    }

    uint32_t target_head = makeHead(search_key);

    // Use head hints to narrow [lo, hi).  Hints are monotonically
    // non-decreasing across the slot array.
    //
    // Because multiple slots can share the same head (when the heads are
    // built from a short prefix of the suffix), the narrowing must be
    // strictly conservative:
    //   lo_hint = largest i with hints[i] <  target  -> all slots up to and
    //               including pos(lo_hint) have keys strictly less than
    //               search_key, so the answer is at index >= pos(lo_hint)+1.
    //   hi_hint = smallest i with hints[i] >  target -> all slots from
    //               pos(hi_hint) onward have heads > target, so they cannot
    //               be the answer; the answer is at index < pos(hi_hint).
    // Slots whose head equals the target are NEVER excluded by a hint.
    uint32_t lo = 0;
    uint32_t hi = h.num_slots;
    if (h.num_slots > 1) {
        uint32_t n = h.num_slots;
        int lo_hint = -1, hi_hint = static_cast<int>(kHintCount);
        for (int i = 0; i < static_cast<int>(kHintCount); ++i) {
            if (h.hints[i] < target_head) lo_hint = i;
            else if (h.hints[i] > target_head) { hi_hint = i; break; }
        }
        if (lo_hint >= 0) {
            uint32_t pos = static_cast<uint32_t>(
                (static_cast<uint64_t>(lo_hint) * (n - 1)) / (kHintCount - 1));
            lo = std::min(n, pos + 1);
        }
        if (hi_hint < static_cast<int>(kHintCount)) {
            uint32_t pos = static_cast<uint32_t>(
                (static_cast<uint64_t>(hi_hint) * (n - 1)) / (kHintCount - 1));
            // hi is exclusive: the answer is < pos(hi_hint)+1 in the worst
            // case where slot pos(hi_hint) is the first head > target.
            hi = std::min(n, pos + 1);
        }
        if (hi <= lo) { lo = 0; hi = h.num_slots; } // safety fallback
    }

    trace.window(lo, hi);

    const Slot* sl = slots();
    bool exact = false;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        // Compare by head first, then by full suffix bytes.
        int cmp;
        bool read_suffix = false;
        size_t bytes = 0;
        if (sl[mid].head < target_head) cmp = -1;
        else if (sl[mid].head > target_head) cmp = 1;
        else {
            std::string_view sx = suffix(static_cast<uint16_t>(mid));
            size_t n = std::min(sx.size(), search_key.size());
            cmp = std::memcmp(sx.data(), search_key.data(), n);
            if (cmp == 0) {
                if (sx.size() < search_key.size()) cmp = -1;
                else if (sx.size() > search_key.size()) cmp = 1;
            }
            read_suffix = true;
            bytes = n;
        }
        trace.probe(mid, cmp, read_suffix, bytes);
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    if (lo < h.num_slots) {
        std::string_view sx = suffix(static_cast<uint16_t>(lo));
        if (sx.size() == search_key.size() &&
            std::memcmp(sx.data(), search_key.data(), sx.size()) == 0) {
            exact = true;
        }
    }
    return {static_cast<uint16_t>(lo), exact};
}

bool SlottedPage::insertLeaf(std::string_view key, uint64_t value, bool* updated_out) {
    assert(isLeaf());
    auto& h = header();

    // Verify the key starts with our static prefix; if not, we cannot insert
    // here without repacking.  The caller (tree) ensures the descent target
    // is consistent with the prefix, so this is just a guard.
    auto p = prefix();
    if (key.size() < p.size() ||
        std::memcmp(key.data(), p.data(), p.size()) != 0) {
        return false;
    }
    std::string_view suf = key.substr(p.size());

    auto lb = lowerBound(key);
    uint16_t pos = lb.first;
    bool exact = lb.second;
    if (exact) {
        slots()[pos].payload = value;
        if (updated_out) *updated_out = true;
        return true;
    }
    if (updated_out) *updated_out = false;

    // Need room for one slot + suf bytes.
    uint16_t need = static_cast<uint16_t>(kSlotSize + suf.size());
    if (freeSpace() < need) return false;

    // Write payload (suffix) at the back.
    uint16_t off = writePayload(reinterpret_cast<const uint8_t*>(suf.data()),
                                static_cast<uint16_t>(suf.size()));

    // Shift slots [pos, num_slots) right by one.
    Slot* sl = slots();
    for (int i = h.num_slots; i > pos; --i) sl[i] = sl[i - 1];

    sl[pos].offset  = off;
    sl[pos].len     = static_cast<uint16_t>(suf.size());
    sl[pos].head    = makeHead(suf);
    sl[pos].payload = value;
    h.num_slots += 1;
    h.slot_end = static_cast<uint16_t>(h.slot_end + kSlotSize);

    rebuildHints();
    return true;
}

bool SlottedPage::insertInternal(std::string_view sep, uint32_t child_idx) {
    assert(!isLeaf());
    auto& h = header();

    auto p = prefix();
    if (sep.size() < p.size() ||
        std::memcmp(sep.data(), p.data(), p.size()) != 0) {
        return false;
    }
    std::string_view suf = sep.substr(p.size());

    auto lb = lowerBound(sep);
    uint16_t pos = lb.first;
    bool exact = lb.second;
    if (exact) {
        // Overwriting a separator's child should not happen for unique keys.
        slots()[pos].payload = child_idx;
        return true;
    }
    uint16_t need = static_cast<uint16_t>(kSlotSize + suf.size());
    if (freeSpace() < need) return false;

    uint16_t off = writePayload(reinterpret_cast<const uint8_t*>(suf.data()),
                                static_cast<uint16_t>(suf.size()));
    Slot* sl = slots();
    for (int i = h.num_slots; i > pos; --i) sl[i] = sl[i - 1];

    sl[pos].offset  = off;
    sl[pos].len     = static_cast<uint16_t>(suf.size());
    sl[pos].head    = makeHead(suf);
    sl[pos].payload = child_idx;
    h.num_slots += 1;
    h.slot_end = static_cast<uint16_t>(h.slot_end + kSlotSize);

    rebuildHints();
    return true;
}

bool SlottedPage::keyGreaterThanLast(std::string_view key) const {
    const auto& h = header();
    if (h.num_slots == 0) return true;
    std::string last = fullKey(static_cast<uint16_t>(h.num_slots - 1));
    return key > std::string_view(last);
}

void SlottedPage::recomputePrefixAndCompact() {
    auto& h = header();
    if (h.num_slots == 0) {
        h.prefix_len = 0;
        compact();
        rebuildHints();
        return;
    }

    // Materialize all full keys so we can recompute the prefix.
    std::vector<std::string> keys;
    keys.reserve(h.num_slots);
    std::vector<uint64_t> payloads;
    payloads.reserve(h.num_slots);
    for (uint16_t i = 0; i < h.num_slots; ++i) {
        keys.push_back(fullKey(i));
        payloads.push_back(value(i));
    }

    // New prefix = LCP of first and last key (sorted), capped at kMaxPrefix.
    size_t cp = commonPrefixLen(keys.front(), keys.back());
    if (cp > kMaxPrefix) cp = kMaxPrefix;
    std::string new_prefix = keys.front().substr(0, cp);

    // Reset the page and re-insert payloads with the new prefix.
    uint8_t lvl = h.level;
    bool leaf = h.is_leaf != 0;
    uint32_t next = h.next_leaf;
    uint32_t lc   = h.leftmost_child;

    if (leaf) initLeaf(lvl); else initInternal(lvl);
    setPrefix(new_prefix);
    header().next_leaf = next;
    header().leftmost_child = lc;

    Slot* sl = slots();
    for (size_t i = 0; i < keys.size(); ++i) {
        std::string_view suf(keys[i]);
        suf.remove_prefix(new_prefix.size());
        uint16_t off = writePayload(
            reinterpret_cast<const uint8_t*>(suf.data()),
            static_cast<uint16_t>(suf.size()));
        sl[i].offset  = off;
        sl[i].len     = static_cast<uint16_t>(suf.size());
        sl[i].head    = makeHead(suf);
        sl[i].payload = payloads[i];
    }
    header().num_slots = static_cast<uint16_t>(keys.size());
    header().slot_end  = static_cast<uint16_t>(kSlotsStart + keys.size() * kSlotSize);
    rebuildHints();
}

bool SlottedPage::relaxPrefixTo(std::string_view new_prefix) {
    auto& h = header();
    auto cur = prefix();
    assert(new_prefix.size() <= cur.size());
    assert(std::memcmp(new_prefix.data(), cur.data(), new_prefix.size()) == 0);

    if (new_prefix.size() == cur.size()) return true; // nothing to do

    // Bytes that need to be re-prepended to every suffix.
    std::string extra(cur.substr(new_prefix.size()));

    // Materialize all keys and payloads, then rebuild from scratch.
    std::vector<std::string> keys;
    std::vector<uint64_t>    payloads;
    keys.reserve(h.num_slots);
    payloads.reserve(h.num_slots);
    for (uint16_t i = 0; i < h.num_slots; ++i) {
        std::string k(new_prefix.data(), new_prefix.size());
        k.append(extra);
        auto sx = suffix(i);
        k.append(sx.data(), sx.size());
        keys.push_back(std::move(k));
        payloads.push_back(value(i));
    }

    // Pre-flight size check: slots + suffixes must fit.  This must run
    // before the page is reinitialized, otherwise a failed relax would
    // leave the page empty and silently drop its keys.
    size_t need = keys.size() * kSlotSize;
    for (auto& k : keys) need += (k.size() - new_prefix.size());
    if (need > kPageSize - kSlotsStart) return false;

    // new_prefix aliases this page's buffer; copy it before reinitializing.
    std::string np(new_prefix);

    uint8_t  lvl  = h.level;
    bool     leaf = h.is_leaf != 0;
    uint32_t next = h.next_leaf;
    uint32_t lc   = h.leftmost_child;

    if (leaf) initLeaf(lvl); else initInternal(lvl);
    setPrefix(np);
    header().next_leaf = next;
    header().leftmost_child = lc;

    Slot* sl = slots();
    for (size_t i = 0; i < keys.size(); ++i) {
        std::string_view suf(keys[i]);
        suf.remove_prefix(np.size());
        uint16_t off = writePayload(
            reinterpret_cast<const uint8_t*>(suf.data()),
            static_cast<uint16_t>(suf.size()));
        sl[i].offset  = off;
        sl[i].len     = static_cast<uint16_t>(suf.size());
        sl[i].head    = makeHead(suf);
        sl[i].payload = payloads[i];
    }
    header().num_slots = static_cast<uint16_t>(keys.size());
    header().slot_end  = static_cast<uint16_t>(kSlotsStart + keys.size() * kSlotSize);
    rebuildHints();
    return true;
}

size_t SlottedPage::bytesInRange(uint16_t from, uint16_t to) const {
    size_t bytes = 0;
    for (uint16_t i = from; i < to; ++i) bytes += kSlotSize + slots()[i].len;
    return bytes;
}

bool SlottedPage::sharesPrefix(std::string_view key) const {
    auto p = prefix();
    return key.size() >= p.size() &&
           std::memcmp(key.data(), p.data(), p.size()) == 0;
}

uint16_t SlottedPage::splitPoint(size_t incoming) const {
    const uint16_t n = header().num_slots;
    const uint16_t mid = static_cast<uint16_t>(n / 2);
    const size_t   total = bytesInRange(0, n);
    const size_t   left  = bytesInRange(0, mid);

    // Halving by count is right for keys of similar length.
    if (std::max(left, total - left) + incoming <= kPageCapacity) return mid;

    // Key lengths are skewed: halve by bytes so either side can take the
    // incoming entry (guaranteed because no entry exceeds a third of a page).
    uint16_t best = mid;
    size_t   best_side = kPageSize * 2;
    size_t   run = 0;
    for (uint16_t i = 1; i < n; ++i) {
        run += kSlotSize + slots()[i - 1].len;
        size_t side = std::max(run, total - run);
        if (side < best_side) { best_side = side; best = i; }
    }
    return best;
}

bool SlottedPage::halfFitsAfterRelax(std::string_view key) const {
    const uint16_t n = header().num_slots;
    if (n < 2) return false;
    const size_t shared = commonPrefixLen(prefix(), key);
    const size_t extra  = prefix().size() - shared;   // bytes each suffix regains
    const uint16_t mid  = splitPoint(kSlotSize + key.size() - shared);
    // A key outside the prefix range sorts before or after every slot.
    const bool     below = key < prefix();
    const uint16_t from  = below ? uint16_t{0} : mid;
    const uint16_t to    = below ? mid : n;
    return bytesInRange(from, to) + static_cast<size_t>(to - from) * extra +
           kSlotSize + key.size() - shared <= kPageCapacity;
}

std::string SlottedPage::splitLeaf(SlottedPage& right, size_t incoming) {
    assert(isLeaf());
    auto& h = header();
    uint16_t n = h.num_slots;
    assert(n >= 2);

    uint16_t mid = splitPoint(incoming);

    // Materialize the right-half keys and values.
    std::vector<std::string> rkeys;
    std::vector<uint64_t>    rvals;
    rkeys.reserve(n - mid);
    rvals.reserve(n - mid);
    for (uint16_t i = mid; i < n; ++i) {
        rkeys.push_back(fullKey(i));
        rvals.push_back(value(i));
    }
    std::string left_last = fullKey(static_cast<uint16_t>(mid - 1));
    std::string right_first = rkeys.front();

    // Truncate this page to the first `mid` slots.
    h.num_slots = mid;
    h.slot_end  = static_cast<uint16_t>(kSlotsStart + mid * kSlotSize);
    recomputePrefixAndCompact();

    // Build the right page.
    right.initLeaf(h.level);
    // Right page inherits the next_leaf pointer of this page.
    right.setNextLeaf(h.next_leaf);
    h.next_leaf = kInvalid; // caller will patch this to point at `right`'s id

    // Compute new prefix for the right page from its keys.
    size_t cp = commonPrefixLen(rkeys.front(), rkeys.back());
    if (cp > kMaxPrefix) cp = kMaxPrefix;
    std::string new_prefix = rkeys.front().substr(0, cp);
    right.setPrefix(new_prefix);

    Slot* rs = right.slots();
    for (size_t i = 0; i < rkeys.size(); ++i) {
        std::string_view suf(rkeys[i]);
        suf.remove_prefix(new_prefix.size());
        uint16_t off = right.writePayload(
            reinterpret_cast<const uint8_t*>(suf.data()),
            static_cast<uint16_t>(suf.size()));
        rs[i].offset  = off;
        rs[i].len     = static_cast<uint16_t>(suf.size());
        rs[i].head    = makeHead(suf);
        rs[i].payload = rvals[i];
    }
    right.header().num_slots = static_cast<uint16_t>(rkeys.size());
    right.header().slot_end  = static_cast<uint16_t>(
        kSlotsStart + rkeys.size() * kSlotSize);
    right.rebuildHints();

    // Promote the shortest separator that is > left_last and <= right_first.
    // Convention: separator equals smallest key in right subtree.
    return shortestSeparator(left_last, right_first);
}

std::string SlottedPage::splitInternal(SlottedPage& right,
                                       uint32_t& promoted_child_out,
                                       size_t incoming) {
    assert(!isLeaf());
    auto& h = header();
    uint16_t n = h.num_slots;
    assert(n >= 2);

    uint16_t mid = splitPoint(incoming);
    // Slot[mid]'s key gets promoted; its child becomes the new right node's
    // leftmost child.  Slots [mid+1, n) move to the right node.

    std::string promoted = fullKey(mid);
    promoted_child_out = child(mid);

    std::vector<std::string> rkeys;
    std::vector<uint32_t>    rkids;
    rkeys.reserve(n - mid - 1);
    rkids.reserve(n - mid - 1);
    for (uint16_t i = static_cast<uint16_t>(mid + 1); i < n; ++i) {
        rkeys.push_back(fullKey(i));
        rkids.push_back(child(i));
    }

    // Truncate this page to the first `mid` slots.
    h.num_slots = mid;
    h.slot_end  = static_cast<uint16_t>(kSlotsStart + mid * kSlotSize);
    recomputePrefixAndCompact();

    right.initInternal(h.level);
    right.setLeftmostChild(promoted_child_out);

    if (!rkeys.empty()) {
        size_t cp = commonPrefixLen(rkeys.front(), rkeys.back());
        if (cp > kMaxPrefix) cp = kMaxPrefix;
        std::string new_prefix = rkeys.front().substr(0, cp);
        right.setPrefix(new_prefix);

        Slot* rs = right.slots();
        for (size_t i = 0; i < rkeys.size(); ++i) {
            std::string_view suf(rkeys[i]);
            suf.remove_prefix(new_prefix.size());
            uint16_t off = right.writePayload(
                reinterpret_cast<const uint8_t*>(suf.data()),
                static_cast<uint16_t>(suf.size()));
            rs[i].offset  = off;
            rs[i].len     = static_cast<uint16_t>(suf.size());
            rs[i].head    = makeHead(suf);
            rs[i].payload = rkids[i];
        }
        right.header().num_slots = static_cast<uint16_t>(rkeys.size());
        right.header().slot_end  = static_cast<uint16_t>(
            kSlotsStart + rkeys.size() * kSlotSize);
    }
    right.rebuildHints();
    return promoted;
}

} // namespace adb

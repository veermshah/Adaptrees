// bindings.cpp -- a small C interface over the real trees for the web demo.
//
// Text results are JSON in one reused buffer.  Key bytes are escaped one by
// one (a page prefix can end in the middle of a UTF-8 character), and the
// page decodes them again.

#include "AdaptiveBTree.h"
#include "BaselineBTree.h"
#include "DatasetGenerator.h"

#include <emscripten/emscripten.h>
#include <malloc.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <random>
#include <string>
#include <unordered_set>
#include <vector>

using namespace adb;

namespace {

std::vector<std::string>       g_keys;
std::unique_ptr<AdaptiveBTree> g_adaptive;
std::unique_ptr<BaselineBTree> g_baseline;
std::vector<uint32_t>          g_probe;
std::string                    g_json;
size_t                         g_adaptive_bytes = 0;
size_t                         g_baseline_bytes = 0;
uint64_t                       g_checksum = 0;

void str(std::string_view s) {
    char buf[8];
    g_json += '"';
    for (unsigned char c : s) {
        if (c < 0x20 || c > 0x7e || c == '"' || c == '\\') {
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            g_json += buf;
        } else {
            g_json += static_cast<char>(c);
        }
    }
    g_json += '"';
}

void num(const char* name, double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "\"%s\":%.17g", name, v);
    g_json += buf;
}

size_t heapInUse() { return static_cast<size_t>(mallinfo().uordblks); }

void reset() {
    g_adaptive.reset();
    g_baseline.reset();
    g_adaptive_bytes = g_baseline_bytes = 0;
}

template <typename Tree>
double timedInsert(std::unique_ptr<Tree>& tree, size_t& bytes) {
    tree.reset();
    size_t before = heapInUse();
    double t0 = emscripten_get_now();
    tree = std::make_unique<Tree>();
    for (size_t i = 0; i < g_keys.size(); ++i) tree->insert(g_keys[i], i + 1);
    double ms = emscripten_get_now() - t0;
    bytes = heapInUse() - before;
    return ms;
}

template <typename Tree>
double timedLookup(const Tree& tree) {
    uint64_t acc = 0;
    double t0 = emscripten_get_now();
    for (uint32_t i : g_probe) {
        uint64_t v = 0;
        if (tree.pointLookup(g_keys[i], v)) acc += v;
    }
    double ms = emscripten_get_now() - t0;
    g_checksum = acc;
    return ms;
}

template <typename Tree>
double timedScan(const Tree& tree) {
    uint64_t acc = 0;
    size_t scans = std::min<size_t>(g_probe.size(), 10000);
    double t0 = emscripten_get_now();
    for (size_t i = 0; i < scans; ++i) {
        for (auto& row : tree.rangeScan(g_keys[g_probe[i]], 100)) acc += row.second;
    }
    double ms = emscripten_get_now() - t0;
    g_checksum = acc;
    return ms;
}

void makeProbe() {
    std::mt19937_64 rng(42);
    std::uniform_int_distribution<uint32_t> d(0, static_cast<uint32_t>(g_keys.size() - 1));
    g_probe.resize(g_keys.size());
    for (auto& p : g_probe) p = d(rng);
}

} // namespace

extern "C" {

// Choose the keys for everything below.  dataset: 0 integers, 1 URLs, 2 titles.
EMSCRIPTEN_KEEPALIVE int use_dataset(int dataset, int n) {
    reset();
    g_keys = generateKeys(static_cast<Dataset>(dataset), static_cast<size_t>(n));
    makeProbe();
    return static_cast<int>(g_keys.size());
}

// Newline-separated keys.  Blank lines and repeats are dropped; returns the
// number kept, or -(line length) if a line is too long for the tree.
EMSCRIPTEN_KEEPALIVE int use_text(const char* text) {
    std::vector<std::string> keys;
    std::unordered_set<std::string> seen;
    std::string_view rest(text);
    while (!rest.empty()) {
        size_t nl = rest.find('\n');
        std::string line(rest.substr(0, nl));
        rest = nl == std::string_view::npos ? std::string_view{} : rest.substr(nl + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        if (line.size() > kMaxKeySize) return -static_cast<int>(line.size());
        if (seen.insert(line).second) keys.push_back(std::move(line));
    }
    if (keys.empty()) return 0;
    reset();
    g_keys = std::move(keys);
    makeProbe();
    return static_cast<int>(g_keys.size());
}

EMSCRIPTEN_KEEPALIVE void build() {
    timedInsert(g_adaptive, g_adaptive_bytes);
    timedInsert(g_baseline, g_baseline_bytes);
}

// tree: 0 Adaptrees, 1 textbook.  op: 0 insert, 1 lookup, 2 range scan.
// Returns milliseconds.
EMSCRIPTEN_KEEPALIVE double run(int tree, int op) {
    if (op == 0) return tree == 0 ? timedInsert(g_adaptive, g_adaptive_bytes)
                                  : timedInsert(g_baseline, g_baseline_bytes);
    if (op == 1) return tree == 0 ? timedLookup(*g_adaptive) : timedLookup(*g_baseline);
    return tree == 0 ? timedScan(*g_adaptive) : timedScan(*g_baseline);
}

EMSCRIPTEN_KEEPALIVE double checksum() { return static_cast<double>(g_checksum); }

EMSCRIPTEN_KEEPALIVE const char* stats() {
    size_t text = 0;
    for (auto& k : g_keys) text += k.size();
    g_json = "{";
    num("keys", static_cast<double>(g_keys.size()));          g_json += ',';
    num("keyText", static_cast<double>(text));                g_json += ',';
    num("adaptiveBytes", static_cast<double>(g_adaptive_bytes)); g_json += ',';
    num("baselineBytes", static_cast<double>(g_baseline_bytes)); g_json += ',';
    num("adaptiveHeight", static_cast<double>(g_adaptive->height())); g_json += ',';
    num("baselineHeight", static_cast<double>(g_baseline->height())); g_json += ',';
    num("pages", static_cast<double>(g_adaptive->pageCount()));
    g_json += '}';
    return g_json.c_str();
}

EMSCRIPTEN_KEEPALIVE const char* key_at(int i) {
    g_json.clear();
    str(g_keys[static_cast<size_t>(i) % g_keys.size()]);
    return g_json.c_str();
}

// Everything on one page, including where its bytes are.
EMSCRIPTEN_KEEPALIVE const char* page_json(int id) {
    const SlottedPage& p = g_adaptive->pageAt(static_cast<uint32_t>(id));
    PageHeader h;
    std::memcpy(&h, p.raw(), sizeof h);
    g_json = "{";
    num("id", id);                          g_json += ',';
    num("leaf", h.is_leaf);                 g_json += ',';
    num("level", h.level);                  g_json += ',';
    num("header", kHeaderSize);             g_json += ',';
    num("slotsStart", kSlotsStart);         g_json += ',';
    num("slotEnd", h.slot_end);             g_json += ',';
    num("payloadStart", h.payload_start);   g_json += ',';
    g_json += "\"prefix\":";
    str(p.prefix());
    g_json += ",\"slots\":[";
    for (uint16_t i = 0; i < h.num_slots; ++i) {
        Slot s;
        std::memcpy(&s, p.raw() + kSlotsStart + i * kSlotSize, sizeof s);
        if (i) g_json += ',';
        g_json += '{';
        num("offset", s.offset); g_json += ",\"suffix\":";
        str(p.suffix(i));
        g_json += '}';
    }
    g_json += "]}";
    return g_json.c_str();
}

// The textbook leaf that would hold `key`.
EMSCRIPTEN_KEEPALIVE const char* baseline_leaf(const char* key) {
    g_json = "[";
    for (auto& k : g_baseline->leafKeys(key)) {
        if (g_json.size() > 1) g_json += ',';
        str(k);
    }
    g_json += ']';
    return g_json.c_str();
}

EMSCRIPTEN_KEEPALIVE const char* trace(const char* key) {
    auto steps = g_adaptive->traceLookup(key);
    auto base  = g_baseline->traceLookup(key);
    g_json = "{\"steps\":[";
    for (size_t i = 0; i < steps.size(); ++i) {
        const SearchTrace& s = steps[i].search;
        if (i) g_json += ',';
        g_json += '{';
        num("page", steps[i].page_id);        g_json += ',';
        num("prefixMiss", s.prefix_miss);     g_json += ',';
        num("lo", s.window_lo);               g_json += ',';
        num("hi", s.window_hi);               g_json += ',';
        num("pos", s.pos);                    g_json += ',';
        num("exact", s.exact);
        g_json += ",\"probes\":[";
        for (size_t j = 0; j < s.probes.size(); ++j) {
            if (j) g_json += ',';
            g_json += '{';
            num("slot", s.probes[j].slot);    g_json += ',';
            num("cmp", s.probes[j].cmp);      g_json += ',';
            num("text", s.probes[j].read_suffix);
            g_json += '}';
        }
        g_json += "]}";
    }
    g_json += "],";
    num("baselineNodes", static_cast<double>(base.nodes)); g_json += ',';
    num("baselineTextCompares", static_cast<double>(base.string_compares)); g_json += ',';
    num("found", base.found);
    g_json += '}';
    return g_json.c_str();
}

} // extern "C"

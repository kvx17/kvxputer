#include "dictionary.h"

#include "dictionary_dct2.h"
#include "dictionary_lang_prefs.h"
#include "dictionary_packs.h"
#include "user_paths.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#ifndef APP_SOURCE_ASSETS_ROOT
#define APP_SOURCE_ASSETS_ROOT "assets"
#endif

#ifndef DICT_BLOB_BUILD_PATH
#define DICT_BLOB_BUILD_PATH ""
#endif

namespace tools::dictionary {
namespace {

constexpr uint32_t kMaxLemmas = 200000;
constexpr int kMaxRecent = 30;
constexpr int kSuggestScanExtra = 256;

#pragma pack(push, 1)
struct Bucket {
    uint32_t start;
    uint32_t count;
};

struct IndexRow {
    uint32_t lemma_off;  // absolute file offset into pool string
    uint32_t record_off; // absolute file offset into record
};
#pragma pack(pop)

struct Table {
    bool loaded{false};
    uint32_t lemma_count{0};
    Bucket buckets[27]{};
    std::vector<IndexRow> index;
    std::vector<char> pool;
    std::vector<uint8_t> records; // absolute file image slice starting at records_base
    uint32_t records_base{0};     // absolute offset of records[0] in the file
    uint32_t pool_base{0};        // absolute offset of pool[0] in the file
};

Table g_table;
std::string g_override;
std::mutex g_mu;
bool g_using_pack{false};
std::string g_pack_lang;
std::string g_pack_tier;
std::string g_pack_attribution;
std::string g_pack_name;

enum class Backend { None, Dct1, Dct2 };
Backend g_backend{Backend::None};

std::string fold(const std::string& s) {
    // Prefer DCT2 diacritic fold so typed ASCII matches accented display lemmas.
    return dct2::fold_key(s);
}

int bucket_of(const std::string& folded) {
    if (!folded.empty() && folded[0] >= 'a' && folded[0] <= 'z') {
        return folded[0] - 'a';
    }
    return 26;
}

bool read_file(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const auto n = static_cast<size_t>(in.tellg());
    in.seekg(0, std::ios::beg);
    out.resize(n);
    if (n && !in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(n))) {
        return false;
    }
    return true;
}

const char* pool_str(const Table& t, uint32_t pool_rel) {
    if (pool_rel >= t.pool.size()) return "";
    return t.pool.data() + pool_rel;
}

const char* lemma_at(const Table& t, uint32_t abs_off) {
    if (abs_off < t.pool_base) return "";
    const uint32_t rel = abs_off - t.pool_base;
    return pool_str(t, rel);
}

bool parse_blob(const std::vector<uint8_t>& blob, Table& t) {
    // header: DCT1 + u16 ver + u32 count + 27*8 buckets
    constexpr size_t kHdr =
        4 + 2 + 4 + 27 * sizeof(Bucket);
    if (blob.size() < kHdr + 4) return false;
    if (std::memcmp(blob.data(), "DCT1", 4) != 0) return false;
    uint16_t ver = 0;
    std::memcpy(&ver, blob.data() + 4, 2);
    if (ver != 1) return false;
    uint32_t count = 0;
    std::memcpy(&count, blob.data() + 6, 4);
    if (count > kMaxLemmas) return false;

    size_t off = 10;
    for (int i = 0; i < 27; ++i) {
        std::memcpy(&t.buckets[i], blob.data() + off, sizeof(Bucket));
        off += sizeof(Bucket);
        if (t.buckets[i].start > count ||
            t.buckets[i].count > count ||
            t.buckets[i].start + t.buckets[i].count > count) {
            return false;
        }
    }

    const size_t index_bytes = static_cast<size_t>(count) * sizeof(IndexRow);
    if (off + index_bytes + 4 > blob.size()) return false;
    t.index.resize(count);
    if (count) {
        std::memcpy(t.index.data(), blob.data() + off, index_bytes);
    }
    off += index_bytes;

    uint32_t pool_size = 0;
    std::memcpy(&pool_size, blob.data() + off, 4);
    off += 4;
    if (pool_size == 0 || off + pool_size > blob.size()) return false;
    t.pool_base = static_cast<uint32_t>(off);
    t.pool.assign(reinterpret_cast<const char*>(blob.data() + off),
                  reinterpret_cast<const char*>(blob.data() + off + pool_size));
    if (t.pool.front() != '\0') return false;
    off += pool_size;

    t.records_base = static_cast<uint32_t>(off);
    t.records.assign(blob.begin() + static_cast<std::ptrdiff_t>(off), blob.end());
    t.lemma_count = count;
    t.loaded = true;
    return true;
}

std::vector<std::string> candidate_paths() {
    std::vector<std::string> paths;
    if (!g_override.empty()) paths.push_back(g_override);
    if (DICT_BLOB_BUILD_PATH[0]) paths.emplace_back(DICT_BLOB_BUILD_PATH);
    paths.emplace_back(std::string(APP_SOURCE_ASSETS_ROOT) + "/files/dict.bin");
    paths.emplace_back("assets/files/dict.bin");
    paths.emplace_back("/usr/share/kvxputerzero/files/dict.bin");
    return paths;
}

bool load_dct1_locked() {
    std::vector<uint8_t> blob;
    for (const auto& path : candidate_paths()) {
        if (!read_file(path, blob)) continue;
        Table next;
        if (parse_blob(blob, next)) {
            g_table = std::move(next);
            g_backend = Backend::Dct1;
            g_using_pack = false;
            g_pack_lang.clear();
            g_pack_tier.clear();
            g_pack_attribution.clear();
            g_pack_name.clear();
            return true;
        }
    }
    return false;
}

bool load_locked() {
    if (g_backend != Backend::None) {
        if (g_backend == Backend::Dct2) return dct2::loaded();
        return g_table.loaded;
    }

    // Always honor the explicit active pack (flashcards / Manage set this).
    // Search-enabled packs only fill in when nothing is active.
    std::string primary = tools::dictionary_packs::load_active_id();
    if (primary.empty() || !tools::dictionary_packs::pack_installed(primary)) {
        const auto search_ids = tools::dictionary_lang_prefs::search_pack_ids();
        primary = search_ids.empty() ? std::string() : search_ids.front();
    }
    if (!primary.empty()) {
        const std::string path = tools::dictionary_packs::pack_path(primary);
        if (dct2::open_pack(path)) {
            g_backend = Backend::Dct2;
            g_using_pack = true;
            const auto meta = dct2::meta();
            g_pack_lang = meta.lang;
            g_pack_tier = (meta.tier == 2) ? "full" : "lite";
            g_pack_attribution = meta.attribution;
            g_pack_name = meta.name_en;
            tools::dictionary_packs::set_active_id(primary);
            tools::dictionary_lang_prefs::ensure_pack(primary);
            return true;
        }
        tools::dictionary_packs::clear_active();
        dct2::close_pack();
    }
    return load_dct1_locked();
}

bool read_u32(const uint8_t* p, size_t n, size_t& i, uint32_t& out) {
    if (i + 4 > n) return false;
    std::memcpy(&out, p + i, 4);
    i += 4;
    return true;
}

bool read_u8(const uint8_t* p, size_t n, size_t& i, uint8_t& out) {
    if (i + 1 > n) return false;
    out = p[i++];
    return true;
}

bool decode_entry(const Table& t, uint32_t record_abs, const std::string& lemma, Entry& out) {
    if (record_abs < t.records_base) return false;
    size_t i = record_abs - t.records_base;
    const uint8_t* p = t.records.data();
    const size_t n = t.records.size();

    uint32_t pron_off = 0, sam_off = 0;
    uint8_t sense_count = 0;
    if (!read_u32(p, n, i, pron_off)) return false;
    if (!read_u32(p, n, i, sam_off)) return false;
    if (!read_u8(p, n, i, sense_count)) return false;
    if (i + 3 > n) return false;
    i += 3; // pad
    if (sense_count > 5) return false;

    out = {};
    out.lemma = lemma;
    out.pronunciation = pool_str(t, pron_off);
    out.sam_phonemes = pool_str(t, sam_off);
    out.senses.reserve(sense_count);

    for (uint8_t s = 0; s < sense_count; ++s) {
        uint8_t pos = 0;
        if (!read_u8(p, n, i, pos)) return false;
        if (i + 3 > n) return false;
        i += 3;
        uint32_t def_off = 0, ex_off = 0;
        if (!read_u32(p, n, i, def_off)) return false;
        if (!read_u32(p, n, i, ex_off)) return false;
        uint8_t syn_count = 0, ant_count = 0;
        if (!read_u8(p, n, i, syn_count)) return false;
        if (!read_u8(p, n, i, ant_count)) return false;
        if (i + 2 > n) return false;
        i += 2; // pad u16

        Sense sense;
        sense.pos = static_cast<Pos>(pos);
        sense.definition = pool_str(t, def_off);
        if (ex_off) sense.example = pool_str(t, ex_off);
        sense.synonyms.reserve(syn_count);
        sense.antonyms.reserve(ant_count);
        for (uint8_t k = 0; k < syn_count; ++k) {
            uint32_t o = 0;
            if (!read_u32(p, n, i, o)) return false;
            sense.synonyms.emplace_back(pool_str(t, o));
        }
        for (uint8_t k = 0; k < ant_count; ++k) {
            uint32_t o = 0;
            if (!read_u32(p, n, i, o)) return false;
            sense.antonyms.emplace_back(pool_str(t, o));
        }
        out.senses.push_back(std::move(sense));
    }
    return true;
}

// Binary search within [lo, hi) for exact folded lemma.
int find_exact(const Table& t, const std::string& key, uint32_t lo, uint32_t hi) {
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        const char* lem = lemma_at(t, t.index[mid].lemma_off);
        const int cmp = key.compare(fold(lem));
        if (cmp == 0) return static_cast<int>(mid);
        if (cmp < 0) hi = mid;
        else lo = mid + 1;
    }
    return -1;
}

// Lower-bound for prefix within bucket.
uint32_t lower_bound_prefix(const Table& t, const std::string& key, uint32_t lo, uint32_t hi) {
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        const char* lem = lemma_at(t, t.index[mid].lemma_off);
        if (fold(lem) < key) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

int edit_distance(const std::string& a, const std::string& b, int max_d) {
    const int n = static_cast<int>(a.size());
    const int m = static_cast<int>(b.size());
    if (std::abs(n - m) > max_d) return max_d + 1;
    if (n == 0) return m;
    if (m == 0) return n;
    std::vector<int> prev(static_cast<size_t>(m + 1)), cur(static_cast<size_t>(m + 1));
    for (int j = 0; j <= m; ++j) prev[static_cast<size_t>(j)] = j;
    for (int i = 1; i <= n; ++i) {
        cur[0] = i;
        int row_min = cur[0];
        for (int j = 1; j <= m; ++j) {
            const int cost = a[static_cast<size_t>(i - 1)] == b[static_cast<size_t>(j - 1)] ? 0 : 1;
            cur[static_cast<size_t>(j)] = std::min({
                prev[static_cast<size_t>(j)] + 1,
                cur[static_cast<size_t>(j - 1)] + 1,
                prev[static_cast<size_t>(j - 1)] + cost,
            });
            row_min = std::min(row_min, cur[static_cast<size_t>(j)]);
        }
        if (row_min > max_d) return max_d + 1;
        prev.swap(cur);
    }
    return prev[static_cast<size_t>(m)];
}

// --- JSON persistence (string arrays + optional last_query object) ---

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\' || c == '"') {
            out.push_back('\\');
            out.push_back(c);
        } else if (c == '\n') {
            out += "\\n";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

bool json_unescape(const std::string& in, size_t& i, std::string& out) {
    out.clear();
    if (i >= in.size() || in[i] != '"') return false;
    ++i;
    while (i < in.size()) {
        char c = in[i++];
        if (c == '"') return true;
        if (c == '\\' && i < in.size()) {
            char e = in[i++];
            out.push_back(e == 'n' ? '\n' : e);
        } else {
            out.push_back(c);
        }
    }
    return false;
}

void skip_ws(const std::string& s, size_t& i) {
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
}

std::string dict_dir() { return tools::data_dir("dictionary"); }

std::string lang_suffix() {
    // Per-language recent/bookmarks when a pack is active.
    if (g_using_pack && !g_pack_lang.empty()) return "." + g_pack_lang;
    return "";
}

std::vector<std::string> load_string_array(const std::string& path) {
    std::vector<std::string> out;
    std::ifstream in(path);
    if (!in) return out;
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string raw = ss.str();
    size_t i = 0;
    skip_ws(raw, i);
    if (i >= raw.size() || raw[i] != '[') return out;
    ++i;
    while (i < raw.size()) {
        skip_ws(raw, i);
        if (i < raw.size() && raw[i] == ']') break;
        std::string item;
        if (!json_unescape(raw, i, item)) break;
        out.push_back(std::move(item));
        skip_ws(raw, i);
        if (i < raw.size() && raw[i] == ',') {
            ++i;
            continue;
        }
        break;
    }
    return out;
}

bool write_string_array(const std::string& path, const std::vector<std::string>& items) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << "[\n";
    for (size_t i = 0; i < items.size(); ++i) {
        out << "  \"" << json_escape(items[i]) << '"';
        if (i + 1 < items.size()) out << ',';
        out << '\n';
    }
    out << "]\n";
    return true;
}

std::string recent_path() { return dict_dir() + "/recent" + lang_suffix() + ".json"; }
std::string bookmarks_path() { return dict_dir() + "/bookmarks" + lang_suffix() + ".json"; }

// recent.json shape: {"query":"...","items":["a","b",...]}
// Also accepts a bare string array for older/simple files.

const std::unordered_map<std::string, std::string> kArpaSpell = {
    {"AA", "ah"}, {"AE", "a"}, {"AH", "uh"}, {"AO", "aw"}, {"AW", "ow"}, {"AY", "igh"},
    {"B", "b"}, {"CH", "ch"}, {"D", "d"}, {"DH", "dh"}, {"EH", "e"}, {"ER", "er"},
    {"EY", "ay"}, {"F", "f"}, {"G", "g"}, {"HH", "h"}, {"IH", "i"}, {"IY", "ee"},
    {"JH", "j"}, {"K", "k"}, {"L", "l"}, {"M", "m"}, {"N", "n"}, {"NG", "ng"},
    {"OW", "oh"}, {"OY", "oy"}, {"P", "p"}, {"R", "r"}, {"S", "s"}, {"SH", "sh"},
    {"T", "t"}, {"TH", "th"}, {"UH", "oo"}, {"UW", "oo"}, {"V", "v"}, {"W", "w"},
    {"Y", "y"}, {"Z", "z"}, {"ZH", "zh"},
};

const std::unordered_map<std::string, std::string> kArpaSam = {
    {"AA", "AA"}, {"AE", "AE"}, {"AH", "AH"}, {"AO", "AO"}, {"AW", "AW"}, {"AY", "AY"},
    {"B", "B"}, {"CH", "CH"}, {"D", "D"}, {"DH", "DH"}, {"EH", "EH"}, {"ER", "ER"},
    {"EY", "EY"}, {"F", "F"}, {"G", "G"}, {"HH", "H"}, {"IH", "IH"}, {"IY", "IY"},
    {"JH", "J"}, {"K", "K"}, {"L", "L"}, {"M", "M"}, {"N", "N"}, {"NG", "NX"},
    {"OW", "OW"}, {"OY", "OY"}, {"P", "P"}, {"R", "R"}, {"S", "S"}, {"SH", "SH"},
    {"T", "T"}, {"TH", "TH"}, {"UH", "UH"}, {"UW", "UW"}, {"V", "V"}, {"W", "W"},
    {"Y", "Y"}, {"Z", "Z"}, {"ZH", "ZH"},
};

const std::unordered_set<std::string> kVowels = {
    "AA", "AE", "AH", "AO", "AW", "AY", "EH", "ER", "EY", "IH", "IY",
    "OW", "OY", "UH", "UW",
};

} // namespace

bool ensure_loaded() {
    std::lock_guard<std::mutex> lock(g_mu);
    return load_locked();
}

void reload() {
    std::lock_guard<std::mutex> lock(g_mu);
    dct2::close_pack();
    g_table = {};
    g_backend = Backend::None;
    g_using_pack = false;
    g_pack_lang.clear();
    g_pack_tier.clear();
    g_pack_attribution.clear();
    g_pack_name.clear();
    load_locked();
}

void set_blob_path(const std::string& path) {
    std::lock_guard<std::mutex> lock(g_mu);
    g_override = path;
    dct2::close_pack();
    g_table = {};
    g_backend = Backend::None;
    g_using_pack = false;
}

bool loaded() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (!load_locked()) return false;
    return g_backend == Backend::Dct2 ? dct2::loaded() : g_table.loaded;
}

bool empty() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (!load_locked()) return true;
    if (g_backend == Backend::Dct2) return dct2::lemma_count() == 0;
    return g_table.lemma_count == 0;
}

uint32_t lemma_count() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (!load_locked()) return 0;
    if (g_backend == Backend::Dct2) return dct2::lemma_count();
    return g_table.lemma_count;
}

bool using_pack() {
    std::lock_guard<std::mutex> lock(g_mu);
    load_locked();
    return g_using_pack;
}

bool exact_in_pack(const std::string& pack_id, const std::string& lemma, Entry& out) {
    out = {};
    if (pack_id.empty() || !tools::dictionary_packs::pack_installed(pack_id)) return false;
    return dct2::exact_at_path(tools::dictionary_packs::pack_path(pack_id), lemma, out);
}

std::unordered_map<std::string, std::string> translation_index(const std::string& pack_id) {
    if (pack_id.empty() || !tools::dictionary_packs::pack_installed(pack_id)) return {};
    return dct2::translation_index_at_path(tools::dictionary_packs::pack_path(pack_id));
}

std::vector<CrossHit> cross_lookups(const std::string& lemma) {
    std::vector<CrossHit> out;
    const std::string primary = tools::dictionary_packs::load_active_id();
    for (const auto& id : tools::dictionary_lang_prefs::cross_pack_ids()) {
        if (id == primary) continue;
        Entry e;
        if (!exact_in_pack(id, lemma, e)) continue;
        CrossHit hit;
        hit.pack_id = id;
        hit.entry = std::move(e);
        const auto peek = tools::dictionary_packs::peek_header(tools::dictionary_packs::pack_path(id));
        hit.lang = peek.lang;
        hit.name_en = peek.name_en;
        out.push_back(std::move(hit));
    }
    return out;
}

bool exact(const std::string& lemma, Entry& out) {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (!load_locked()) {
            out = {};
            return false;
        }
        if (g_backend == Backend::Dct2) {
            // Release lock before dct2::exact (it takes its own).
        } else {
            out = {};
            if (g_table.lemma_count == 0) return false;
            const std::string key = fold(lemma);
            if (key.empty()) return false;
            const int b = bucket_of(key);
            const Bucket& buck = g_table.buckets[b];
            if (buck.count == 0) return false;
            const int idx = find_exact(g_table, key, buck.start, buck.start + buck.count);
            if (idx < 0) return false;
            const char* lem = lemma_at(g_table, g_table.index[static_cast<size_t>(idx)].lemma_off);
            return decode_entry(g_table, g_table.index[static_cast<size_t>(idx)].record_off, lem, out);
        }
    }
    if (dct2::exact(lemma, out)) return true;
    // Try other search-enabled packs (primary already failed).
    const std::string primary = tools::dictionary_packs::load_active_id();
    for (const auto& id : tools::dictionary_lang_prefs::search_pack_ids()) {
        if (id == primary) continue;
        if (exact_in_pack(id, lemma, out)) return true;
    }
    return false;
}

std::vector<std::string> prefix(const std::string& query, int limit) {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (!load_locked() || limit <= 0) return {};
        if (g_backend == Backend::Dct2) {
            // fall through
        } else {
            std::vector<std::string> out;
            if (g_table.lemma_count == 0) return out;
            const std::string key = fold(query);
            if (key.empty()) return out;
            const int b = bucket_of(key);
            const Bucket& buck = g_table.buckets[b];
            if (buck.count == 0) return out;
            uint32_t i = lower_bound_prefix(g_table, key, buck.start, buck.start + buck.count);
            const uint32_t end = buck.start + buck.count;
            for (; i < end && static_cast<int>(out.size()) < limit; ++i) {
                const char* lem = lemma_at(g_table, g_table.index[i].lemma_off);
                const std::string folded = fold(lem);
                if (folded.size() < key.size() || folded.compare(0, key.size(), key) != 0) break;
                out.emplace_back(lem);
            }
            return out;
        }
    }
    std::vector<std::string> out = dct2::prefix(query, limit);
    const auto search_ids = tools::dictionary_lang_prefs::search_pack_ids();
    if (search_ids.size() <= 1) return out;
    std::unordered_set<std::string> seen;
    for (const auto& w : out) seen.insert(fold_key(w));
    const std::string primary = tools::dictionary_packs::load_active_id();
    for (const auto& id : search_ids) {
        if (id == primary) continue;
        if (static_cast<int>(out.size()) >= limit) break;
        auto more = dct2::prefix_at_path(tools::dictionary_packs::pack_path(id), query,
                                         limit - static_cast<int>(out.size()));
        for (auto& w : more) {
            if (!seen.insert(fold_key(w)).second) continue;
            out.push_back(std::move(w));
            if (static_cast<int>(out.size()) >= limit) break;
        }
    }
    return out;
}

std::vector<std::string> suggest(const std::string& query, int limit) {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (!load_locked() || limit <= 0) return {};
        if (g_backend == Backend::Dct2) {
            // fall through
        } else {
            std::vector<std::string> out;
            if (g_table.lemma_count == 0) return out;
            const std::string key = fold(query);
            if (key.empty()) return out;

            const int max_d = key.size() <= 4 ? 1 : 2;
            struct Cand {
                int dist;
                std::string lemma;
            };
            std::vector<Cand> cands;

            auto consider_range = [&](uint32_t lo, uint32_t hi) {
                for (uint32_t i = lo; i < hi; ++i) {
                    const char* lem = lemma_at(g_table, g_table.index[i].lemma_off);
                    const std::string folded = fold(lem);
                    const int d = edit_distance(key, folded, max_d);
                    if (d <= max_d && d > 0) cands.push_back({d, lem});
                }
            };

            const int b = bucket_of(key);
            const Bucket& buck = g_table.buckets[b];
            consider_range(buck.start, buck.start + buck.count);

            if (static_cast<int>(cands.size()) < limit) {
                uint32_t lo = buck.start > static_cast<uint32_t>(kSuggestScanExtra)
                                  ? buck.start - static_cast<uint32_t>(kSuggestScanExtra)
                                  : 0;
                uint32_t hi = std::min(g_table.lemma_count,
                                       buck.start + buck.count + static_cast<uint32_t>(kSuggestScanExtra));
                if (lo < buck.start) consider_range(lo, buck.start);
                if (hi > buck.start + buck.count) consider_range(buck.start + buck.count, hi);
            }

            std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
                if (a.dist != b.dist) return a.dist < b.dist;
                return a.lemma < b.lemma;
            });
            std::unordered_set<std::string> seen;
            for (const auto& c : cands) {
                if (!seen.insert(fold(c.lemma)).second) continue;
                out.push_back(c.lemma);
                if (static_cast<int>(out.size()) >= limit) break;
            }
            return out;
        }
    }
    return dct2::suggest(query, limit);
}

std::vector<std::string> lemmas_by_freq(uint32_t max_rank, char pos_or_0, int limit) {
    if (!using_pack()) return {};
    return dct2::lemmas_by_freq(max_rank, pos_or_0, limit);
}

std::vector<std::string> lemmas_by_freq_in_pack(const std::string& pack_id, uint32_t max_rank,
                                                char pos_or_0, int limit) {
    if (pack_id.empty() || !tools::dictionary_packs::pack_installed(pack_id)) return {};
    return dct2::lemmas_by_freq_at_path(tools::dictionary_packs::pack_path(pack_id), max_rank,
                                        pos_or_0, limit);
}

std::string arpa_to_respelling(const std::vector<std::string>& phones) {
    // Break before each new vowel; move the preceding consonant fragment to the
    // new syllable onset (AE1 M B ER0 → AM-ber).
    std::vector<std::string> syllables;
    std::vector<std::string> cur;
    int cur_stress = 0;
    bool cur_has_vowel = false;

    auto flush = [&](std::vector<std::string> carry = {}) {
        if (!cur.empty()) {
            std::string piece;
            for (const auto& p : cur) piece += p;
            if (cur_stress == 1) {
                for (char& c : piece) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
            // Unstressed syllables stay lowercase (AM-ber).
            syllables.push_back(std::move(piece));
        }
        cur = std::move(carry);
        cur_stress = 0;
        cur_has_vowel = false;
    };

    for (const auto& ph : phones) {
        if (ph.empty()) continue;
        int stress = 0;
        std::string base = ph;
        if (std::isdigit(static_cast<unsigned char>(ph.back()))) {
            stress = ph.back() - '0';
            base.pop_back();
        }
        auto it = kArpaSpell.find(base);
        const std::string spell = it != kArpaSpell.end() ? it->second : fold(base);
        const bool is_vowel = kVowels.count(base) != 0;
        if (is_vowel && cur_has_vowel) {
            std::vector<std::string> carry;
            if (!cur.empty()) {
                carry.push_back(cur.back());
                cur.pop_back();
            }
            flush(std::move(carry));
        }
        if (is_vowel) {
            cur_stress = std::max(cur_stress, stress);
            cur_has_vowel = true;
        }
        cur.push_back(spell);
    }
    flush();
    std::string out;
    for (size_t i = 0; i < syllables.size(); ++i) {
        if (i) out.push_back('-');
        out += syllables[i];
    }
    return out;
}

std::string arpa_to_sam(const std::vector<std::string>& phones) {
    std::string out;
    for (const auto& ph : phones) {
        if (ph.empty()) continue;
        std::string base = ph;
        char stress = 0;
        if (std::isdigit(static_cast<unsigned char>(ph.back()))) {
            stress = ph.back();
            base.pop_back();
        }
        auto it = kArpaSam.find(base);
        if (it == kArpaSam.end()) return {};
        if (!out.empty()) out.push_back(' ');
        out += it->second;
        if (stress && stress != '0') out.push_back(stress);
    }
    return out;
}

bool read_recent_file(std::string& query, std::vector<std::string>& items) {
    query.clear();
    items.clear();
    std::ifstream in(recent_path());
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string raw = ss.str();
    size_t i = 0;
    skip_ws(raw, i);
    if (i < raw.size() && raw[i] == '[') {
        items = load_string_array(recent_path());
        return true;
    }
    if (i >= raw.size() || raw[i] != '{') return false;
    ++i;
    while (i < raw.size()) {
        skip_ws(raw, i);
        if (i < raw.size() && raw[i] == '}') break;
        std::string key;
        if (!json_unescape(raw, i, key)) break;
        skip_ws(raw, i);
        if (i >= raw.size() || raw[i] != ':') break;
        ++i;
        skip_ws(raw, i);
        if (key == "query") {
            if (!json_unescape(raw, i, query)) break;
        } else if (key == "items") {
            if (i >= raw.size() || raw[i] != '[') break;
            ++i;
            while (i < raw.size()) {
                skip_ws(raw, i);
                if (i < raw.size() && raw[i] == ']') {
                    ++i;
                    break;
                }
                std::string item;
                if (!json_unescape(raw, i, item)) break;
                items.push_back(std::move(item));
                skip_ws(raw, i);
                if (i < raw.size() && raw[i] == ',') {
                    ++i;
                    continue;
                }
            }
        } else {
            // Skip unknown value (string or array).
            if (i < raw.size() && raw[i] == '"') {
                std::string discard;
                if (!json_unescape(raw, i, discard)) break;
            } else if (i < raw.size() && raw[i] == '[') {
                int depth = 1;
                ++i;
                while (i < raw.size() && depth) {
                    if (raw[i] == '[') ++depth;
                    else if (raw[i] == ']') --depth;
                    ++i;
                }
            } else {
                break;
            }
        }
        skip_ws(raw, i);
        if (i < raw.size() && raw[i] == ',') {
            ++i;
            continue;
        }
    }
    return true;
}

bool write_recent_file(const std::string& query, const std::vector<std::string>& items) {
    std::ofstream out(recent_path(), std::ios::trunc);
    if (!out) return false;
    out << "{\n  \"query\":\"" << json_escape(query) << "\",\n  \"items\":[\n";
    for (size_t i = 0; i < items.size(); ++i) {
        out << "    \"" << json_escape(items[i]) << '"';
        if (i + 1 < items.size()) out << ',';
        out << '\n';
    }
    out << "  ]\n}\n";
    return true;
}

std::vector<std::string> load_recent() {
    std::string query;
    std::vector<std::string> items;
    read_recent_file(query, items);
    return items;
}

void remember_lookup(const std::string& lemma) {
    if (lemma.empty()) return;
    std::string query;
    std::vector<std::string> items;
    read_recent_file(query, items);
    const std::string key = fold(lemma);
    items.erase(std::remove_if(items.begin(), items.end(),
                               [&](const std::string& s) { return fold(s) == key; }),
                items.end());
    items.insert(items.begin(), lemma);
    if (static_cast<int>(items.size()) > kMaxRecent) items.resize(static_cast<size_t>(kMaxRecent));
    write_recent_file(query, items);
}

std::string load_last_query() {
    std::string query;
    std::vector<std::string> items;
    read_recent_file(query, items);
    return query;
}

void save_last_query(const std::string& query) {
    std::string unused;
    std::vector<std::string> items;
    read_recent_file(unused, items);
    write_recent_file(query, items);
}

std::vector<std::string> load_bookmarks() { return load_string_array(bookmarks_path()); }

bool is_bookmarked(const std::string& lemma) {
    const std::string key = fold(lemma);
    for (const auto& b : load_bookmarks()) {
        if (fold(b) == key) return true;
    }
    return false;
}

void add_bookmark(const std::string& lemma) {
    if (lemma.empty()) return;
    auto items = load_bookmarks();
    const std::string key = fold(lemma);
    for (const auto& b : items) {
        if (fold(b) == key) return;
    }
    items.push_back(lemma);
    write_string_array(bookmarks_path(), items);
}

void remove_bookmark(const std::string& lemma) {
    auto items = load_bookmarks();
    const std::string key = fold(lemma);
    const auto n = items.size();
    items.erase(std::remove_if(items.begin(), items.end(),
                               [&](const std::string& s) { return fold(s) == key; }),
                items.end());
    if (items.size() != n) write_string_array(bookmarks_path(), items);
}

std::string license_path_hint() {
    const char* cands[] = {
        "/usr/share/doc/kvxputerzero/wordnet-license.txt",
        "/usr/local/share/doc/kvxputerzero/wordnet-license.txt",
    };
    for (const char* p : cands) {
        std::ifstream in(p);
        if (in) return p;
    }
    // Build-tree sibling of the blob, when present.
    if (DICT_BLOB_BUILD_PATH[0]) {
        std::string blob = DICT_BLOB_BUILD_PATH;
        const auto slash = blob.find_last_of('/');
        if (slash != std::string::npos) {
            std::string lic = blob.substr(0, slash + 1) + "wordnet-license.txt";
            std::ifstream in(lic);
            if (in) return lic;
        }
    }
    return "wordnet-license.txt";
}

std::string credit_title() {
    ensure_loaded();
    if (using_pack()) {
        std::lock_guard<std::mutex> lock(g_mu);
        return g_pack_name.empty() ? "Dictionary pack" : g_pack_name;
    }
    return "WordNet";
}

std::string credit_body() {
    ensure_loaded();
    if (using_pack()) {
        std::lock_guard<std::mutex> lock(g_mu);
        if (!g_pack_attribution.empty()) return g_pack_attribution;
        return "Language pack attribution unavailable.";
    }
    const std::string path = license_path_hint();
    std::string body = "Princeton WordNet 3.0\n\nLicense:\n";
    body += path;
    body += "\n\nPronunciations from the CMU Pronouncing Dictionary when available.";
    return body;
}

std::string active_lang_code() {
    ensure_loaded();
    std::lock_guard<std::mutex> lock(g_mu);
    return g_pack_lang;
}

std::string active_tier_name() {
    ensure_loaded();
    std::lock_guard<std::mutex> lock(g_mu);
    return g_pack_tier;
}

std::string fold_key(const std::string& s) { return dct2::fold_key(s); }

} // namespace tools::dictionary

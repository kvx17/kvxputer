#include "dictionary_dct2.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace tools::dictionary::dct2 {
namespace {

constexpr uint32_t kMaxLemmas = 200000;
constexpr int kSuggestScanExtra = 256;

#pragma pack(push, 1)
struct IndexRow {
    uint32_t key_off;
    uint32_t entry_off;
};
#pragma pack(pop)

struct Table {
    bool loaded{false};
    int fd{-1};
    const uint8_t* map{nullptr};
    size_t map_size{0};
    uint16_t header_bytes{0};
    uint32_t word_count{0};
    uint32_t pool_off{0};
    uint32_t pool_bytes{0};
    uint32_t index_off{0};
    uint32_t entries_off{0};
    std::vector<IndexRow> index; // only the index is copied to RAM
    PackMeta meta;
};

Table g;
std::mutex g_mu;

// Latin-1 / Latin Extended-A bases used by Spanish and Slovak.
void fill_fold_map(std::unordered_map<uint32_t, char>& m) {
    auto add = [&](const char32_t* chars, char base) {
        for (const char32_t* p = chars; *p; ++p) m[static_cast<uint32_t>(*p)] = base;
    };
    add(U"ÀÁÂÃÄÅĀĂĄàáâãäåāăą", 'a');
    add(U"ÇĆĈĊČçćĉċč", 'c');
    add(U"ĎĐďđ", 'd');
    add(U"ÈÉÊËĒĔĖĘĚèéêëēĕėęě", 'e');
    add(U"ĜĞĠĢĝğġģ", 'g');
    add(U"ĤĦĥħ", 'h');
    add(U"ÌÍÎÏĨĪĬĮİìíîïĩīĭįı", 'i');
    add(U"Ĵĵ", 'j');
    add(U"Ķķ", 'k');
    add(U"ĹĻĽĿŁĺļľŀł", 'l');
    add(U"ÑŃŅŇŊñńņňŋ", 'n');
    add(U"ÒÓÔÕÖØŌŎŐòóôõöøōŏő", 'o');
    add(U"ŔŖŘŕŗř", 'r');
    add(U"ŚŜŞŠśŝşš", 's');
    add(U"ŢŤŦţťŧ", 't');
    add(U"ÙÚÛÜŨŪŬŮŰŲùúûüũūŭůűų", 'u');
    add(U"Ŵŵ", 'w');
    add(U"ÝŸŶýÿŷ", 'y');
    add(U"ŹŻŽźżž", 'z');
}

const std::unordered_map<uint32_t, char>& fold_map() {
    static std::unordered_map<uint32_t, char> m = [] {
        std::unordered_map<uint32_t, char> out;
        fill_fold_map(out);
        return out;
    }();
    return m;
}

bool utf8_next(const std::string& s, size_t& i, uint32_t& cp) {
    if (i >= s.size()) return false;
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
        cp = c;
        ++i;
        return true;
    }
    if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
        cp = (c & 0x1Fu) << 6 | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
        i += 2;
        return true;
    }
    if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
        cp = (c & 0x0Fu) << 12 | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6 |
             (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
        i += 3;
        return true;
    }
    if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
        cp = (c & 0x07u) << 18 | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12 |
             (static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6 |
             (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
        i += 4;
        return true;
    }
    ++i;
    return false;
}

std::string pool_str(const Table& t, uint32_t rel) {
    if (rel == 0 || rel >= t.pool_bytes || !t.map) return {};
    const char* p = reinterpret_cast<const char*>(t.map + t.pool_off + rel);
    const char* end = reinterpret_cast<const char*>(t.map + t.pool_off + t.pool_bytes);
    const char* z = p;
    while (z < end && *z) ++z;
    return std::string(p, static_cast<size_t>(z - p));
}

std::string cstr_field(const uint8_t* p, size_t n) {
    size_t i = 0;
    while (i < n && p[i]) ++i;
    return std::string(reinterpret_cast<const char*>(p), i);
}

void unmap_table(Table& t) {
    if (t.map && t.map_size) {
        ::munmap(const_cast<uint8_t*>(t.map), t.map_size);
    }
    if (t.fd >= 0) ::close(t.fd);
    t = {};
}

void unmap_locked() { unmap_table(g); }

bool map_table(const std::string& path, Table& next) {
    next = {};
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st {};
    if (::fstat(fd, &st) != 0 || st.st_size < 117) {
        ::close(fd);
        return false;
    }
    void* map = ::mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
    if (map == MAP_FAILED) {
        ::close(fd);
        return false;
    }
    const auto* data = static_cast<const uint8_t*>(map);
    const size_t n = static_cast<size_t>(st.st_size);
    if (std::memcmp(data, "DCT2", 4) != 0) {
        ::munmap(map, n);
        ::close(fd);
        return false;
    }
    uint16_t schema = 0, header_bytes = 0;
    std::memcpy(&schema, data + 4, 2);
    std::memcpy(&header_bytes, data + 6, 2);
    if (schema != 1 || header_bytes > n || header_bytes < 117) {
        ::munmap(map, n);
        ::close(fd);
        return false;
    }
    next.fd = fd;
    next.map = data;
    next.map_size = n;
    next.header_bytes = header_bytes;
    std::memcpy(&next.meta.pack_version, data + 8, 4);
    std::memcpy(&next.word_count, data + 12, 4);
    next.meta.word_count = next.word_count;
    next.meta.tier = data[16];
    next.meta.lang = cstr_field(data + 21, 8);
    next.meta.translation_lang = cstr_field(data + 29, 8);
    next.meta.name_en = cstr_field(data + 37, 32);
    next.meta.name_native = cstr_field(data + 69, 32);
    std::memcpy(&next.index_off, data + 101, 4);
    std::memcpy(&next.pool_off, data + 105, 4);
    std::memcpy(&next.pool_bytes, data + 109, 4);
    std::memcpy(&next.entries_off, data + 113, 4);

    size_t off = 117;
    if (off >= header_bytes) {
        unmap_table(next);
        return false;
    }
    const uint8_t src_count = data[off++];
    for (uint8_t s = 0; s < src_count; ++s) {
        if (off + 3 > header_bytes) {
            unmap_table(next);
            return false;
        }
        ++off;
        uint16_t slen = 0;
        std::memcpy(&slen, data + off, 2);
        off += 2 + slen;
        if (off > header_bytes) {
            unmap_table(next);
            return false;
        }
    }
    if (off + 2 > header_bytes) {
        unmap_table(next);
        return false;
    }
    uint16_t alen = 0;
    std::memcpy(&alen, data + off, 2);
    off += 2;
    if (off + alen > header_bytes) {
        unmap_table(next);
        return false;
    }
    next.meta.attribution.assign(reinterpret_cast<const char*>(data + off), alen);

    if (next.word_count > kMaxLemmas) {
        unmap_table(next);
        return false;
    }
    const size_t index_bytes = static_cast<size_t>(next.word_count) * sizeof(IndexRow);
    if (next.index_off + index_bytes > n || next.pool_off + next.pool_bytes > n) {
        unmap_table(next);
        return false;
    }
    next.index.resize(next.word_count);
    if (next.word_count) {
        std::memcpy(next.index.data(), data + next.index_off, index_bytes);
    }
    next.loaded = true;
    return true;
}

bool decode_entry_at(const Table& t, uint32_t entry_off, Entry& out) {
    if (!t.map || entry_off >= t.map_size) return false;
    size_t i = entry_off;
    auto need = [&](size_t n) { return i + n <= t.map_size; };
    if (!need(16)) return false;
    uint32_t display_off, pron_off, sam_off, freq;
    std::memcpy(&display_off, t.map + i, 4);
    std::memcpy(&pron_off, t.map + i + 4, 4);
    std::memcpy(&sam_off, t.map + i + 8, 4);
    std::memcpy(&freq, t.map + i + 12, 4);
    i += 16;
    if (!need(4)) return false;
    const uint8_t sense_count = t.map[i];
    const uint8_t translation_count = t.map[i + 1];
    i += 4;
    out = {};
    out.lemma = pool_str(t, display_off);
    out.pronunciation = pool_str(t, pron_off);
    out.sam_phonemes = pool_str(t, sam_off);
    out.frequency_rank = freq;
    out.senses.reserve(sense_count);
    for (uint8_t s = 0; s < sense_count; ++s) {
        if (!need(2 + 8)) return false;
        const uint8_t pos = t.map[i];
        const uint8_t syn_count = t.map[i + 1];
        i += 2;
        uint32_t def_off = 0, ex_off = 0;
        std::memcpy(&def_off, t.map + i, 4);
        std::memcpy(&ex_off, t.map + i + 4, 4);
        i += 8;
        Sense sense;
        sense.pos = static_cast<Pos>(pos);
        sense.definition = pool_str(t, def_off);
        sense.example = pool_str(t, ex_off);
        for (uint8_t k = 0; k < syn_count; ++k) {
            if (!need(4)) return false;
            uint32_t o = 0;
            std::memcpy(&o, t.map + i, 4);
            i += 4;
            sense.synonyms.push_back(pool_str(t, o));
        }
        out.senses.push_back(std::move(sense));
    }
    if (translation_count) {
        if (!need(4)) return false;
        uint32_t toff = 0;
        std::memcpy(&toff, t.map + i, 4);
        const std::string tr = pool_str(t, toff);
        if (!tr.empty()) out.translations.push_back(tr);
    }
    return !out.lemma.empty();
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
            cur[static_cast<size_t>(j)] = std::min({prev[static_cast<size_t>(j)] + 1,
                                                   cur[static_cast<size_t>(j - 1)] + 1,
                                                   prev[static_cast<size_t>(j - 1)] + cost});
            row_min = std::min(row_min, cur[static_cast<size_t>(j)]);
        }
        if (row_min > max_d) return max_d + 1;
        prev.swap(cur);
    }
    return prev[static_cast<size_t>(m)];
}

} // namespace

std::string fold_key(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    const auto& m = fold_map();
    size_t i = 0;
    uint32_t cp = 0;
    while (utf8_next(s, i, cp)) {
        if (cp < 128) {
            const unsigned char c = static_cast<unsigned char>(cp);
            if (std::isalpha(c) || std::isdigit(c) || c == '\'' || c == '-') {
                out.push_back(static_cast<char>(std::tolower(c)));
            }
            continue;
        }
        auto it = m.find(cp);
        if (it != m.end()) out.push_back(it->second);
    }
    return out;
}

bool open_pack(const std::string& path) {
    std::lock_guard<std::mutex> lock(g_mu);
    Table next;
    if (!map_table(path, next)) return false;
    unmap_locked();
    g = std::move(next);
    return true;
}

bool exact_at_path(const std::string& path, const std::string& lemma, Entry& out) {
    out = {};
    Table t;
    if (!map_table(path, t) || !t.loaded || t.word_count == 0) return false;
    const std::string key = fold_key(lemma);
    if (key.empty()) {
        unmap_table(t);
        return false;
    }
    uint32_t lo = 0, hi = t.word_count;
    bool ok = false;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        const std::string mid_key = pool_str(t, t.index[mid].key_off);
        if (mid_key < key) lo = mid + 1;
        else if (mid_key > key) hi = mid;
        else {
            ok = decode_entry_at(t, t.index[mid].entry_off, out);
            break;
        }
    }
    unmap_table(t);
    return ok;
}

std::vector<std::string> prefix_at_path(const std::string& path, const std::string& query, int limit) {
    std::vector<std::string> out;
    if (limit <= 0) return out;
    Table t;
    if (!map_table(path, t) || !t.loaded || t.word_count == 0) return out;
    const std::string key = fold_key(query);
    if (key.empty()) {
        unmap_table(t);
        return out;
    }
    uint32_t lo = 0, hi = t.word_count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        const std::string mid_key = pool_str(t, t.index[mid].key_off);
        if (mid_key < key) lo = mid + 1;
        else hi = mid;
    }
    for (uint32_t i = lo; i < t.word_count && static_cast<int>(out.size()) < limit; ++i) {
        const std::string mid_key = pool_str(t, t.index[i].key_off);
        if (mid_key.size() < key.size() || mid_key.compare(0, key.size(), key) != 0) break;
        Entry e;
        if (decode_entry_at(t, t.index[i].entry_off, e)) out.push_back(e.lemma);
    }
    unmap_table(t);
    return out;
}

void close_pack() {
    std::lock_guard<std::mutex> lock(g_mu);
    unmap_locked();
}

bool loaded() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g.loaded;
}

uint32_t lemma_count() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g.word_count;
}

PackMeta meta() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g.meta;
}

bool exact(const std::string& lemma, Entry& out) {
    std::lock_guard<std::mutex> lock(g_mu);
    out = {};
    if (!g.loaded || g.word_count == 0) return false;
    const std::string key = fold_key(lemma);
    if (key.empty()) return false;
    uint32_t lo = 0, hi = g.word_count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        const std::string mid_key = pool_str(g, g.index[mid].key_off);
        if (mid_key < key) lo = mid + 1;
        else if (mid_key > key) hi = mid;
        else return decode_entry_at(g, g.index[mid].entry_off, out);
    }
    return false;
}

std::vector<std::string> prefix(const std::string& query, int limit) {
    std::vector<std::string> out;
    if (limit <= 0) return out;
    std::lock_guard<std::mutex> lock(g_mu);
    if (!g.loaded || g.word_count == 0) return out;
    const std::string key = fold_key(query);
    if (key.empty()) return out;
    uint32_t lo = 0, hi = g.word_count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        const std::string mid_key = pool_str(g, g.index[mid].key_off);
        if (mid_key < key) lo = mid + 1;
        else hi = mid;
    }
    for (uint32_t i = lo; i < g.word_count && static_cast<int>(out.size()) < limit; ++i) {
        const std::string mid_key = pool_str(g, g.index[i].key_off);
        if (mid_key.size() < key.size() || mid_key.compare(0, key.size(), key) != 0) break;
        Entry e;
        if (decode_entry_at(g, g.index[i].entry_off, e)) out.push_back(e.lemma);
    }
    return out;
}

std::vector<std::string> suggest(const std::string& query, int limit) {
    std::vector<std::string> out;
    if (limit <= 0) return out;
    std::lock_guard<std::mutex> lock(g_mu);
    if (!g.loaded || g.word_count == 0) return out;
    const std::string key = fold_key(query);
    if (key.empty()) return out;
    const int max_d = key.size() <= 4 ? 1 : 2;

    uint32_t lo = 0, hi = g.word_count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        const std::string mid_key = pool_str(g, g.index[mid].key_off);
        if (mid_key < key) lo = mid + 1;
        else hi = mid;
    }
    const uint32_t start =
        lo > static_cast<uint32_t>(kSuggestScanExtra) ? lo - static_cast<uint32_t>(kSuggestScanExtra) : 0;
    const uint32_t end = std::min(g.word_count, lo + static_cast<uint32_t>(kSuggestScanExtra));

    struct Cand {
        int dist;
        std::string lemma;
    };
    std::vector<Cand> cands;
    for (uint32_t i = start; i < end; ++i) {
        const std::string mid_key = pool_str(g, g.index[i].key_off);
        const int d = edit_distance(key, mid_key, max_d);
        if (d <= max_d && d > 0) {
            Entry e;
            if (decode_entry_at(g, g.index[i].entry_off, e)) cands.push_back({d, e.lemma});
        }
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
        if (a.dist != b.dist) return a.dist < b.dist;
        return a.lemma < b.lemma;
    });
    std::unordered_set<std::string> seen;
    for (const auto& c : cands) {
        if (!seen.insert(fold_key(c.lemma)).second) continue;
        out.push_back(c.lemma);
        if (static_cast<int>(out.size()) >= limit) break;
    }
    return out;
}

std::vector<std::string> collect_lemmas_by_freq(const Table& t, uint32_t max_rank, char pos_or_0,
                                                int limit) {
    std::vector<std::string> out;
    if (!t.loaded) return out;
    for (uint32_t i = 0; i < t.word_count; ++i) {
        Entry e;
        if (!decode_entry_at(t, t.index[i].entry_off, e)) continue;
        if (max_rank && e.frequency_rank && e.frequency_rank > max_rank) continue;
        if (pos_or_0) {
            bool ok = false;
            for (const auto& s : e.senses) {
                if (static_cast<char>(s.pos) == pos_or_0) {
                    ok = true;
                    break;
                }
            }
            if (!ok) continue;
        }
        out.push_back(e.lemma);
        if (limit > 0 && static_cast<int>(out.size()) >= limit) break;
    }
    return out;
}

std::vector<std::string> lemmas_by_freq(uint32_t max_rank, char pos_or_0, int limit) {
    std::lock_guard<std::mutex> lock(g_mu);
    return collect_lemmas_by_freq(g, max_rank, pos_or_0, limit);
}

std::vector<std::string> lemmas_by_freq_at_path(const std::string& path, uint32_t max_rank,
                                                char pos_or_0, int limit) {
    Table t;
    if (!map_table(path, t) || !t.loaded) return {};
    auto out = collect_lemmas_by_freq(t, max_rank, pos_or_0, limit);
    unmap_table(t);
    return out;
}

std::unordered_map<std::string, std::string> translation_index_at_path(const std::string& path) {
    std::unordered_map<std::string, std::string> out;
    Table t;
    if (!map_table(path, t) || !t.loaded) return out;
    out.reserve(static_cast<size_t>(t.word_count) / 2 + 8);
    for (uint32_t i = 0; i < t.word_count; ++i) {
        Entry e;
        if (!decode_entry_at(t, t.index[i].entry_off, e)) continue;
        if (e.translations.empty() || e.lemma.empty()) continue;
        const std::string k = fold_key(e.translations.front());
        if (k.empty()) continue;
        // First lemma wins for a given gloss.
        out.emplace(k, e.lemma);
    }
    unmap_table(t);
    return out;
}

} // namespace tools::dictionary::dct2

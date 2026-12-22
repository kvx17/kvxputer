#include "dictionary_lang_prefs.h"

#include "dictionary_packs.h"
#include "user_paths.h"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace tools::dictionary_lang_prefs {
namespace {

std::string path() { return tools::data_dir("dictionary") + "/lang_prefs.json"; }

std::string escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(c);
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string read_all() {
    std::ifstream in(path());
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string find_str_field(const std::string& obj, const char* key) {
    const std::string pat = std::string("\"") + key + "\":\"";
    const auto pos = obj.find(pat);
    if (pos == std::string::npos) return {};
    size_t i = pos + pat.size();
    std::string out;
    while (i < obj.size() && obj[i] != '"') {
        if (obj[i] == '\\' && i + 1 < obj.size()) {
            out.push_back(obj[i + 1]);
            i += 2;
            continue;
        }
        out.push_back(obj[i++]);
    }
    return out;
}

bool find_bool_field(const std::string& obj, const char* key, bool def) {
    const std::string pat = std::string("\"") + key + "\":";
    const auto pos = obj.find(pat);
    if (pos == std::string::npos) return def;
    size_t i = pos + pat.size();
    while (i < obj.size() && obj[i] == ' ') ++i;
    if (obj.compare(i, 4, "true") == 0) return true;
    if (obj.compare(i, 5, "false") == 0) return false;
    return def;
}

PackPref* find_mut(Prefs& p, const std::string& id) {
    for (auto& row : p.packs) {
        if (row.id == id) return &row;
    }
    return nullptr;
}

} // namespace

Prefs load() {
    Prefs p;
    const std::string raw = read_all();
    if (raw.empty()) return p;
    p.flash_a = find_str_field(raw, "flash_a");
    p.flash_b = find_str_field(raw, "flash_b");
    size_t pos = 0;
    while (true) {
        pos = raw.find("{\"id\":\"", pos);
        if (pos == std::string::npos) break;
        const size_t end = raw.find('}', pos);
        if (end == std::string::npos) break;
        const std::string obj = raw.substr(pos, end - pos + 1);
        PackPref row;
        row.id = find_str_field(obj, "id");
        row.search = find_bool_field(obj, "search", false);
        row.cross = find_bool_field(obj, "cross", false);
        if (!row.id.empty()) p.packs.push_back(std::move(row));
        pos = end + 1;
    }
    return p;
}

void save(const Prefs& p) {
    std::ofstream out(path(), std::ios::trunc);
    if (!out) return;
    out << "{\n";
    out << "  \"flash_a\":\"" << escape(p.flash_a) << "\",\n";
    out << "  \"flash_b\":\"" << escape(p.flash_b) << "\",\n";
    out << "  \"packs\":[\n";
    for (size_t i = 0; i < p.packs.size(); ++i) {
        const auto& row = p.packs[i];
        out << "    {\"id\":\"" << escape(row.id) << "\",\"search\":"
            << (row.search ? "true" : "false") << ",\"cross\":"
            << (row.cross ? "true" : "false") << "}";
        if (i + 1 < p.packs.size()) out << ",";
        out << "\n";
    }
    out << "  ]\n}\n";
}

void ensure_pack(const std::string& id) {
    if (id.empty()) return;
    Prefs p = load();
    if (find_mut(p, id)) return;
    PackPref row;
    row.id = id;
    row.search = p.packs.empty(); // first installed pack participates in search
    row.cross = false;
    p.packs.push_back(std::move(row));
    save(p);
}

void remove_pack(const std::string& id) {
    Prefs p = load();
    p.packs.erase(std::remove_if(p.packs.begin(), p.packs.end(),
                                 [&](const PackPref& r) { return r.id == id; }),
                  p.packs.end());
    if (p.flash_a == id) p.flash_a.clear();
    if (p.flash_b == id) p.flash_b.clear();
    save(p);
}

bool get_search(const std::string& id) {
    Prefs p = load();
    if (const auto* row = find_mut(p, id)) return row->search;
    return false;
}

bool get_cross(const std::string& id) {
    Prefs p = load();
    if (const auto* row = find_mut(p, id)) return row->cross;
    return false;
}

bool set_search(const std::string& id, bool on) {
    Prefs p = load();
    auto* row = find_mut(p, id);
    if (!row) {
        ensure_pack(id);
        p = load();
        row = find_mut(p, id);
    }
    if (!row) return false;
    row->search = on;
    save(p);
    return true;
}

bool set_cross(const std::string& id, bool on) {
    Prefs p = load();
    auto* row = find_mut(p, id);
    if (!row) {
        ensure_pack(id);
        p = load();
        row = find_mut(p, id);
    }
    if (!row) return false;
    if (on && !row->cross) {
        int n = 0;
        for (const auto& r : p.packs) {
            if (r.cross) ++n;
        }
        if (n >= kMaxCross) return false;
    }
    row->cross = on;
    save(p);
    return true;
}

std::vector<std::string> search_pack_ids() {
    std::vector<std::string> out;
    for (const auto& r : load().packs) {
        if (r.search && tools::dictionary_packs::pack_installed(r.id)) out.push_back(r.id);
    }
    return out;
}

std::vector<std::string> cross_pack_ids() {
    std::vector<std::string> out;
    for (const auto& r : load().packs) {
        if (r.cross && tools::dictionary_packs::pack_installed(r.id)) out.push_back(r.id);
    }
    return out;
}

void set_flash_pair(const std::string& a, const std::string& b) {
    Prefs p = load();
    p.flash_a = a;
    p.flash_b = b;
    save(p);
}

std::string flash_a() { return load().flash_a; }
std::string flash_b() { return load().flash_b; }

} // namespace tools::dictionary_lang_prefs

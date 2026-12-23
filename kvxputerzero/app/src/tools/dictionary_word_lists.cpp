#include "dictionary_word_lists.h"

#include "i18n.h"

#include "user_paths.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace tools::dictionary_word_lists {
namespace {

std::string path() { return tools::data_dir("dictionary") + "/word_lists.json"; }

std::string escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '"' || c == '\\') {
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

std::string slugify(const std::string& name) {
    std::string out = "custom-";
    for (unsigned char c : name) {
        if (std::isalnum(c)) out.push_back(static_cast<char>(std::tolower(c)));
        else if (c == ' ' || c == '-' || c == '_') out.push_back('-');
        if (out.size() > 40) break;
    }
    if (out == "custom-") out += "list";
    return out;
}

WordList make_builtin(const char* id, const char* name) {
    WordList l;
    l.id = id;
    l.name = name;
    l.builtin = true;
    return l;
}

} // namespace

std::string key(const std::string& lang, const std::string& lemma) {
    return lang + "|" + lemma;
}

void ensure_builtins() {
    auto lists = load_all();
    auto has = [&](const char* id) {
        for (const auto& l : lists) {
            if (l.id == id) return true;
        }
        return false;
    };
    bool changed = false;
    if (!has(kIgnore)) {
        lists.insert(lists.begin(), make_builtin(kIgnore, N_("Don't show again")));
        changed = true;
    }
    if (!has(kLearned)) {
        lists.push_back(make_builtin(kLearned, N_("Learned")));
        changed = true;
    }
    if (!has(kWant)) {
        lists.push_back(make_builtin(kWant, N_("Want to learn")));
        changed = true;
    }
    if (!has(kFavorites)) {
        lists.push_back(make_builtin(kFavorites, N_("Favorites")));
        changed = true;
    }
    if (changed || lists.empty()) save_all(lists);
}

std::vector<WordList> load_all() {
    std::vector<WordList> out;
    const std::string raw = read_all();
    if (raw.empty()) return out;
    size_t pos = 0;
    while (true) {
        pos = raw.find("{\"id\":\"", pos);
        if (pos == std::string::npos) break;
        // Find matching end of this list object — scan for words array then closing.
        const auto words_mark = raw.find("\"words\":[", pos);
        if (words_mark == std::string::npos) break;
        const auto words_end = raw.find(']', words_mark);
        if (words_end == std::string::npos) break;
        const auto obj_end = raw.find('}', words_end);
        if (obj_end == std::string::npos) break;
        const std::string head = raw.substr(pos, words_mark - pos);
        WordList list;
        list.id = find_str_field(head, "id");
        list.name = find_str_field(head, "name");
        list.builtin = find_bool_field(head, "builtin", false);
        size_t wi = words_mark + 9;
        while (wi < words_end) {
            const auto ws = raw.find('{', wi);
            if (ws == std::string::npos || ws >= words_end) break;
            const auto we = raw.find('}', ws);
            if (we == std::string::npos || we > words_end) break;
            const std::string wobj = raw.substr(ws, we - ws + 1);
            WordRef wr;
            wr.lang = find_str_field(wobj, "lang");
            wr.lemma = find_str_field(wobj, "lemma");
            if (!wr.lemma.empty()) list.words.push_back(std::move(wr));
            wi = we + 1;
        }
        if (!list.id.empty()) out.push_back(std::move(list));
        pos = obj_end + 1;
    }
    return out;
}

void save_all(const std::vector<WordList>& lists) {
    std::ofstream out(path(), std::ios::trunc);
    if (!out) return;
    out << "{\n  \"lists\":[\n";
    for (size_t i = 0; i < lists.size(); ++i) {
        const auto& l = lists[i];
        out << "    {\"id\":\"" << escape(l.id) << "\",\"name\":\"" << escape(l.name)
            << "\",\"builtin\":" << (l.builtin ? "true" : "false") << ",\"words\":[";
        for (size_t j = 0; j < l.words.size(); ++j) {
            const auto& w = l.words[j];
            out << "{\"lang\":\"" << escape(w.lang) << "\",\"lemma\":\"" << escape(w.lemma)
                << "\"}";
            if (j + 1 < l.words.size()) out << ",";
        }
        out << "]}";
        if (i + 1 < lists.size()) out << ",";
        out << "\n";
    }
    out << "  ]\n}\n";
}

WordList* find_mut(std::vector<WordList>& lists, const std::string& id) {
    for (auto& l : lists) {
        if (l.id == id) return &l;
    }
    return nullptr;
}

const WordList* find(const std::vector<WordList>& lists, const std::string& id) {
    for (const auto& l : lists) {
        if (l.id == id) return &l;
    }
    return nullptr;
}

bool contains(const std::string& list_id, const std::string& lang, const std::string& lemma) {
    ensure_builtins();
    const auto lists = load_all();
    const auto* l = find(lists, list_id);
    if (!l) return false;
    for (const auto& w : l->words) {
        if (w.lang == lang && w.lemma == lemma) return true;
    }
    return false;
}

bool add_word(const std::string& list_id, const std::string& lang, const std::string& lemma) {
    if (lemma.empty()) return false;
    ensure_builtins();
    auto lists = load_all();
    auto* l = find_mut(lists, list_id);
    if (!l) return false;
    for (const auto& w : l->words) {
        if (w.lang == lang && w.lemma == lemma) return true;
    }
    l->words.push_back({lang, lemma});
    // Moving to learned/ignore removes from want (optional hygiene).
    if (list_id == kLearned || list_id == kIgnore) {
        if (auto* want = find_mut(lists, kWant)) {
            want->words.erase(std::remove_if(want->words.begin(), want->words.end(),
                                             [&](const WordRef& w) {
                                                 return w.lang == lang && w.lemma == lemma;
                                             }),
                              want->words.end());
        }
    }
    save_all(lists);
    return true;
}

bool remove_word(const std::string& list_id, const std::string& lang, const std::string& lemma) {
    ensure_builtins();
    auto lists = load_all();
    auto* l = find_mut(lists, list_id);
    if (!l) return false;
    const auto before = l->words.size();
    l->words.erase(std::remove_if(l->words.begin(), l->words.end(),
                                  [&](const WordRef& w) {
                                      return w.lang == lang && w.lemma == lemma;
                                  }),
                   l->words.end());
    if (l->words.size() == before) return false;
    save_all(lists);
    return true;
}

std::string create_list(const std::string& name) {
    if (name.empty()) return {};
    ensure_builtins();
    auto lists = load_all();
    std::string id = slugify(name);
    std::string unique = id;
    int n = 2;
    while (find(lists, unique)) {
        unique = id + "-" + std::to_string(n++);
    }
    WordList l;
    l.id = unique;
    l.name = name;
    l.builtin = false;
    lists.push_back(std::move(l));
    save_all(lists);
    return unique;
}

bool delete_list(const std::string& id) {
    ensure_builtins();
    auto lists = load_all();
    auto* l = find_mut(lists, id);
    if (!l || l->builtin) return false;
    lists.erase(std::remove_if(lists.begin(), lists.end(),
                               [&](const WordList& x) { return x.id == id; }),
                lists.end());
    save_all(lists);
    return true;
}

std::unordered_set<std::string> ignore_keys(const std::string& lang) {
    ensure_builtins();
    std::unordered_set<std::string> out;
    const auto lists = load_all();
    const auto* l = find(lists, kIgnore);
    if (!l) return out;
    for (const auto& w : l->words) {
        if (lang.empty() || w.lang == lang) out.insert(key(w.lang, w.lemma));
    }
    return out;
}

std::unordered_set<std::string> blocked_keys(const std::string& lang) {
    auto out = ignore_keys(lang);
    ensure_builtins();
    const auto lists = load_all();
    const auto* l = find(lists, kLearned);
    if (!l) return out;
    for (const auto& w : l->words) {
        if (lang.empty() || w.lang == lang) out.insert(key(w.lang, w.lemma));
    }
    return out;
}

} // namespace tools::dictionary_word_lists

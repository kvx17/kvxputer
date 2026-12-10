#include "dictionary_flashcards.h"

#include "dictionary.h"
#include "user_paths.h"

#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

namespace tools::dictionary_flashcards {
namespace {

std::string path() { return tools::data_dir("dictionary") + "/flashcards.json"; }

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

// Minimal hand-rolled JSON for this small schema — no new library.
std::string read_all() {
    std::ifstream in(path());
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

int find_int_field(const std::string& obj, const char* key, int def) {
    const std::string pat = std::string("\"") + key + "\":";
    const auto pos = obj.find(pat);
    if (pos == std::string::npos) return def;
    size_t i = pos + pat.size();
    while (i < obj.size() && (obj[i] == ' ')) ++i;
    return static_cast<int>(std::strtol(obj.c_str() + i, nullptr, 10));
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

} // namespace

int today_day() {
    return static_cast<int>(std::time(nullptr) / 86400);
}

DeckSettings load_settings() {
    DeckSettings s;
    s.lang = tools::dictionary::active_lang_code();
    s.tier = tools::dictionary::active_tier_name();
    const std::string raw = read_all();
    if (raw.empty()) return s;
    // settings object at top level
    s.word_cap = find_int_field(raw, "word_cap", s.word_cap);
    s.direction = find_int_field(raw, "direction", s.direction);
    s.pos_filter = find_int_field(raw, "pos_filter", s.pos_filter);
    s.daily_new = find_int_field(raw, "daily_new", s.daily_new);
    s.streak = find_int_field(raw, "streak", s.streak);
    s.last_grade_day = find_int_field(raw, "last_grade_day", s.last_grade_day);
    s.new_today = find_int_field(raw, "new_today", s.new_today);
    s.new_day = find_int_field(raw, "new_day", s.new_day);
    const std::string lang = find_str_field(raw, "lang");
    const std::string tier = find_str_field(raw, "tier");
    if (!lang.empty()) s.lang = lang;
    if (!tier.empty()) s.tier = tier;
    return s;
}

void save_settings(const DeckSettings& s) {
    auto cards = load_cards();
    std::ofstream out(path(), std::ios::trunc);
    if (!out) return;
    out << "{\n";
    out << "  \"lang\":\"" << escape(s.lang) << "\",\n";
    out << "  \"tier\":\"" << escape(s.tier) << "\",\n";
    out << "  \"word_cap\":" << s.word_cap << ",\n";
    out << "  \"direction\":" << s.direction << ",\n";
    out << "  \"pos_filter\":" << s.pos_filter << ",\n";
    out << "  \"daily_new\":" << s.daily_new << ",\n";
    out << "  \"streak\":" << s.streak << ",\n";
    out << "  \"last_grade_day\":" << s.last_grade_day << ",\n";
    out << "  \"new_today\":" << s.new_today << ",\n";
    out << "  \"new_day\":" << s.new_day << ",\n";
    out << "  \"cards\":[\n";
    for (size_t i = 0; i < cards.size(); ++i) {
        const auto& c = cards[i];
        out << "    {\"lang\":\"" << escape(c.lang) << "\",\"tier\":\"" << escape(c.tier)
            << "\",\"lemma\":\"" << escape(c.lemma) << "\",\"box\":" << c.box
            << ",\"due_day\":" << c.due_day << ",\"direction\":" << c.direction
            << ",\"hand\":" << (c.hand_added ? 1 : 0) << "}";
        if (i + 1 < cards.size()) out << ",";
        out << "\n";
    }
    out << "  ]\n}\n";
}

std::vector<CardProgress> load_cards() {
    std::vector<CardProgress> out;
    const std::string raw = read_all();
    if (raw.empty()) return out;
    const auto arr = raw.find("\"cards\":[");
    if (arr == std::string::npos) return out;
    size_t i = arr + 9;
    while (i < raw.size()) {
        const auto obj_start = raw.find('{', i);
        if (obj_start == std::string::npos) break;
        const auto obj_end = raw.find('}', obj_start);
        if (obj_end == std::string::npos) break;
        const std::string obj = raw.substr(obj_start, obj_end - obj_start + 1);
        CardProgress c;
        c.lang = find_str_field(obj, "lang");
        c.tier = find_str_field(obj, "tier");
        c.lemma = find_str_field(obj, "lemma");
        c.box = find_int_field(obj, "box", 1);
        c.due_day = find_int_field(obj, "due_day", 0);
        c.direction = find_int_field(obj, "direction", 0);
        c.hand_added = find_int_field(obj, "hand", 0) != 0;
        if (!c.lemma.empty()) out.push_back(std::move(c));
        i = obj_end + 1;
        if (raw.find('{', i) == std::string::npos) break;
    }
    return out;
}

void save_cards(const std::vector<CardProgress>& cards) {
    DeckSettings s = load_settings();
    std::ofstream out(path(), std::ios::trunc);
    if (!out) return;
    out << "{\n";
    out << "  \"lang\":\"" << escape(s.lang) << "\",\n";
    out << "  \"tier\":\"" << escape(s.tier) << "\",\n";
    out << "  \"word_cap\":" << s.word_cap << ",\n";
    out << "  \"direction\":" << s.direction << ",\n";
    out << "  \"pos_filter\":" << s.pos_filter << ",\n";
    out << "  \"daily_new\":" << s.daily_new << ",\n";
    out << "  \"streak\":" << s.streak << ",\n";
    out << "  \"last_grade_day\":" << s.last_grade_day << ",\n";
    out << "  \"new_today\":" << s.new_today << ",\n";
    out << "  \"new_day\":" << s.new_day << ",\n";
    out << "  \"cards\":[\n";
    for (size_t i = 0; i < cards.size(); ++i) {
        const auto& c = cards[i];
        out << "    {\"lang\":\"" << escape(c.lang) << "\",\"tier\":\"" << escape(c.tier)
            << "\",\"lemma\":\"" << escape(c.lemma) << "\",\"box\":" << c.box
            << ",\"due_day\":" << c.due_day << ",\"direction\":" << c.direction
            << ",\"hand\":" << (c.hand_added ? 1 : 0) << "}";
        if (i + 1 < cards.size()) out << ",";
        out << "\n";
    }
    out << "  ]\n}\n";
}

bool add_lemma_to_deck(const std::string& lemma) {
    if (lemma.empty() || !tools::dictionary::using_pack()) return false;
    const std::string lang = tools::dictionary::active_lang_code();
    const std::string tier = tools::dictionary::active_tier_name();
    auto cards = load_cards();
    for (auto& c : cards) {
        if (c.lang == lang && c.tier == tier && c.lemma == lemma) {
            c.due_day = today_day();
            c.hand_added = true;
            save_cards(cards);
            return true;
        }
    }
    DeckSettings s = load_settings();
    CardProgress c;
    c.lang = lang;
    c.tier = tier;
    c.lemma = lemma;
    c.box = 1;
    c.due_day = today_day();
    c.direction = s.direction;
    c.hand_added = true;
    cards.push_back(std::move(c));
    save_cards(cards);
    return true;
}

} // namespace tools::dictionary_flashcards

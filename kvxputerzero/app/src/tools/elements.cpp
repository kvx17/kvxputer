#include "elements.h"

#define JSMN_STATIC
#include "third_party/jsmn/jsmn.h"
#include "json_scan.h"

#include <cstdio>
#include "i18n.h"

#include <fstream>
#include <sstream>

namespace tools {
namespace {

// Raw token text, or "" for a missing field or a JSON null.
std::string raw_or_empty(const char* js, const jsmntok_t* t, int i) {
    if (i < 0) return {};
    if (t[i].type == JSMN_PRIMITIVE && js[t[i].start] == 'n') return {}; // null
    return std::string(js + t[i].start, static_cast<size_t>(t[i].end - t[i].start));
}

bool prim_is_true(const char* js, const jsmntok_t* t, int i) {
    return i >= 0 && t[i].type == JSMN_PRIMITIVE && js[t[i].start] == 't';
}

std::string join_int_array(const char* js, const jsmntok_t* t, int arr_i) {
    if (arr_i < 0 || t[arr_i].type != JSMN_ARRAY) return {};
    std::string out;
    int j = arr_i + 1;
    for (int m = 0; m < t[arr_i].size; ++m) {
        if (m) out += ", ";
        out += std::string(js + t[j].start, static_cast<size_t>(t[j].end - t[j].start));
        j = json::tok_end(t, j);
    }
    return out;
}

std::string trim_mass(double m) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.4g", m);
    return buf;
}

std::string disp(const std::string& s) { return s.empty() ? tr("unknown") : s; }

std::string with_unit(const std::string& s, const char* unit) {
    return s.empty() ? tr("unknown") : s + " " + unit;
}

std::string phase_name(const std::string& p) {
    return p == "solid" ? tr("solid") : p == "liquid" ? tr("liquid") : p == "gas" ? tr("gas") : tr("unknown");
}

} // namespace

ElementsData load_elements(const std::string& path, std::string& err) {
    ElementsData d;
    std::ifstream in(path);
    if (!in) {
        err = "cannot open " + path;
        return d;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    if (text.empty()) {
        err = "empty " + path;
        return d;
    }

    const int tok_cap = static_cast<int>(text.size() / 2) + 64;
    std::vector<jsmntok_t> tokens(static_cast<size_t>(tok_cap));
    jsmn_parser parser;
    jsmn_init(&parser);
    const int n = jsmn_parse(&parser, text.c_str(), text.size(), tokens.data(),
                             static_cast<unsigned>(tokens.size()));
    if (n < 1 || tokens[0].type != JSMN_OBJECT) {
        err = "parse failed";
        return d;
    }

    const char* js = text.c_str();
    const jsmntok_t* t = tokens.data();

    d.version = json::tok_str(js, t, json::obj_get(js, t, 0, "version"));
    d.source = json::tok_str(js, t, json::obj_get(js, t, 0, "source"));

    const int arr = json::obj_get(js, t, 0, "elements");
    if (arr < 0 || t[arr].type != JSMN_ARRAY) {
        err = "no elements array";
        return d;
    }

    d.items.reserve(static_cast<size_t>(t[arr].size));
    int e = arr + 1;
    for (int m = 0; m < t[arr].size; ++m) {
        Element el;
        el.z = static_cast<int>(json::tok_num(js, t, json::obj_get(js, t, e, "z")));
        el.xpos = static_cast<int>(json::tok_num(js, t, json::obj_get(js, t, e, "xpos")));
        el.ypos = static_cast<int>(json::tok_num(js, t, json::obj_get(js, t, e, "ypos")));
        el.mass = json::tok_num(js, t, json::obj_get(js, t, e, "mass"));
        el.mass_is_most_stable = prim_is_true(js, t, json::obj_get(js, t, e, "mass_is_most_stable"));
        el.radioactive = prim_is_true(js, t, json::obj_get(js, t, e, "radioactive"));
        el.symbol = json::tok_str(js, t, json::obj_get(js, t, e, "symbol"));
        el.name = json::tok_str(js, t, json::obj_get(js, t, e, "name"));
        el.category = json::tok_str(js, t, json::obj_get(js, t, e, "category"));
        el.group = raw_or_empty(js, t, json::obj_get(js, t, e, "group"));
        el.period = raw_or_empty(js, t, json::obj_get(js, t, e, "period"));
        el.block = json::tok_str(js, t, json::obj_get(js, t, e, "block"));
        el.phase = json::tok_str(js, t, json::obj_get(js, t, e, "phase"));
        el.config = json::tok_str(js, t, json::obj_get(js, t, e, "electron_configuration"));
        el.config_noble = json::tok_str(js, t, json::obj_get(js, t, e, "config_noble"));
        el.shells = join_int_array(js, t, json::obj_get(js, t, e, "shells"));
        el.electronegativity = raw_or_empty(js, t, json::obj_get(js, t, e, "electronegativity"));
        el.ionization = raw_or_empty(js, t, json::obj_get(js, t, e, "ionization_kj_mol"));
        el.melt_k = raw_or_empty(js, t, json::obj_get(js, t, e, "melt_k"));
        el.boil_k = raw_or_empty(js, t, json::obj_get(js, t, e, "boil_k"));
        el.density = raw_or_empty(js, t, json::obj_get(js, t, e, "density_g_cm3"));
        el.appearance = json::tok_str(js, t, json::obj_get(js, t, e, "appearance"));
        el.discovered_by = json::tok_str(js, t, json::obj_get(js, t, e, "discovered_by"));
        el.summary = json::tok_str(js, t, json::obj_get(js, t, e, "summary"));
        d.items.push_back(std::move(el));
        e = json::tok_end(t, e);
    }
    return d;
}

namespace {
// Pretty name + muted color per category (dark-theme friendly). Order = legend order.
const std::pair<const char*, std::pair<const char*, uint32_t>> kCategories[] = {
    {"alkali-metal", {N_("Alkali metal"), 0x8A3A3A}},
    {"alkaline-earth-metal", {N_("Alkaline earth"), 0x8A5A2A}},
    {"transition-metal", {N_("Transition metal"), 0x3A5A8A}},
    {"post-transition-metal", {N_("Post-transition"), 0x2F6F6F}},
    {"metalloid", {N_("Metalloid"), 0x3A7A4A}},
    {"nonmetal", {N_("Nonmetal"), 0x6F6F2A}},
    {"noble-gas", {N_("Noble gas"), 0x6A3A7A}},
    {"lanthanide", {N_("Lanthanide"), 0x9A5A2A}},
    {"actinide", {N_("Actinide"), 0x7A4020}},
    {"unknown", {N_("Unknown"), 0x555555}},
};
} // namespace

uint32_t element_color(const std::string& category) {
    for (const auto& c : kCategories)
        if (category == c.first) return c.second.second;
    return 0x555555;
}

std::string category_name(const std::string& category) {
    for (const auto& c : kCategories)
        if (category == c.first) return tr(c.second.first);
    return category;
}

std::vector<std::pair<std::string, uint32_t>> category_legend() {
    std::vector<std::pair<std::string, uint32_t>> out;
    for (const auto& c : kCategories) out.push_back({tr(c.second.first), c.second.second});
    return out;
}

const Element* element_by_z(const ElementsData& d, int z) {
    for (const auto& e : d.items)
        if (e.z == z) return &e;
    return nullptr;
}

std::string elements_table_csv(const ElementsData& d) {
    // The sheet shows the column names translated.
    std::string out = "Z," N_("Symbol") "," N_("Name") ",Mass,Category," N_("Phase") "\n";
    for (const auto& e : d.items) {
        out += std::to_string(e.z);
        out += ',';
        out += e.symbol;
        out += ',';
        out += e.name;
        out += ',';
        out += trim_mass(e.mass);
        out += ',';
        out += category_name(e.category);
        out += ',';
        out += phase_name(e.phase);
        out += '\n';
    }
    return out;
}

std::vector<std::pair<std::string, std::string>> element_fields(const Element& e) {
    std::string mass = trim_mass(e.mass) + " u";
    if (e.mass_is_most_stable) mass = sfmt(tr("%s (most stable isotope)"), mass.c_str());

    std::string gpb = disp(e.group) + " / " + disp(e.period) + " / " + disp(e.block);

    return {
        {N_("Number"), std::to_string(e.z)},
        {N_("Mass"), mass},
        {N_("Category"), category_name(e.category)},
        {N_("Group / Period / Block"), gpb},
        {N_("Phase (STP)"), phase_name(e.phase)},
        {N_("Electron config"), disp(e.config)},
        {N_("Noble-gas"), disp(e.config_noble)},
        {N_("Shells"), disp(e.shells)},
        {N_("Electronegativity"), disp(e.electronegativity)},
        {N_("1st ionization"), with_unit(e.ionization, "kJ/mol")},
        {N_("Melting"), with_unit(e.melt_k, "K")},
        {N_("Boiling"), with_unit(e.boil_k, "K")},
        {N_("Density"), with_unit(e.density, "g/cm3")},
        {N_("Radioactive"), e.radioactive ? tr("yes") : tr("no")},
        {N_("Appearance"), disp(e.appearance)},
        {N_("Discovered"), disp(e.discovered_by)},
        {N_("Summary"), disp(e.summary)},
    };
}

} // namespace tools

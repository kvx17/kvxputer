#include "home_layout.h"

#include "hw_profile.h"
#include "i18n.h"
#include "launch_catalog.h"
#include "../tools/user_paths.h"

#define JSMN_STATIC
#include "../tools/third_party/jsmn/jsmn.h"
#include "../tools/json_scan.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

namespace model {
namespace {

// Unknown ids and channels this device cannot run are dropped from saved layouts.
bool known_channel(const std::string& id) {
    return HomeLayout::catalog_index(id) >= 0 && channel_available(id.c_str());
}

std::vector<std::string> read_string_array(const char* js, const jsmntok_t* t, int arr_i) {
    std::vector<std::string> out;
    if (arr_i < 0 || t[arr_i].type != JSMN_ARRAY) return out;
    int j = arr_i + 1;
    for (int m = 0; m < t[arr_i].size; ++m) {
        if (t[j].type == JSMN_STRING) out.push_back(tools::json::tok_str(js, t, j));
        j = tools::json::tok_end(t, j);
    }
    return out;
}

std::unordered_map<std::string, std::string> read_string_object(const char* js, const jsmntok_t* t,
                                                               int obj_i) {
    std::unordered_map<std::string, std::string> out;
    if (obj_i < 0 || t[obj_i].type != JSMN_OBJECT) return out;
    int j = obj_i + 1;
    for (int m = 0; m < t[obj_i].size; ++m) {
        const int k = j;
        const int v = tools::json::tok_end(t, k);
        if (t[k].type == JSMN_STRING && t[v].type == JSMN_STRING) {
            out[tools::json::tok_str(js, t, k)] = tools::json::tok_str(js, t, v);
        }
        j = tools::json::tok_end(t, v);
    }
    return out;
}

std::int64_t file_mtime_ns(const std::string& path) {
    struct stat st {};
    if (stat(path.c_str(), &st) != 0) return 0;
#if defined(st_mtime)
    // Prefer nanosecond fields when present.
#endif
#if defined(__APPLE__)
    return static_cast<std::int64_t>(st.st_mtimespec.tv_sec) * 1000000000LL +
           static_cast<std::int64_t>(st.st_mtimespec.tv_nsec);
#elif defined(_STATBUF_ST_NSEC) || defined(__linux__)
    return static_cast<std::int64_t>(st.st_mtim.tv_sec) * 1000000000LL +
           static_cast<std::int64_t>(st.st_mtim.tv_nsec);
#else
    return static_cast<std::int64_t>(st.st_mtime) * 1000000000LL;
#endif
}

} // namespace

HomeLayout HomeLayout::catalog_default() {
    HomeLayout L;
    L.cols = HomeGridMetrics::kDefaultCols;
    L.rows = HomeGridMetrics::kDefaultRows;
    L.density = HomeDensity::Auto;
    L.boot = HomeBoot::Last;
    L.last_page = 0;
    L.order.clear();
    L.order.reserve(kChannelCount);
    for (size_t i = 0; i < kChannelCount; ++i) {
        if (channel_available(kChannels[i].id)) L.order.emplace_back(kChannels[i].id);
    }
    L.hidden.clear();
    L.labels.clear();
    L.favorites.clear();
    L.file_present = false;
    L.mtime_ns = 0;
    return L;
}

std::string HomeLayout::layout_path() {
    return tools::data_dir("Favorites") + "/layout.json";
}

std::string HomeLayout::layout_path_display() {
    const std::string path = layout_path();
    const char* home = std::getenv("HOME");
    if (home && home[0] && path.rfind(home, 0) == 0) {
        return std::string("~") + path.substr(std::strlen(home));
    }
    return path;
}

void HomeLayout::normalize() {
    cols = std::clamp(cols, HomeGridMetrics::kMinCols, HomeGridMetrics::kMaxCols);
    rows = std::clamp(rows, HomeGridMetrics::kMinRows, HomeGridMetrics::kMaxRows);

    std::vector<std::string> cleaned;
    cleaned.reserve(kChannelCount);
    std::unordered_set<std::string> seen;
    for (const auto& id : order) {
        if (!known_channel(id) || seen.count(id)) continue;
        seen.insert(id);
        cleaned.push_back(id);
    }
    for (size_t i = 0; i < kChannelCount; ++i) {
        const std::string id = kChannels[i].id;
        if (seen.count(id) || !channel_available(id.c_str())) continue;
        // Insert missing channels at catalog position (e.g. uhf right after rfid),
        // not always at the end of a saved layout.
        size_t insert_at = cleaned.size();
        if (i > 0) {
            const std::string prev = kChannels[i - 1].id;
            for (size_t j = 0; j < cleaned.size(); ++j) {
                if (cleaned[j] == prev) {
                    insert_at = j + 1;
                    break;
                }
            }
        }
        cleaned.insert(cleaned.begin() + static_cast<std::ptrdiff_t>(insert_at), id);
        seen.insert(id);
    }
    // Prefer catalog neighbors for uhf: keep it next to rfid even if an older
    // layout had appended it at the end.
    {
        auto rfid_it = std::find(cleaned.begin(), cleaned.end(), "rfid");
        auto uhf_it = std::find(cleaned.begin(), cleaned.end(), "uhf");
        if (rfid_it != cleaned.end() && uhf_it != cleaned.end()) {
            const auto want = rfid_it + 1;
            if (uhf_it != want) {
                std::string uhf = *uhf_it;
                cleaned.erase(uhf_it);
                rfid_it = std::find(cleaned.begin(), cleaned.end(), "rfid");
                cleaned.insert(rfid_it + 1, std::move(uhf));
            }
        }
    }
    order = std::move(cleaned);

    std::unordered_set<std::string> hid;
    for (const auto& id : hidden) {
        if (known_channel(id)) hid.insert(id);
    }
    hidden = std::move(hid);

    std::unordered_map<std::string, std::string> labs;
    for (const auto& kv : labels) {
        if (!known_channel(kv.first) || kv.second.empty()) continue;
        labs[kv.first] = kv.second;
    }
    labels = std::move(labs);

    std::vector<std::string> favs;
    std::unordered_set<std::string> fav_seen;
    const int cap = slots();
    for (const auto& id : favorites) {
        if (static_cast<int>(favs.size()) >= cap) break;
        if (id.empty() || fav_seen.count(id)) continue;
        if (!find_launch_target(id)) continue;
        fav_seen.insert(id);
        favs.push_back(id);
    }
    favorites = std::move(favs);

    const int pages = channel_page_count();
    if (last_page < 0) last_page = 0;
    if (pages > 0 && last_page >= pages) last_page = pages - 1;
}

std::vector<std::string> HomeLayout::visible_channel_ids() const {
    std::vector<std::string> out;
    out.reserve(order.size());
    for (const auto& id : order) {
        if (!hidden.count(id)) out.push_back(id);
    }
    return out;
}

int HomeLayout::channel_page_count() const {
    const int n = static_cast<int>(visible_channel_ids().size());
    const int s = slots();
    if (s <= 0) return 1;
    return std::max(1, (n + s - 1) / s);
}

int HomeLayout::total_page_count() const {
    return channel_page_count() + (has_favorites_page() ? 1 : 0);
}

int HomeLayout::channel_page_for(int abs_page) const {
    if (has_favorites_page()) {
        if (abs_page <= 0) return -1;
        return abs_page - 1;
    }
    return abs_page;
}

int HomeLayout::absolute_page_for_channel_page(int channel_page) const {
    return channel_page + (has_favorites_page() ? 1 : 0);
}

int HomeLayout::boot_absolute_page() const {
    if (boot == HomeBoot::Favorites && has_favorites_page()) return 0;
    // Always land on the first apps page (ignore last_page from the previous session).
    return absolute_page_for_channel_page(0);
}

bool HomeLayout::is_hidden(const std::string& channel_id) const {
    return hidden.count(channel_id) > 0;
}

void HomeLayout::set_hidden(const std::string& channel_id, bool hide) {
    if (!known_channel(channel_id)) return;
    if (hide) hidden.insert(channel_id);
    else hidden.erase(channel_id);
}

std::string HomeLayout::short_label(const std::string& channel_id, const char* catalog_label) const {
    auto it = labels.find(channel_id);
    if (it != labels.end() && !it->second.empty()) return it->second;
    return catalog_label ? catalog_label : channel_id;
}

bool HomeLayout::is_favorite(const std::string& launch_id) const {
    return std::find(favorites.begin(), favorites.end(), launch_id) != favorites.end();
}

bool HomeLayout::favorites_full() const {
    return static_cast<int>(favorites.size()) >= slots();
}

bool HomeLayout::add_favorite(const std::string& launch_id) {
    if (launch_id.empty() || !find_launch_target(launch_id)) return false;
    if (is_favorite(launch_id)) return false;
    if (favorites_full()) return false;
    favorites.push_back(launch_id);
    return true;
}

bool HomeLayout::remove_favorite(const std::string& launch_id) {
    auto it = std::find(favorites.begin(), favorites.end(), launch_id);
    if (it == favorites.end()) return false;
    favorites.erase(it);
    return true;
}

int HomeLayout::catalog_index(const std::string& channel_id) {
    for (size_t i = 0; i < kChannelCount; ++i) {
        if (channel_id == kChannels[i].id) return static_cast<int>(i);
    }
    return -1;
}

std::string HomeLayout::channel_launch_id(const std::string& channel_id) {
    return std::string("ch:") + channel_id;
}

HomeLayout HomeLayout::load() {
    HomeLayout L = catalog_default();
    const std::string path = layout_path();
    std::ifstream in(path);
    if (!in) return L;

    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    if (text.empty()) return L;

    const int tok_cap = static_cast<int>(text.size() / 2) + 64;
    std::vector<jsmntok_t> tokens(static_cast<size_t>(tok_cap));
    jsmn_parser parser;
    jsmn_init(&parser);
    const int n = jsmn_parse(&parser, text.c_str(), text.size(), tokens.data(),
                             static_cast<unsigned>(tokens.size()));
    if (n < 1 || tokens[0].type != JSMN_OBJECT) return L;

    const char* js = text.c_str();
    const jsmntok_t* t = tokens.data();

    const int v_i = tools::json::obj_get(js, t, 0, "version");
    if (v_i >= 0) L.version = static_cast<int>(tools::json::tok_num(js, t, v_i));

    const int cols_i = tools::json::obj_get(js, t, 0, "cols");
    if (cols_i >= 0) L.cols = static_cast<int>(tools::json::tok_num(js, t, cols_i));
    const int rows_i = tools::json::obj_get(js, t, 0, "rows");
    if (rows_i >= 0) L.rows = static_cast<int>(tools::json::tok_num(js, t, rows_i));

    const int dens_i = tools::json::obj_get(js, t, 0, "density");
    if (dens_i >= 0) L.density = density_from_name(tools::json::tok_str(js, t, dens_i));

    const int boot_i = tools::json::obj_get(js, t, 0, "boot");
    if (boot_i >= 0) L.boot = boot_from_name(tools::json::tok_str(js, t, boot_i));

    const int last_i = tools::json::obj_get(js, t, 0, "last_page");
    if (last_i >= 0) L.last_page = static_cast<int>(tools::json::tok_num(js, t, last_i));

    L.order = read_string_array(js, t, tools::json::obj_get(js, t, 0, "order"));
    {
        auto hid = read_string_array(js, t, tools::json::obj_get(js, t, 0, "hidden"));
        L.hidden = {hid.begin(), hid.end()};
    }
    L.labels = read_string_object(js, t, tools::json::obj_get(js, t, 0, "labels"));
    L.favorites = read_string_array(js, t, tools::json::obj_get(js, t, 0, "favorites"));

    L.file_present = true;
    L.normalize();
    L.mtime_ns = file_mtime_ns(path);
    return L;
}

bool HomeLayout::save() const {
    HomeLayout L = *this;
    L.normalize();
    L.file_present = true;

    const std::string path = layout_path();
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;

    out << "{\n";
    out << "  \"version\": " << L.version << ",\n";
    out << "  \"cols\": " << L.cols << ",\n";
    out << "  \"rows\": " << L.rows << ",\n";
    out << "  \"density\": \"" << density_name(L.density) << "\",\n";
    out << "  \"boot\": \"" << boot_name(L.boot) << "\",\n";
    out << "  \"last_page\": " << L.last_page << ",\n";

    out << "  \"order\": [";
    for (size_t i = 0; i < L.order.size(); ++i) {
        if (i) out << ", ";
        out << "\"" << tools::json::escape(L.order[i]) << "\"";
    }
    out << "],\n";

    out << "  \"hidden\": [";
    {
        size_t i = 0;
        for (const auto& id : L.order) {
            if (!L.hidden.count(id)) continue;
            if (i++) out << ", ";
            out << "\"" << tools::json::escape(id) << "\"";
        }
    }
    out << "],\n";

    out << "  \"labels\": {";
    {
        size_t i = 0;
        for (const auto& id : L.order) {
            auto it = L.labels.find(id);
            if (it == L.labels.end() || it->second.empty()) continue;
            if (i++) out << ", ";
            out << "\"" << tools::json::escape(id) << "\": \"" << tools::json::escape(it->second) << "\"";
        }
    }
    out << "},\n";

    out << "  \"favorites\": [";
    for (size_t i = 0; i < L.favorites.size(); ++i) {
        if (i) out << ", ";
        out << "\"" << tools::json::escape(L.favorites[i]) << "\"";
    }
    out << "]\n";
    out << "}\n";
    return static_cast<bool>(out);
}

const char* density_name(HomeDensity d) {
    switch (d) {
    case HomeDensity::Both: return N_("both");
    case HomeDensity::Icon: return N_("icon");
    case HomeDensity::Label: return N_("label");
    case HomeDensity::Auto:
    default: return N_("auto");
    }
}

HomeDensity density_from_name(const std::string& s) {
    if (s == "both") return HomeDensity::Both;
    if (s == "icon") return HomeDensity::Icon;
    if (s == "label") return HomeDensity::Label;
    return HomeDensity::Auto;
}

const char* boot_name(HomeBoot b) {
    return b == HomeBoot::Favorites ? N_("favorites") : N_("last");
}

HomeBoot boot_from_name(const std::string& s) {
    return s == "favorites" ? HomeBoot::Favorites : HomeBoot::Last;
}

} // namespace model

#pragma once

#include <string>
#include <vector>

namespace tools::dictionary_lang_prefs {

constexpr int kMaxCross = 5;

struct PackPref {
    std::string id; // es-lite
    bool search{false};
    bool cross{false};
};

struct Prefs {
    std::vector<PackPref> packs;
    std::string flash_a; // pack id
    std::string flash_b;
};

Prefs load();
void save(const Prefs& p);

// Ensure an installed pack has a prefs row (defaults: search on for first pack).
void ensure_pack(const std::string& id);
void remove_pack(const std::string& id);

bool get_search(const std::string& id);
bool get_cross(const std::string& id);
// Returns false if cross would exceed kMaxCross.
bool set_search(const std::string& id, bool on);
bool set_cross(const std::string& id, bool on);

std::vector<std::string> search_pack_ids();
std::vector<std::string> cross_pack_ids();

void set_flash_pair(const std::string& a, const std::string& b);
std::string flash_a();
std::string flash_b();

} // namespace tools::dictionary_lang_prefs

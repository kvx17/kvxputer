#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace tools::dictionary_packs {

constexpr int kMinApp = 1;
constexpr int kDictSchema = 1;
constexpr const char* kDefaultIndexUrl =
    "https://kvx17.github.io/kvxputer-dicts/index.json";
// Release asset mirror when Pages is unreachable or stale.
constexpr const char* kFallbackIndexUrl =
    "https://github.com/kvx17/kvxputer-dicts/releases/download/v1/index.json";

struct PackInfo {
    std::string code;
    std::string name_en;
    std::string name_native;
    std::string translation_lang;
    std::string tier; // "lite" | "full"
    uint32_t version{0};
    uint64_t bytes_gz{0};
    uint32_t words{0};
    std::string url;
    std::string sha256;
    std::string licence;
    std::string attribution;
    int dict_schema{0};
    int min_app{0};

    std::string id() const { return code + "-" + tier; } // es-lite
};

struct InstalledPack {
    std::string id; // es-lite
    std::string code;
    std::string tier;
    std::string name_en;
    std::string name_native;
    std::string translation_lang;
    uint32_t version{0};
    uint64_t bytes{0};
    uint32_t words{0};
    std::string attribution;
    bool update_available{false};
};

struct HeaderPeek {
    bool ok{false};
    std::string lang;
    std::string name_en;
    std::string name_native;
    std::string translation_lang;
    uint32_t pack_version{0};
    uint32_t word_count{0};
    uint8_t tier{0};
    std::string attribution;
};

// Paths under ~/kvxputer/dictionary/
std::string dict_dir();
std::string packs_dir();
std::string index_url_path();
std::string index_cache_path();
std::string active_path();
std::string pack_path(const std::string& id);          // …/packs/es-lite.dct2
std::string pack_partial_path(const std::string& id);  // …/es-lite.dct2.gz.partial
std::string pack_tmp_path(const std::string& id);      // …/es-lite.dct2.tmp

std::string load_index_url(); // creates default file when missing
void save_index_url(const std::string& url);

std::string load_active_id(); // empty → DCT1 fallback
void set_active_id(const std::string& id);
void clear_active();

bool pack_installed(const std::string& id);
HeaderPeek peek_header(const std::string& path);

// Fetch index.json via curl argv (radio_browser style). Caches on success.
bool fetch_index(std::vector<PackInfo>& out, std::string& error);
bool load_cached_index(std::vector<PackInfo>& out);
// Look up a pack id (es-lite) in the cached index.json.
bool find_cached_pack(const std::string& id, PackInfo& out);

std::vector<InstalledPack> list_installed();

// Download state for a single pack (UI polls progress).
struct DownloadState {
    bool running{false};
    bool done{false};
    bool ok{false};
    std::string id;
    std::string error; // one-line: no curl / no network / not enough space / bad hash / bad header
    uint64_t bytes_have{0};
    uint64_t bytes_total{0};
    pid_t pid{-1};
};

// Start (or resume with curl -C -) a download. Non-blocking: forks curl.
bool start_download(const PackInfo& pack, DownloadState& state, std::string& error);
// Poll curl; on exit, hash + inflate + rename. Updates state.
void poll_download(DownloadState& state);
void cancel_download(DownloadState& state);

bool delete_pack(const std::string& id); // clears active if it was this pack
bool set_active_pack(const std::string& id);

} // namespace tools::dictionary_packs

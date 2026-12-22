#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace platform::massstorage {

// One ISO from the Mountable catalog (s0liton/Mountable).
struct CatalogImage {
    std::string id;
    std::string name;
    std::string version;
    std::string arch;
    std::string description;
    std::string url;
    std::string filename;
    uint64_t size{0};
};

// Embedded fallback catalog JSON (compiled in via CMake).
const char* embedded_mountable_catalog_json();
unsigned embedded_mountable_catalog_json_len();

// Parse Mountable catalog.json body into images. Returns false on parse failure.
bool parse_mountable_catalog(const std::string& json, std::vector<CatalogImage>& out, std::string& error);

// Try curl of the live raw URL; on failure fall back to the embedded catalog.
// `fetch_note` is a short status string (empty on a clean live fetch).
bool load_mountable_catalog(std::vector<CatalogImage>& out, std::string& fetch_note, std::string& error);

// Stream an ISO with curl to images_dir(). Runs on the caller's thread.
// Progress is written under *progress_mutex into *progress_text (percent / status).
// When *progress_pct is non-null it is updated 0–100 (or -1 when size unknown).
// Set *cancel to stop (SIGTERM the curl child). Returns true on success.
bool download_iso_curl(const CatalogImage& image, std::atomic<bool>& cancel, std::mutex& progress_mutex,
                       std::string& progress_text, std::string& error,
                       std::atomic<int>* progress_pct = nullptr);

} // namespace platform::massstorage

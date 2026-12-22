#include "user_paths.h"

#include <cstdlib>
#include <filesystem>
#include <sys/stat.h>

namespace tools {
namespace {

std::string ensure_dir(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
#if !defined(_WIN32)
    ::chmod(dir.c_str(), 0700);
#endif
    return dir.string();
}

} // namespace

std::string config_dir() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME")) {
        const std::filesystem::path root(xdg);
        if (!root.empty() && root.is_absolute()) {
            return ensure_dir(root / "kvxputerzero");
        }
    }
    if (const char* home = std::getenv("HOME")) {
        const std::filesystem::path root(home);
        if (!root.empty() && root.is_absolute()) {
            return ensure_dir(root / ".config" / "kvxputerzero");
        }
    }
    return ensure_dir(std::filesystem::path(".") / "kvxputerzero-config");
}

std::string config_file(const char* name) {
    return (std::filesystem::path(config_dir()) / name).string();
}

namespace {

// A visible home folder the user can find and browse; kept owner-only (0700) like
// the config dir because some of what lands here (captures, NFC dumps, loot) is
// sensitive. The owner still fully browses and shares it.
std::string ensure_data_dir(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
#if !defined(_WIN32)
    ::chmod(dir.c_str(), 0700);
#endif
    return dir.string();
}

} // namespace

std::string data_root() {
    if (const char* home = std::getenv("HOME")) {
        const std::filesystem::path root(home);
        if (!root.empty() && root.is_absolute()) {
            return ensure_data_dir(root / "kvxputer");
        }
    }
    return ensure_data_dir(std::filesystem::path(".") / "kvxputer");
}

std::string data_dir(const char* app) {
    return ensure_data_dir(std::filesystem::path(data_root()) / app);
}

} // namespace tools

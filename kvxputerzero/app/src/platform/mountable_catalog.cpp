#include "mountable_catalog.h"

#include "mass_storage.h"
#include "shell_util.h"

#define JSMN_STATIC
#include "../tools/third_party/jsmn/jsmn.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <iterator>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace platform::massstorage {

// Defined in generated mountable_catalog_data.cpp
extern const char kMountableCatalogJson[];
extern const unsigned kMountableCatalogJsonLen;

namespace {

namespace fs = std::filesystem;

bool tok_eq(const char* js, const jsmntok_t& t, const char* s) {
    const int len = t.end - t.start;
    return t.type == JSMN_STRING && static_cast<int>(std::strlen(s)) == len &&
           std::strncmp(js + t.start, s, static_cast<size_t>(len)) == 0;
}

int tok_end(const jsmntok_t* t, int i) {
    if (t[i].type == JSMN_OBJECT) {
        int j = i + 1;
        for (int m = 0; m < t[i].size; ++m) {
            j = tok_end(t, j);
            j = tok_end(t, j);
        }
        return j;
    }
    if (t[i].type == JSMN_ARRAY) {
        int j = i + 1;
        for (int m = 0; m < t[i].size; ++m) j = tok_end(t, j);
        return j;
    }
    return i + 1;
}

int obj_get(const char* js, const jsmntok_t* t, int obj_i, const char* key) {
    if (obj_i < 0 || t[obj_i].type != JSMN_OBJECT) return -1;
    int j = obj_i + 1;
    for (int m = 0; m < t[obj_i].size; ++m) {
        const int k = j;
        const int v = tok_end(t, k);
        if (tok_eq(js, t[k], key)) return v;
        j = tok_end(t, v);
    }
    return -1;
}

std::string tok_str(const char* js, const jsmntok_t* t, int i) {
    if (i < 0 || t[i].type != JSMN_STRING) return {};
    return std::string(js + t[i].start, static_cast<size_t>(t[i].end - t[i].start));
}

uint64_t tok_u64(const char* js, const jsmntok_t* t, int i) {
    if (i < 0 || t[i].type != JSMN_PRIMITIVE) return 0;
    const char c = js[t[i].start];
    if (c == 'n' || c == 't' || c == 'f') return 0;
    return static_cast<uint64_t>(std::strtoull(js + t[i].start, nullptr, 10));
}

std::string shell_quote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

std::string fmt_bytes_short(uint64_t n) {
    if (n < 1024ull) return std::to_string(n) + " B";
    char buf[32];
    if (n < 1024ull * 1024ull) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(n) / 1024.0);
    } else if (n < 1024ull * 1024ull * 1024ull) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(n) / (1024.0 * 1024.0));
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f GB", static_cast<double>(n) / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

} // namespace

const char* embedded_mountable_catalog_json() { return kMountableCatalogJson; }
unsigned embedded_mountable_catalog_json_len() { return kMountableCatalogJsonLen; }

bool parse_mountable_catalog(const std::string& json, std::vector<CatalogImage>& out, std::string& error) {
    out.clear();
    if (json.empty()) {
        error = "empty catalog";
        return false;
    }
    jsmn_parser p;
    jsmn_init(&p);
    const int need = jsmn_parse(&p, json.c_str(), json.size(), nullptr, 0);
    if (need < 1) {
        error = "parse failed";
        return false;
    }
    std::vector<jsmntok_t> toks(static_cast<size_t>(need));
    jsmn_init(&p);
    const int n = jsmn_parse(&p, json.c_str(), json.size(), toks.data(), static_cast<unsigned>(toks.size()));
    if (n < 1 || toks[0].type != JSMN_OBJECT) {
        error = "parse failed";
        return false;
    }
    const char* js = json.c_str();
    const int images = obj_get(js, toks.data(), 0, "images");
    if (images < 0 || toks[static_cast<size_t>(images)].type != JSMN_ARRAY) {
        error = "no images array";
        return false;
    }
    int j = images + 1;
    for (int m = 0; m < toks[static_cast<size_t>(images)].size; ++m) {
        const int obj = j;
        j = tok_end(toks.data(), obj);
        if (toks[static_cast<size_t>(obj)].type != JSMN_OBJECT) continue;
        CatalogImage img;
        img.id = tok_str(js, toks.data(), obj_get(js, toks.data(), obj, "id"));
        img.name = tok_str(js, toks.data(), obj_get(js, toks.data(), obj, "name"));
        img.version = tok_str(js, toks.data(), obj_get(js, toks.data(), obj, "version"));
        img.arch = tok_str(js, toks.data(), obj_get(js, toks.data(), obj, "arch"));
        img.description = tok_str(js, toks.data(), obj_get(js, toks.data(), obj, "description"));
        img.url = tok_str(js, toks.data(), obj_get(js, toks.data(), obj, "url"));
        img.filename = tok_str(js, toks.data(), obj_get(js, toks.data(), obj, "filename"));
        img.size = tok_u64(js, toks.data(), obj_get(js, toks.data(), obj, "size"));
        if (img.url.empty() || img.filename.empty()) continue;
        if (img.name.empty()) img.name = img.filename;
        out.push_back(std::move(img));
    }
    if (out.empty()) {
        error = "catalog has no images";
        return false;
    }
    return true;
}

bool load_mountable_catalog(std::vector<CatalogImage>& out, std::string& fetch_note, std::string& error) {
    out.clear();
    fetch_note.clear();
    error.clear();

    std::string which;
    const bool have_curl = (run_shell("command -v curl", which) == 0 && !which.empty());
    if (have_curl) {
        const std::string tmp = (fs::temp_directory_path() / "kvxputer_mountable_catalog.json").string();
        const std::string cmd =
            "curl -fsSL --max-time 20 -o " + shell_quote(tmp) + " " +
            shell_quote("https://raw.githubusercontent.com/s0liton/Mountable/main/catalog/catalog.json");
        std::string cout;
        if (run_shell(cmd, cout) == 0) {
            std::ifstream in(tmp);
            std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            std::error_code ec;
            fs::remove(tmp, ec);
            if (parse_mountable_catalog(body, out, error)) return true;
            fetch_note = "live catalog bad; using embedded";
        } else {
            fetch_note = "catalog fetch failed; using embedded";
        }
    } else {
        fetch_note = "curl missing; using embedded catalog";
    }

    const std::string embedded(kMountableCatalogJson, kMountableCatalogJsonLen);
    if (!parse_mountable_catalog(embedded, out, error)) {
        if (fetch_note.empty()) fetch_note = "embedded catalog failed";
        return false;
    }
    error.clear();
    return true;
}

bool download_iso_curl(const CatalogImage& image, std::atomic<bool>& cancel, std::mutex& progress_mutex,
                       std::string& progress_text, std::string& error, std::atomic<int>* progress_pct) {
    error.clear();
    if (progress_pct) progress_pct->store(0);
    std::string which;
    if (run_shell("command -v curl", which) != 0 || which.empty()) {
        error = "curl not found";
        return false;
    }
    if (image.url.empty() || image.filename.empty()) {
        error = "bad catalog entry";
        return false;
    }
    // Refuse path separators in the filename.
    if (image.filename.find('/') != std::string::npos || image.filename.find('\\') != std::string::npos) {
        error = "bad filename";
        return false;
    }

    const fs::path dir = images_dir();
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path partial = dir / (image.filename + ".partial");
    const fs::path final_path = dir / image.filename;
    fs::remove(partial, ec);

    {
        std::lock_guard<std::mutex> lock(progress_mutex);
        progress_text = "starting " + image.filename;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        error = "fork failed";
        return false;
    }
    if (pid == 0) {
        // Child: stream to the partial file.
        const std::string out = partial.string();
        ::execlp("curl", "curl", "-L", "--fail", "--connect-timeout", "20", "-o", out.c_str(),
                 image.url.c_str(), static_cast<char*>(nullptr));
        ::_exit(127);
    }

    int status = 0;
    while (!cancel.load()) {
        const pid_t r = ::waitpid(pid, &status, WNOHANG);
        if (r == pid) break;
        if (r < 0 && errno != EINTR) {
            error = "waitpid failed";
            ::kill(pid, SIGTERM);
            ::waitpid(pid, &status, 0);
            fs::remove(partial, ec);
            return false;
        }
        uint64_t got = 0;
        if (fs::exists(partial, ec)) got = fs::file_size(partial, ec);
        std::string line;
        if (image.size > 0) {
            const int pct = static_cast<int>(std::min<uint64_t>(100, (got * 100) / image.size));
            if (progress_pct) progress_pct->store(pct);
            line = std::to_string(pct) + "%  " + fmt_bytes_short(got) + " / " + fmt_bytes_short(image.size);
        } else {
            if (progress_pct) progress_pct->store(-1);
            line = fmt_bytes_short(got) + " downloaded";
        }
        {
            std::lock_guard<std::mutex> lock(progress_mutex);
            progress_text = line;
        }
        ::usleep(200000);
    }

    if (cancel.load()) {
        ::kill(pid, SIGTERM);
        ::waitpid(pid, &status, 0);
        fs::remove(partial, ec);
        error = "cancelled";
        return false;
    }

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fs::remove(partial, ec);
        error = (WEXITSTATUS(status) == 127) ? "curl not found" : "download failed";
        return false;
    }

    fs::remove(final_path, ec);
    fs::rename(partial, final_path, ec);
    if (ec) {
        error = "rename failed: " + ec.message();
        fs::remove(partial, ec);
        return false;
    }
    if (progress_pct) progress_pct->store(100);
    {
        std::lock_guard<std::mutex> lock(progress_mutex);
        progress_text = "saved " + image.filename;
    }
    return true;
}

} // namespace platform::massstorage

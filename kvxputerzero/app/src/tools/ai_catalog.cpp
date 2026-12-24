#include "ai_catalog.h"

#include "i18n.h"
#include "user_paths.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <signal.h>
#include <sstream>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace tools {
namespace {

namespace fs = std::filesystem;

constexpr const char* kHf = "https://huggingface.co/";
constexpr const char* kMarker = "#kvxputerzero-ai";

struct CatalogRow {
    const char* key;
    const char* filename;
    const char* label;
    int size_mb;
    AiFitTag fit;
    const char* url;
};

// Sizes are approximate Hub file sizes; fit tags match Cardputer Zero RAM
// (~90 MB resident on stock, ~350 MB with Power mode, larger from storage).
constexpr CatalogRow kCatalog[] = {
    {"falcon-h1-90m", "Falcon-H1-Tiny-90M-Instruct-Q4_K_M.gguf", "Falcon H1 90M", 56, AiFitTag::StockRam,
     "tiiuae/Falcon-H1-Tiny-90M-Instruct-GGUF/resolve/main/Falcon-H1-Tiny-90M-Instruct-Q4_K_M.gguf"},
    {"falcon-h1-multi-100m", "Falcon-H1-Tiny-Multilingual-100M-Instruct.Q4_K_M.gguf", "Falcon H1 Multi 100M",
     70, AiFitTag::StockRam,
     "mradermacher/Falcon-H1-Tiny-Multilingual-100M-Instruct-GGUF/resolve/main/"
     "Falcon-H1-Tiny-Multilingual-100M-Instruct.Q4_K_M.gguf"},
    {"smollm2-135m", "SmolLM2-135M-Instruct-Q4_K_M.gguf", "SmolLM2 135M", 101, AiFitTag::PowerMode,
     "bartowski/SmolLM2-135M-Instruct-GGUF/resolve/main/SmolLM2-135M-Instruct-Q4_K_M.gguf"},
    {"lfm2.5-230m", "LFM2.5-230M-Q4_K_M.gguf", "LFM2.5 230M", 146, AiFitTag::PowerMode,
     "LiquidAI/LFM2.5-230M-GGUF/resolve/main/LFM2.5-230M-Q4_K_M.gguf"},
    {"lfm2-350m", "LFM2-350M-Q4_K_M.gguf", "LFM2 350M", 219, AiFitTag::PowerMode,
     "LiquidAI/LFM2-350M-GGUF/resolve/main/LFM2-350M-Q4_K_M.gguf"},
    {"qwen3-0.6b", "Qwen3-0.6B-Q4_K_M.gguf", "Qwen3 0.6B", 378, AiFitTag::Storage,
     "unsloth/Qwen3-0.6B-GGUF/resolve/main/Qwen3-0.6B-Q4_K_M.gguf"},
    {"qwen2.5-coder-0.5b", "qwen2.5-coder-0.5b-instruct-q4_k_m.gguf", "Qwen2.5 Coder 0.5B", 469,
     AiFitTag::Storage,
     "Qwen/Qwen2.5-Coder-0.5B-Instruct-GGUF/resolve/main/qwen2.5-coder-0.5b-instruct-q4_k_m.gguf"},
#if KVX_DEVICE_HACKBERRY_CM5
    // CM5 (4x A76, 4-16 GB): 1.5B-3B Q4 models run at chat speed.
    {"qwen3-1.7b", "Qwen3-1.7B-Q4_K_M.gguf", "Qwen3 1.7B", 1107, AiFitTag::Storage,
     "unsloth/Qwen3-1.7B-GGUF/resolve/main/Qwen3-1.7B-Q4_K_M.gguf"},
    {"qwen2.5-1.5b", "qwen2.5-1.5b-instruct-q4_k_m.gguf", "Qwen2.5 1.5B", 1066, AiFitTag::Storage,
     "Qwen/Qwen2.5-1.5B-Instruct-GGUF/resolve/main/qwen2.5-1.5b-instruct-q4_k_m.gguf"},
    {"qwen2.5-coder-1.5b", "qwen2.5-coder-1.5b-instruct-q4_k_m.gguf", "Qwen2.5 Coder 1.5B", 1066,
     AiFitTag::Storage,
     "Qwen/Qwen2.5-Coder-1.5B-Instruct-GGUF/resolve/main/qwen2.5-coder-1.5b-instruct-q4_k_m.gguf"},
    {"llama3.2-3b", "Llama-3.2-3B-Instruct-Q4_K_M.gguf", "Llama 3.2 3B", 1926, AiFitTag::Storage,
     "bartowski/Llama-3.2-3B-Instruct-GGUF/resolve/main/Llama-3.2-3B-Instruct-Q4_K_M.gguf"},
#endif
    {"yolox-nano", "yolox_nano.onnx", "YOLOX nano", 4, AiFitTag::Vision,
     "https://github.com/Megvii-BaseDetection/YOLOX/releases/download/0.1.1rc0/yolox_nano.onnx"},
    {"yolox-tiny", "yolox_tiny.onnx", "YOLOX tiny", 19, AiFitTag::Vision,
     "https://github.com/Megvii-BaseDetection/YOLOX/releases/download/0.1.1rc0/yolox_tiny.onnx"},
};

std::string ensure_dir(const fs::path& p) {
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.string();
}

std::string read_file(const fs::path& path) {
    std::ifstream in(path);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool write_file(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << text;
    return static_cast<bool>(out);
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r')) ++i;
    return s.substr(i);
}

const CatalogRow* find_catalog(const std::string& key) {
    for (const auto& row : kCatalog) {
        if (key == row.key || key == row.filename) return &row;
    }
    return nullptr;
}

std::string catalog_url(const CatalogRow& row) {
    if (row.url && std::strncmp(row.url, "https://", 8) == 0) return row.url;
    return std::string(kHf) + row.url;
}

} // namespace

std::string ai_data_dir() {
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) {
        return ensure_dir(fs::path(xdg) / "kvxputerzero");
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return ensure_dir(fs::path(home) / ".local" / "share" / "kvxputerzero");
    }
    return ensure_dir(fs::path(".") / "kvxputerzero-data");
}

std::string ai_models_dir() {
    // Prefer the visible ~/kvxputer/models tree (on the Cardputer that is the
    // microSD / large user partition). One-time migrate from the old XDG path.
    const fs::path dest = fs::path(data_dir("models"));
    const fs::path legacy = fs::path(ai_data_dir()) / "models";
    std::error_code ec;
    if (fs::is_directory(legacy, ec) && !fs::equivalent(legacy, dest, ec)) {
        for (const auto& ent : fs::directory_iterator(legacy, ec)) {
            if (!ent.is_regular_file(ec)) continue;
            const auto name = ent.path().filename().string();
            const auto ext = ent.path().extension().string();
            if (ext != ".gguf" && ext != ".onnx" && name.find(".part") == std::string::npos) continue;
            const fs::path to = dest / name;
            if (fs::exists(to, ec)) continue;
            fs::rename(ent.path(), to, ec);
            if (ec) {
                ec.clear();
                fs::copy_file(ent.path(), to, fs::copy_options::skip_existing, ec);
            }
        }
    }
    return dest.string();
}

std::string ai_slots_dir() { return ensure_dir(fs::path(ai_data_dir()) / "slots"); }

std::string ai_active_model_key() {
    const std::string v = trim(read_file(fs::path(config_dir()) / "ai_active_model.txt"));
    return v;
}

void ai_set_active_model_key(const std::string& key) {
    write_file(fs::path(config_dir()) / "ai_active_model.txt", key + "\n");
}

std::string ai_model_path(const std::string& key_or_filename) {
    if (const auto* row = find_catalog(key_or_filename)) {
        return (fs::path(ai_models_dir()) / row->filename).string();
    }
    fs::path p(key_or_filename);
    if (p.is_absolute()) return p.string();
    return (fs::path(ai_models_dir()) / key_or_filename).string();
}

static std::string size_label(int mb) { return i18n::ltr(std::to_string(mb) + " MB"); }

const char* ai_fit_label(AiFitTag tag) {
    switch (tag) {
#if KVX_DEVICE_HACKBERRY_CM5
    // No gpu_mem / Power mode juggling on the CM5: every catalog model fits in RAM.
    case AiFitTag::StockRam:
    case AiFitTag::PowerMode:
    case AiFitTag::Storage: return tr("fits in RAM");
#else
    case AiFitTag::StockRam: return tr("stock RAM");
    case AiFitTag::PowerMode: return tr("needs Power mode");
    case AiFitTag::Storage: return tr("from storage");
#endif
    case AiFitTag::Vision: return tr("vision");
    case AiFitTag::Local: return tr("local file");
    }
    return "";
}

bool ai_model_installed(const std::string& key) {
    const fs::path path = ai_model_path(key);
    std::error_code ec;
    return fs::is_regular_file(path, ec) && fs::file_size(path, ec) > 1024;
}

std::vector<AiModelEntry> ai_list_models() {
    std::vector<AiModelEntry> out;
    const std::string active = ai_active_model_key();
    std::vector<std::string> known_files;

    for (const auto& row : kCatalog) {
        AiModelEntry e;
        e.key = row.key;
        e.filename = row.filename;
        e.label = row.label;
        e.size_mb = row.size_mb;
        e.fit = row.fit;
        e.url = catalog_url(row);
        e.installed = ai_model_installed(row.key);
        e.selected = (active == row.key || active == row.filename);
        e.detail = i18n::join(size_label(row.size_mb), " · ", ai_fit_label(row.fit));
        if (e.installed) e.detail = i18n::join(e.detail, " · ", tr("on disk"));
        if (e.selected) e.detail = i18n::join(e.detail, " · ", tr("active"));
        known_files.push_back(row.filename);
        out.push_back(std::move(e));
    }

    std::error_code ec;
    for (const auto& ent : fs::directory_iterator(ai_models_dir(), ec)) {
        if (!ent.is_regular_file(ec)) continue;
        const auto name = ent.path().filename().string();
        const auto ext = ent.path().extension().string();
        if (ext != ".gguf" && ext != ".onnx") continue;
        bool known = false;
        for (const auto& f : known_files) {
            if (f == name) {
                known = true;
                break;
            }
        }
        if (known) continue;
        AiModelEntry e;
        e.key = name;
        e.filename = name;
        e.label = name;
        e.fit = (ext == ".onnx") ? AiFitTag::Vision : AiFitTag::Local;
        e.installed = true;
        e.selected = (active == name);
        const auto bytes = fs::file_size(ent.path(), ec);
        e.size_mb = static_cast<int>((bytes + 1024 * 1024 - 1) / (1024 * 1024));
        e.detail = i18n::join(size_label(e.size_mb), " · ", ai_fit_label(e.fit));
        if (e.selected) e.detail = i18n::join(e.detail, " · ", tr("active"));
        out.push_back(std::move(e));
    }
    return out;
}

bool ai_delete_model(const std::string& key, std::string& error) {
    const fs::path path = ai_model_path(key);
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) {
        error = "not installed";
        return false;
    }
    fs::remove(path, ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    if (ai_active_model_key() == key || ai_active_model_key() == path.filename().string()) {
        ai_set_active_model_key("");
    }
    return true;
}

std::uint64_t ai_models_free_bytes() {
    struct statvfs st {};
    if (::statvfs(ai_models_dir().c_str(), &st) != 0) return 0;
    return static_cast<std::uint64_t>(st.f_bavail) * static_cast<std::uint64_t>(st.f_frsize);
}

bool ai_download_model(const std::string& key, const std::function<bool()>& cancel,
                       const std::function<void(std::uint64_t, std::uint64_t)>& progress,
                       std::string& error) {
    const CatalogRow* row = find_catalog(key);
    if (!row || !row->url || !*row->url) {
        error = "unknown catalog model";
        return false;
    }
    const fs::path dest = fs::path(ai_models_dir()) / row->filename;
    const fs::path part = dest.string() + ".part";
    const fs::path err_log = dest.string() + ".curl.err";
    const std::string url = catalog_url(*row);
    const std::uint64_t need = static_cast<std::uint64_t>(row->size_mb) * 1024ull * 1024ull;
    const std::uint64_t free = ai_models_free_bytes();
    if (free > 0 && need + (16ull << 20) > free) {
        const auto free_mb = free / (1024ull * 1024ull);
        error = "need " + std::to_string(row->size_mb) + " MB, free " + std::to_string(free_mb) + " MB";
        return false;
    }

    std::error_code ec;
    fs::remove(part, ec);
    fs::remove(err_log, ec);

    // Stream to disk with curl (HTTPS). Poll .part size for progress.
    const pid_t pid = ::fork();
    if (pid < 0) {
        error = "fork failed";
        return false;
    }
    if (pid == 0) {
        const int err_fd = ::open(err_log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (err_fd >= 0) {
            ::dup2(err_fd, STDERR_FILENO);
            ::close(err_fd);
        }
        // -L follow redirects (HF / GitHub releases), -f fail on HTTP errors,
        // browser-like UA (some CDNs reject the default curl agent).
        ::execlp("curl", "curl", "-fL", "--connect-timeout", "30", "--retry", "3",
                 "--retry-delay", "2", "-A", "kvxputerzero/1.0", "-o", part.c_str(), url.c_str(),
                 static_cast<char*>(nullptr));
        ::_exit(127);
    }

    int status = 0;
    while (true) {
        if (cancel && cancel()) {
            ::kill(pid, SIGTERM);
            ::waitpid(pid, &status, 0);
            fs::remove(part, ec);
            fs::remove(err_log, ec);
            error = "cancelled";
            return false;
        }
        const int wr = ::waitpid(pid, &status, WNOHANG);
        std::uint64_t done = 0;
        if (fs::is_regular_file(part, ec)) done = fs::file_size(part, ec);
        if (progress) progress(done, need);
        if (wr == pid) break;
        if (wr < 0) {
            error = "wait failed";
            fs::remove(part, ec);
            fs::remove(err_log, ec);
            return false;
        }
        ::usleep(200000);
    }

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        const int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        std::string detail = trim(read_file(err_log));
        fs::remove(part, ec);
        fs::remove(err_log, ec);
        if (code == 127) {
            error = "curl missing";
        } else if (!detail.empty()) {
            if (detail.size() > 80) detail = detail.substr(0, 77) + "...";
            error = detail;
        } else {
            error = "download failed (curl " + std::to_string(code) + ")";
        }
        return false;
    }
    fs::remove(err_log, ec);

    const auto got = fs::is_regular_file(part, ec) ? fs::file_size(part, ec) : 0;
    // Reject tiny / HTML error bodies. Catalog size is approximate; allow half.
    const std::uint64_t min_ok = std::max<std::uint64_t>(4096, need / 2);
    if (got < min_ok) {
        fs::remove(part, ec);
        error = "download too small (" + std::to_string(got / 1024) + " KB)";
        return false;
    }

    fs::remove(dest, ec);
    fs::rename(part, dest, ec);
    if (ec) {
        error = ec.message();
        fs::remove(part, ec);
        return false;
    }
    if (progress) progress(need, need);
    return true;
}

bool ai_power_mode_active() {
    const std::string body = read_file("/boot/firmware/config.txt");
    return body.find(kMarker) != std::string::npos;
}

std::string ai_power_mode_enable_script() {
    if (ai_power_mode_active()) return {};
    const char* path = "/boot/firmware/config.txt";
    return std::string("f='") + path +
           "'; "
           "grep -q '^" +
           kMarker +
           "' \"$f\" && exit 0; "
           "if grep -qE '^gpu_mem=' \"$f\"; then "
           "sed -i -E 's/^gpu_mem=(.*)$/" +
           kMarker +
           " gpu_mem=\\1\\ngpu_mem=16/' \"$f\"; "
           "else printf '\\n[all]\\n" +
           kMarker + "\\ngpu_mem=16\\n' >> \"$f\"; fi";
}

std::string ai_power_mode_disable_script() {
    if (!ai_power_mode_active()) return {};
    const char* path = "/boot/firmware/config.txt";
    return std::string("f='") + path +
           "'; "
           "sed -i -E '/^" +
           kMarker +
           "/{n;d}' \"$f\"; "
           "sed -i -E 's/^" +
           kMarker + " (gpu_mem=.+)$/\\1/;/^" + kMarker + "$/d' \"$f\"";
}

bool ai_camera_flip() {
    return trim(read_file(fs::path(config_dir()) / "ai_camera_flip.txt")) == "1";
}

void ai_set_camera_flip(bool flip) {
    write_file(fs::path(config_dir()) / "ai_camera_flip.txt", flip ? "1\n" : "0\n");
}

std::string ai_device_skills_text() {
#if KVX_DEVICE_HACKBERRY_CM5
    return "You write short shell or Python scripts for a HackberryPi CM5 handheld "
           "(Raspberry Pi CM5, Linux arm64, Parrot OS).\n"
           "Prefer small scripts. Do not add commentary inside saved files.\n"
           "Useful commands: nmcli, hostname -I, free -m, df -h /, vcgencmd measure_temp, "
           "i2cget -y 13 0x36 0x04 w (battery SOC), rpicam-still, pw-record, bluetoothctl.\n";
#else
    return "You write short shell or Python scripts for a Cardputer Zero (Linux arm64, 512 MB RAM).\n"
           "Prefer small scripts. Do not add commentary inside saved files.\n"
           "Useful commands: nmcli, hostname -I, free -m, df -h /, vcgencmd measure_temp, "
           "cat /sys/class/power_supply/*/capacity, rpicam-still, pw-record, ir-ctl.\n";
#endif
}

} // namespace tools

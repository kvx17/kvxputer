#include "ai_vision_detect.h"

#include "ai_catalog.h"
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <poll.h>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>

namespace tools {
namespace {

namespace fs = std::filesystem;
// Slim vendor tree: …/vendor/onnxruntime/__init__.py  →  PYTHONPATH=…/vendor
constexpr const char* kOrtVendorDir = "/usr/lib/kvxputerzero/vendor";
constexpr const char* kShareScript = "/usr/share/kvxputerzero/ai/yolox_detect.py";

std::mutex g_ort_probe_mu;
bool g_ort_probe_done{false};
bool g_ort_ready{false};
std::string g_ort_pythonpath;

// One long-lived detector. Reloading onnxruntime per frame is ~20s on the CM0.
std::mutex g_det_mu;
pid_t g_det_pid{-1};
int g_det_in{-1};
int g_det_out{-1};
std::string g_det_model;

int run_shell(const std::string& cmd, std::string& output) {
    output.clear();
    FILE* fp = popen(cmd.c_str(), "r");
    if (!fp) return -1;
    char buf[512];
    while (fgets(buf, sizeof(buf), fp)) output += buf;
    const int rc = pclose(fp);
    if (rc < 0) return -1;
    return WEXITSTATUS(rc);
}

std::string shell_quote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
}

bool file_exists(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec) && fs::is_regular_file(p, ec);
}

bool parse_detection_line(const std::string& line, AiVisionBox& box) {
    size_t end = line.size();
    while (end > 0 && line[end - 1] == '\r') --end;
    if (end == 0) return false;
    int nums[4]{};
    float conf = 0.f;
    for (int pass = 0; pass < 5; ++pass) {
        while (end > 0 && line[end - 1] == ' ') --end;
        if (end == 0) return false;
        size_t start = line.rfind(' ', end - 1);
        const size_t tok_start = (start == std::string::npos) ? 0 : start + 1;
        const std::string tok = line.substr(tok_start, end - tok_start);
        end = (start == std::string::npos) ? 0 : start;
        try {
            if (pass == 0) {
                nums[3] = std::stoi(tok);
            } else if (pass == 1) {
                nums[2] = std::stoi(tok);
            } else if (pass == 2) {
                nums[1] = std::stoi(tok);
            } else if (pass == 3) {
                nums[0] = std::stoi(tok);
            } else {
                conf = std::stof(tok);
            }
        } catch (const std::exception&) {
            return false;
        }
    }
    while (end > 0 && line[end - 1] == ' ') --end;
    box.label = line.substr(0, end);
    if (box.label.empty()) return false;
    box.conf = conf;
    box.x = nums[0];
    box.y = nums[1];
    box.w = nums[2];
    box.h = nums[3];
    return true;
}

void det_close_locked() {
    if (g_det_in >= 0) {
        const char quit[] = "QUIT\n";
        ::write(g_det_in, quit, sizeof(quit) - 1);
        ::close(g_det_in);
        g_det_in = -1;
    }
    if (g_det_out >= 0) {
        ::close(g_det_out);
        g_det_out = -1;
    }
    if (g_det_pid > 0) {
        int st = 0;
        for (int i = 0; i < 10; ++i) {
            if (::waitpid(g_det_pid, &st, WNOHANG) == g_det_pid) break;
            ::usleep(20000);
        }
        if (::kill(g_det_pid, 0) == 0) {
            ::kill(g_det_pid, SIGKILL);
            ::waitpid(g_det_pid, &st, 0);
        }
        g_det_pid = -1;
    }
    g_det_model.clear();
}

bool det_read_line(std::string& line, int timeout_ms) {
    line.clear();
    while (true) {
        char buf[256];
        pollfd pfd{};
        pfd.fd = g_det_out;
        pfd.events = POLLIN;
        const int pr = ::poll(&pfd, 1, timeout_ms);
        if (pr <= 0) return false;
        const ssize_t n = ::read(g_det_out, buf, 1);
        if (n <= 0) return false;
        if (buf[0] == '\n') return true;
        if (buf[0] != '\r') line.push_back(buf[0]);
        timeout_ms = 2000;
    }
}

bool probe_ort(const std::string& pythonpath) {
    std::string out;
    std::string cmd = "python3 -c \"import onnxruntime\" 2>/dev/null";
    if (!pythonpath.empty()) {
        cmd = "PYTHONPATH=" + shell_quote(pythonpath) + " " + cmd;
    }
    return run_shell(cmd, out) == 0;
}

} // namespace

bool ai_vision_model_ready() {
    return ai_model_installed("yolox-nano") || ai_model_installed("yolox-tiny");
}

std::string ai_vision_default_model_path() {
    if (ai_model_installed("yolox-nano")) return ai_model_path("yolox-nano");
    if (ai_model_installed("yolox-tiny")) return ai_model_path("yolox-tiny");
    return {};
}

std::string ai_vision_detect_script_path(const std::string& asset_resolve_hint) {
    if (file_exists(kShareScript)) return kShareScript;
    if (!asset_resolve_hint.empty() && file_exists(asset_resolve_hint)) return asset_resolve_hint;
    const fs::path dev = "assets/ai/yolox_detect.py";
    if (file_exists(dev)) return fs::weakly_canonical(dev).string();
    return {};
}

bool ai_vision_onnxruntime_ready() {
    std::lock_guard<std::mutex> lock(g_ort_probe_mu);
    if (g_ort_probe_done) return g_ort_ready;
    g_ort_probe_done = true;

    // Bundled vendor first (Cardputer package), then system install.
    if (file_exists(fs::path(kOrtVendorDir) / "onnxruntime" / "__init__.py") &&
        probe_ort(kOrtVendorDir)) {
        g_ort_pythonpath = kOrtVendorDir;
        g_ort_ready = true;
        return true;
    }
    if (probe_ort({})) {
        g_ort_pythonpath.clear();
        g_ort_ready = true;
        return true;
    }
    g_ort_ready = false;
    return false;
}

bool ai_vision_detect_jpeg(const std::vector<std::uint8_t>& jpeg_bytes, const std::string& jpeg_path,
                           std::vector<AiVisionBox>& boxes, std::string& error,
                           const std::string& script_resolve_hint, int* frame_w, int* frame_h) {
    boxes.clear();
    if (!ai_vision_model_ready()) {
        error = "no YOLOX model";
        return false;
    }
    const std::string model = ai_vision_default_model_path();
    if (model.empty()) {
        error = "no YOLOX model";
        return false;
    }
    const std::string script = ai_vision_detect_script_path(script_resolve_hint);
    if (script.empty()) {
        error = "yolox_detect.py missing";
        return false;
    }
    if (!ai_vision_onnxruntime_ready()) {
        error = "onnxruntime missing";
        return false;
    }

    std::string image_path = jpeg_path;
    bool temp_image = false;
    if (!jpeg_bytes.empty()) {
        image_path = "/tmp/kvx-ai-detect.jpg";
        std::ofstream out(image_path, std::ios::binary);
        if (!out) {
            error = "cannot write temp jpeg";
            return false;
        }
        out.write(reinterpret_cast<const char*>(jpeg_bytes.data()),
                  static_cast<std::streamsize>(jpeg_bytes.size()));
        if (!out) {
            error = "short temp jpeg write";
            return false;
        }
        temp_image = true;
    } else if (image_path.empty() || !file_exists(image_path)) {
        error = "no jpeg input";
        return false;
    }

    auto ingest = [&](const std::string& line) {
        if (line.rfind("SIZE ", 0) == 0) {
            int w = 0;
            int h = 0;
            if (std::sscanf(line.c_str(), "SIZE %d %d", &w, &h) == 2) {
                if (frame_w) *frame_w = w;
                if (frame_h) *frame_h = h;
            }
            return;
        }
        if (line.empty() || line == "." || line == "READY") return;
        AiVisionBox box;
        if (!parse_detection_line(line, box)) return;
        boxes.push_back(box);
    };

    std::lock_guard<std::mutex> lock(g_det_mu);
    const bool alive = g_det_pid > 0 && ::kill(g_det_pid, 0) == 0 && g_det_model == model;
    if (!alive) {
        det_close_locked();
        int to_child[2]{-1, -1};
        int from_child[2]{-1, -1};
        if (::pipe(to_child) != 0 || ::pipe(from_child) != 0) {
            error = "detector pipe failed";
            return false;
        }
        const pid_t pid = ::fork();
        if (pid < 0) {
            ::close(to_child[0]);
            ::close(to_child[1]);
            ::close(from_child[0]);
            ::close(from_child[1]);
            error = "detector fork failed";
            return false;
        }
        if (pid == 0) {
            ::dup2(to_child[0], STDIN_FILENO);
            ::dup2(from_child[1], STDOUT_FILENO);
            ::close(to_child[0]);
            ::close(to_child[1]);
            ::close(from_child[0]);
            ::close(from_child[1]);
            if (!g_ort_pythonpath.empty()) ::setenv("PYTHONPATH", g_ort_pythonpath.c_str(), 1);
            ::setenv("PYTHONUNBUFFERED", "1", 1);
            ::execlp("python3", "python3", script.c_str(), model.c_str(), "--serve", "0.4",
                     static_cast<char*>(nullptr));
            ::_exit(127);
        }
        ::close(to_child[0]);
        ::close(from_child[1]);
        g_det_pid = pid;
        g_det_in = to_child[1];
        g_det_out = from_child[0];
        g_det_model = model;
        std::string ready;
        if (!det_read_line(ready, 45000) || ready != "READY") {
            det_close_locked();
            error = ready.empty() ? "detector did not start" : ready;
            return false;
        }
    }

    const std::string req = image_path + "\n";
    if (::write(g_det_in, req.data(), req.size()) < 0) {
        det_close_locked();
        error = "detector write failed";
        return false;
    }
    bool ended = false;
    for (int i = 0; i < 400; ++i) {
        std::string line;
        if (!det_read_line(line, 8000)) break;
        if (line == ".") {
            ended = true;
            break;
        }
        ingest(line);
    }
    if (temp_image) {
        std::error_code ec;
        fs::remove(image_path, ec);
    }
    if (!ended) {
        det_close_locked();
        error = "detector timed out";
        return false;
    }
    return true;
}

void ai_vision_detect_shutdown() {
    std::lock_guard<std::mutex> lock(g_det_mu);
    det_close_locked();
}

} // namespace tools

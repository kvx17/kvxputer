#include "llama_server.h"

#include "ai_catalog.h"
#include "device_traits.h"
#include "http_get.h"

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <netdb.h>
#include <signal.h>
#include <spawn.h>
#include <sstream>
#include <string>
#include <thread>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace platform {
namespace {

namespace fs = std::filesystem;

constexpr int kPort = 18765;
std::mutex g_mu;
pid_t g_pid = -1;
std::string g_key;
std::atomic<bool> g_shutdown{false};

bool shutting_down() { return g_shutdown.load(std::memory_order_relaxed); }

bool cancelled(const std::function<bool()>& cancel) {
    return shutting_down() || (cancel && cancel());
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    return out;
}

bool path_is_exec(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec) && ::access(p.c_str(), X_OK) == 0;
}

void kill_port_orphans() {
    char pattern[64];
    std::snprintf(pattern, sizeof(pattern), "llama-server.*--port %d", kPort);
    const pid_t pid = ::fork();
    if (pid == 0) {
        ::execlp("pkill", "pkill", "-f", pattern, static_cast<char*>(nullptr));
        ::_exit(127);
    }
    if (pid > 0) {
        int st = 0;
        ::waitpid(pid, &st, 0);
    }
}

bool health_ok() {
    const auto r = http_request("GET", "http://127.0.0.1:" + std::to_string(kPort) + "/health", {}, 2,
                                1024);
    return r.error.empty() && r.status == 200;
}

std::string json_unescape(const std::string& json, size_t open_quote, size_t& end_out) {
    std::string text;
    for (size_t i = open_quote + 1; i < json.size(); ++i) {
        const char ch = json[i];
        if (ch == '"') {
            end_out = i + 1;
            return text;
        }
        if (ch == '\\' && i + 1 < json.size()) {
            const char n = json[++i];
            if (n == 'n') text.push_back('\n');
            else if (n == 't') text.push_back('\t');
            else if (n == 'r') {
            } else
                text.push_back(n);
            continue;
        }
        text.push_back(ch);
    }
    end_out = json.size();
    return text;
}

// Value of "key" inside the delta object. A null/missing value is empty.
// Must not treat the chunk's "created" timestamp as text when content is null.
std::string delta_field(const std::string& json, const char* key) {
    const size_t d = json.find("\"delta\"");
    if (d == std::string::npos) return {};
    const size_t brace = json.find('{', d);
    if (brace == std::string::npos) return {};
    const std::string pat = std::string("\"") + key + "\"";
    size_t pos = brace;
    while ((pos = json.find(pat, pos)) != std::string::npos) {
        if (pos > brace && (std::isalnum(static_cast<unsigned char>(json[pos - 1])) || json[pos - 1] == '_')) {
            pos += pat.size();
            continue;
        }
        const size_t colon = json.find(':', pos + pat.size());
        if (colon == std::string::npos) return {};
        size_t i = colon + 1;
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
        if (i >= json.size() || json[i] != '"') return {};
        size_t end = i;
        return json_unescape(json, i, end);
    }
    return {};
}

void stop_locked() {
    if (g_pid > 0) {
        ::kill(g_pid, SIGTERM);
        for (int i = 0; i < 20; ++i) {
            int st = 0;
            const pid_t w = ::waitpid(g_pid, &st, WNOHANG);
            if (w == g_pid || (w < 0 && errno == ECHILD)) break;
            ::usleep(50000);
        }
        if (::kill(g_pid, 0) == 0) {
            ::kill(g_pid, SIGKILL);
            int st = 0;
            ::waitpid(g_pid, &st, 0);
        }
    }
    g_pid = -1;
    g_key.clear();
}

} // namespace

std::string find_llama_server() {
    const char* env = std::getenv("KVX_LLAMA_SERVER");
    if (env && *env && path_is_exec(env)) return env;

    const fs::path bundled[] = {
        "/usr/lib/kvxputerzero/llama/llama-server",
        "/usr/libexec/kvxputerzero/llama/llama-server",
    };
    for (const auto& p : bundled) {
        if (path_is_exec(p)) return p.string();
    }

    if (const char* path = std::getenv("PATH")) {
        std::string rest = path;
        while (!rest.empty()) {
            const auto pos = rest.find(':');
            const std::string dir = pos == std::string::npos ? rest : rest.substr(0, pos);
            if (pos == std::string::npos) rest.clear();
            else rest = rest.substr(pos + 1);
            if (dir.empty()) continue;
            const fs::path cand = fs::path(dir) / "llama-server";
            if (path_is_exec(cand)) return cand.string();
        }
    }
    return {};
}

bool llama_server_running() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_pid <= 0) return false;
    if (::kill(g_pid, 0) != 0) {
        g_pid = -1;
        g_key.clear();
        return false;
    }
    return true;
}

std::string llama_server_loaded_key() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_key;
}

void llama_server_stop() {
    std::lock_guard<std::mutex> lock(g_mu);
    stop_locked();
}

void llama_server_shutdown() {
    g_shutdown.store(true, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(g_mu);
        stop_locked();
    }
    // Catch a server orphaned after a crash / lost pid (keeps ~100 MB and can block
    // APPLaunch from treating the session as closed).
    kill_port_orphans();
}

bool llama_server_ensure(const std::string& model_key, std::string& error, int timeout_sec,
                         const std::function<bool()>& cancel) {
    if (shutting_down()) {
        error = "shutting down";
        return false;
    }
    if (model_key.empty()) {
        error = "no model selected — open Models";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_pid > 0 && g_key == model_key && ::kill(g_pid, 0) == 0) {
            if (health_ok()) return true;
        }
    }
    if (cancelled(cancel)) {
        error = "cancelled";
        return false;
    }
    llama_server_stop();

    const std::string bin = find_llama_server();
    if (bin.empty()) {
        error = std::string("llama-server not found (local models run on the ") + kDevice.short_name + ")";
        return false;
    }
    const std::string model = tools::ai_model_path(model_key);
    std::error_code ec;
    if (!fs::is_regular_file(model, ec)) {
        error = "model file missing — download it in Models";
        return false;
    }

    tools::ai_slots_dir();
    kill_port_orphans();

    const fs::path log_path = fs::path(tools::ai_data_dir()) / "llama-server.log";
    const int log_fd = ::open(log_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);

    const std::string port = std::to_string(kPort);
    const std::string slots = tools::ai_slots_dir();
    // Context and threads come from the device: the Cardputer Zero keeps the
    // known-good small context on 4 threads; bigger boards use every core.
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    const std::string ctx = std::to_string(kDevice.llama_ctx);
    const std::string threads =
        std::to_string(kDevice.llama_threads > 0 ? static_cast<unsigned>(kDevice.llama_threads) : cores);
    // No warm-up, slot cache on disk.
    char* argv[] = {
        const_cast<char*>(bin.c_str()),
        const_cast<char*>("-m"),
        const_cast<char*>(model.c_str()),
        const_cast<char*>("--host"),
        const_cast<char*>("127.0.0.1"),
        const_cast<char*>("--port"),
        const_cast<char*>(port.c_str()),
        const_cast<char*>("-c"),
        const_cast<char*>(ctx.c_str()),
        const_cast<char*>("-t"),
        const_cast<char*>(threads.c_str()),
        const_cast<char*>("-np"),
        const_cast<char*>("1"),
        const_cast<char*>("--cache-ram"),
        const_cast<char*>("0"),
        const_cast<char*>("--no-warmup"),
        const_cast<char*>("--slot-save-path"),
        const_cast<char*>(slots.c_str()),
        nullptr,
    };

    posix_spawn_file_actions_t actions;
    if (::posix_spawn_file_actions_init(&actions) != 0) {
        error = "spawn init failed";
        if (log_fd >= 0) ::close(log_fd);
        return false;
    }
    ::posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    if (log_fd >= 0) {
        ::posix_spawn_file_actions_adddup2(&actions, log_fd, STDOUT_FILENO);
        ::posix_spawn_file_actions_adddup2(&actions, log_fd, STDERR_FILENO);
    } else {
        ::posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        ::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    }

    std::string libdir = fs::path(bin).parent_path().string();
    std::string ld = "LD_LIBRARY_PATH=" + libdir;
    if (const char* old = std::getenv("LD_LIBRARY_PATH"); old && *old) {
        ld += ":";
        ld += old;
    }
    std::vector<char*> env;
    env.push_back(ld.data());
    for (char** e = environ; e && *e; ++e) {
        if (std::strncmp(*e, "LD_LIBRARY_PATH=", 16) == 0) continue;
        env.push_back(*e);
    }
    env.push_back(nullptr);

    pid_t pid = -1;
    const int rc = ::posix_spawn(&pid, bin.c_str(), &actions, nullptr, argv, env.data());
    ::posix_spawn_file_actions_destroy(&actions);
    if (log_fd >= 0) ::close(log_fd);
    if (rc != 0) {
        error = "could not start llama-server";
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_pid = pid;
        g_key = model_key;
    }

    const int steps = timeout_sec * 2;
    for (int i = 0; i < steps; ++i) {
        if (cancelled(cancel)) {
            llama_server_stop();
            error = "cancelled";
            return false;
        }
        if (::waitpid(pid, nullptr, WNOHANG) == pid) {
            std::lock_guard<std::mutex> lock(g_mu);
            g_pid = -1;
            g_key.clear();
            error = "llama-server exited (see llama-server.log)";
            return false;
        }
        if (health_ok()) return true;
        ::usleep(500000);
    }
    llama_server_stop();
    error = "llama-server did not become ready";
    return false;
}

bool llama_server_chat(const std::vector<LlamaChatMessage>& messages,
                       const std::function<bool()>& cancel,
                       const std::function<void(const std::string&)>& on_delta, std::string& error,
                       int max_tokens, float temperature) {
    if (shutting_down()) {
        error = "shutting down";
        return false;
    }
    if (!llama_server_running() && !health_ok()) {
        error = "server not running";
        return false;
    }

    // Keep prompts short: tiny models stall on long histories.
    std::vector<LlamaChatMessage> trimmed;
    if (!messages.empty() && messages.front().role == "system") {
        trimmed.push_back(messages.front());
        const size_t start = messages.size() > 5 ? messages.size() - 4 : 1;
        for (size_t i = start; i < messages.size(); ++i) trimmed.push_back(messages[i]);
    } else {
        const size_t start = messages.size() > 4 ? messages.size() - 4 : 0;
        for (size_t i = start; i < messages.size(); ++i) trimmed.push_back(messages[i]);
    }

    std::ostringstream body;
    body << "{\"messages\":[";
    for (size_t i = 0; i < trimmed.size(); ++i) {
        if (i) body << ',';
        body << "{\"role\":\"" << json_escape(trimmed[i].role) << "\",\"content\":\""
             << json_escape(trimmed[i].content) << "\"}";
    }
    body << "],\"stream\":true,\"max_tokens\":" << max_tokens << ",\"temperature\":" << temperature
         << '}';
    const std::string payload = body.str();

    if (cancelled(cancel)) {
        error = "cancelled";
        return false;
    }

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const std::string port_str = std::to_string(kPort);
    if (getaddrinfo("127.0.0.1", port_str.c_str(), &hints, &res) != 0 || !res) {
        error = "connect failed";
        return false;
    }
    int fd = -1;
    for (addrinfo* p = res; p; p = p->ai_next) {
        fd = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) continue;
        // Short recv so cancel / app Exit can interrupt within ~1s (was 600s hard block).
        timeval tv{};
        tv.tv_sec = 1;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (::connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
        ::close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        error = "connect failed";
        return false;
    }

    std::ostringstream req;
    req << "POST /v1/chat/completions HTTP/1.1\r\n"
        << "Host: 127.0.0.1\r\n"
        << "Content-Type: application/json\r\n"
        << "Accept: text/event-stream\r\n"
        << "Content-Length: " << payload.size() << "\r\n"
        << "Connection: close\r\n\r\n"
        << payload;
    const std::string req_s = req.str();
    if (::send(fd, req_s.data(), req_s.size(), 0) < 0) {
        ::close(fd);
        error = "send failed";
        return false;
    }

    std::string buf;
    buf.reserve(8192);
    char chunk[1024];
    bool headers_done = false;
    bool got_any = false;
    std::string line_acc;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(600);

    auto feed_line = [&](const std::string& line) {
        if (line.empty()) return;
        if (line.rfind("data: ", 0) != 0) return;
        if (line == "data: [DONE]") return;
        const std::string raw = line.substr(6);
        const std::string think = delta_field(raw, "reasoning_content");
        const std::string piece = delta_field(raw, "content");
        if (think.empty() && piece.empty()) return;
        got_any = true;
        if (on_delta) {
            if (!think.empty()) on_delta("<think>" + think + "</think>");
            if (!piece.empty()) on_delta(piece);
        }
    };

    while (true) {
        if (cancelled(cancel)) {
            ::close(fd);
            error = "cancelled";
            return got_any;
        }
        if (std::chrono::steady_clock::now() > deadline) {
            ::close(fd);
            error = got_any ? "stream timed out" : "model timed out (no tokens)";
            return got_any;
        }

        const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue; // poll cancel again
            break;
        }
        if (n == 0) break;
        buf.append(chunk, static_cast<size_t>(n));

        if (!headers_done) {
            const size_t sep = buf.find("\r\n\r\n");
            if (sep == std::string::npos) continue;
            const std::string head = buf.substr(0, sep);
            if (head.find("200") == std::string::npos) {
                ::close(fd);
                error = "HTTP error";
                return false;
            }
            headers_done = true;
            line_acc = buf.substr(sep + 4);
            buf.clear();
        } else {
            line_acc.append(buf);
            buf.clear();
        }

        size_t pos = 0;
        while (true) {
            const size_t nl = line_acc.find('\n', pos);
            if (nl == std::string::npos) break;
            std::string line = line_acc.substr(pos, nl - pos);
            pos = nl + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            feed_line(line);
        }
        if (pos > 0) line_acc.erase(0, pos);
    }
    ::close(fd);

    if (!line_acc.empty()) feed_line(line_acc);

    if (!got_any) {
        error = "empty reply";
        return false;
    }
    return true;
}

int llama_server_port() { return kPort; }

} // namespace platform

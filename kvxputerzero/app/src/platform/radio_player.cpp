#include "radio_player.h"

#include "i18n.h"

#include "device_status.h"
#include "sandbox.h"

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <sstream>

extern char** environ;

namespace platform {
namespace {

constexpr const char* kMpvLogPath = "/tmp/kvx-worldradio-mpv.log";

std::string find_mpv_path() {
    static const char* kCandidates[] = {"/usr/bin/mpv", "/usr/local/bin/mpv", "/bin/mpv"};
    for (const char* c : kCandidates) {
        if (::access(c, X_OK) == 0) return c;
    }
    if (const char* path = ::getenv("PATH")) {
        std::string paths = path;
        size_t start = 0;
        while (start <= paths.size()) {
            size_t end = paths.find(':', start);
            if (end == std::string::npos) end = paths.size();
            std::string dir = paths.substr(start, end - start);
            if (!dir.empty()) {
                const std::string cand = dir + "/mpv";
                if (::access(cand.c_str(), X_OK) == 0) return cand;
            }
            if (end == paths.size()) break;
            start = end + 1;
        }
    }
    return {};
}

bool link_up() {
    const auto st = read_device_status();
    if (st.wifi_connected || st.ethernet_connected) return true;
    // Status icons can lag behind NetworkManager; a default IPv4 route is enough.
    std::ifstream routes("/proc/net/route");
    std::string line;
    std::getline(routes, line); // header
    while (std::getline(routes, line)) {
        std::istringstream ss(line);
        std::string iface, dest;
        if (!(ss >> iface >> dest)) continue;
        if (dest == "00000000") return true;
    }
    return false;
}

std::string g_mpv_launch_err;

void ensure_audio_env() {
    // systemd User= units often omit a session bus / runtime dir; PipeWire and
    // Pulse look under XDG_RUNTIME_DIR. Create it even when the env var is set
    // to a path that does not exist yet (boot-time services).
    char buf[64];
    std::snprintf(buf, sizeof(buf), "/run/user/%d", static_cast<int>(::getuid()));
    if (!::getenv("XDG_RUNTIME_DIR")) {
        ::setenv("XDG_RUNTIME_DIR", buf, 0);
    }
    if (const char* xdg = ::getenv("XDG_RUNTIME_DIR")) {
        ::mkdir(xdg, 0700);
    }
    if (!::getenv("HOME")) {
        if (passwd* pw = ::getpwuid(::getuid())) {
            if (pw->pw_dir) ::setenv("HOME", pw->pw_dir, 0);
        }
    }
}

std::string read_mpv_log_tail() {
    std::ifstream in(kMpvLogPath);
    if (!in) return {};
    std::stringstream buf;
    buf << in.rdbuf();
    std::string s = buf.str();
    // Keep the last non-empty line.
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    const auto pos = s.find_last_of('\n');
    if (pos != std::string::npos) s = s.substr(pos + 1);
    if (s.size() > 96) s = s.substr(s.size() - 96);
    return s;
}

int64_t now_sec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", c);
            out += buf;
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

std::string extract_json_string(const std::string& resp, const char* key) {
    const std::string needle = std::string("\"") + key + "\"";
    auto pos = resp.find(needle);
    if (pos == std::string::npos) return {};
    pos = resp.find(':', pos + needle.size());
    if (pos == std::string::npos) return {};
    ++pos;
    while (pos < resp.size() && (resp[pos] == ' ' || resp[pos] == '\t')) ++pos;
    if (pos >= resp.size()) return {};
    if (resp[pos] == '"') {
        ++pos;
        std::string out;
        while (pos < resp.size() && resp[pos] != '"') {
            if (resp[pos] == '\\' && pos + 1 < resp.size()) {
                out.push_back(resp[pos + 1]);
                pos += 2;
                continue;
            }
            out.push_back(resp[pos++]);
        }
        return out;
    }
    if (resp.compare(pos, 4, "true") == 0) return "true";
    if (resp.compare(pos, 5, "false") == 0) return "false";
    if (resp.compare(pos, 4, "null") == 0) return {};
    size_t end = pos;
    while (end < resp.size() && resp[end] != ',' && resp[end] != '}' && resp[end] != ']') ++end;
    return resp.substr(pos, end - pos);
}

} // namespace

RadioPlayer& RadioPlayer::instance() {
    static RadioPlayer p;
    return p;
}

RadioPlayer::~RadioPlayer() {
    play_gen_.fetch_add(1);
    if (worker_.joinable()) worker_.join();
    kill_mpv();
}

bool RadioPlayer::mpv_available() const { return !find_mpv_path().empty(); }

void RadioPlayer::set_listener(Listener fn) {
    std::lock_guard<std::mutex> lock(mu_);
    listener_ = std::move(fn);
}

void RadioPlayer::notify() {
    Listener fn;
    {
        std::lock_guard<std::mutex> lock(mu_);
        fn = listener_;
    }
    if (fn) fn();
}

void RadioPlayer::kill_mpv() {
    if (ipc_fd_ >= 0) {
        ::close(ipc_fd_);
        ipc_fd_ = -1;
    }
    if (mpv_pid_ > 0) {
        ::kill(mpv_pid_, SIGTERM);
        int status = 0;
        for (int i = 0; i < 20; ++i) {
            const pid_t r = ::waitpid(mpv_pid_, &status, WNOHANG);
            if (r == mpv_pid_ || (r < 0 && errno == ECHILD)) break;
            ::usleep(50000);
        }
        if (::waitpid(mpv_pid_, &status, WNOHANG) == 0) {
            ::kill(mpv_pid_, SIGKILL);
            ::waitpid(mpv_pid_, &status, 0);
        }
        mpv_pid_ = -1;
    }
    if (!ipc_path_.empty()) {
        ::unlink(ipc_path_.c_str());
        ipc_path_.clear();
    }
}

bool RadioPlayer::ensure_mpv() {
    g_mpv_launch_err.clear();
    if (mpv_pid_ > 0 && ipc_fd_ >= 0) {
        // Check still alive.
        if (::waitpid(mpv_pid_, nullptr, WNOHANG) == 0) return true;
        kill_mpv();
    }
    const std::string mpv_bin = find_mpv_path();
    if (mpv_bin.empty()) {
        g_mpv_launch_err = "mpv missing";
        return false;
    }

    ensure_audio_env();

    char sock_path[64];
    std::snprintf(sock_path, sizeof(sock_path), "/tmp/kvx-worldradio-%d.sock",
                  static_cast<int>(::getpid()));
    ipc_path_ = sock_path;
    ::unlink(ipc_path_.c_str());
    ::unlink(kMpvLogPath);

    // Build argv in this thread before spawn. play_list runs on a worker thread;
    // posix_spawn is safe there, fork()+malloc/std::string in the child is not.
    const std::string ipc_arg = std::string("--input-ipc-server=") + sock_path;
    // Stock: do not force an AO. `--ao=alsa` can block on device open before
    // the IPC socket appears, so mpv picks PipeWire/Pulse/ALSA itself.
    // Ghost OS: PipeWire holds the codec, and ALSA open fails. Pulse is a
    // socket connect and does not block the IPC socket.
    const bool pulse = is_ghostos();
    const char* ao = "--ao=pulse";
    char* argv[] = {const_cast<char*>(mpv_bin.c_str()),
                    const_cast<char*>("--no-video"),
                    const_cast<char*>("--vo=null"),
                    const_cast<char*>("--idle=yes"),
                    const_cast<char*>("--no-terminal"),
                    const_cast<char*>("--no-input-default-bindings"),
                    const_cast<char*>("--user-agent=WorldRadio/1.0"),
                    const_cast<char*>(ipc_arg.c_str()),
                    pulse ? const_cast<char*>(ao) : nullptr,
                    nullptr};

    posix_spawn_file_actions_t actions;
    if (::posix_spawn_file_actions_init(&actions) != 0) {
        g_mpv_launch_err = "spawn init failed";
        return false;
    }
    if (::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, kMpvLogPath,
                                           O_WRONLY | O_CREAT | O_TRUNC, 0644) != 0 ||
        ::posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) != 0 ||
        ::posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0) != 0) {
        ::posix_spawn_file_actions_destroy(&actions);
        g_mpv_launch_err = "spawn fds failed";
        return false;
    }

    pid_t pid = -1;
    const int rc = ::posix_spawn(&pid, mpv_bin.c_str(), &actions, nullptr, argv, environ);
    ::posix_spawn_file_actions_destroy(&actions);
    if (rc != 0 || pid <= 0) {
        g_mpv_launch_err = std::string("spawn ") + std::strerror(rc != 0 ? rc : errno);
        return false;
    }
    mpv_pid_ = pid;

    // Wait for the socket (up to ~5s).
    int child_status = 0;
    bool child_exited = false;
    for (int i = 0; i < 100; ++i) {
        const pid_t waited = ::waitpid(mpv_pid_, &child_status, WNOHANG);
        if (waited == mpv_pid_) {
            child_exited = true;
            mpv_pid_ = -1;
            break;
        }
        if (::access(ipc_path_.c_str(), F_OK) == 0) {
            ipc_fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
            if (ipc_fd_ >= 0) {
                sockaddr_un addr{};
                addr.sun_family = AF_UNIX;
                std::snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", ipc_path_.c_str());
                const socklen_t len = static_cast<socklen_t>(
                    offsetof(sockaddr_un, sun_path) + std::strlen(addr.sun_path) + 1);
                if (::connect(ipc_fd_, reinterpret_cast<sockaddr*>(&addr), len) == 0) {
                    const int flags = ::fcntl(ipc_fd_, F_GETFL, 0);
                    ::fcntl(ipc_fd_, F_SETFL, flags | O_NONBLOCK);
                    return true;
                }
                ::close(ipc_fd_);
                ipc_fd_ = -1;
            }
        }
        ::usleep(50000);
    }
    if (child_exited) {
        if (WIFEXITED(child_status)) {
            g_mpv_launch_err = "mpv exit " + std::to_string(WEXITSTATUS(child_status));
        } else if (WIFSIGNALED(child_status)) {
            g_mpv_launch_err = "mpv signal " + std::to_string(WTERMSIG(child_status));
        } else {
            g_mpv_launch_err = "mpv exited";
        }
    } else if (::access(ipc_path_.c_str(), F_OK) != 0) {
        g_mpv_launch_err = "mpv ipc missing";
    } else {
        g_mpv_launch_err = "mpv ipc connect failed";
    }
    kill_mpv();
    return false;
}

bool RadioPlayer::ipc_send(const std::string& json) {
    if (ipc_fd_ < 0) return false;
    const std::string msg = json + "\n";
    size_t off = 0;
    while (off < msg.size()) {
        const ssize_t n = ::write(ipc_fd_, msg.data() + off, msg.size() - off);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                ::usleep(10000);
                continue;
            }
            return false;
        }
        off += static_cast<size_t>(n);
    }
    return true;
}

std::string RadioPlayer::ipc_request(const std::string& json) {
    if (!ipc_send(json)) return {};
    std::string resp;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(800);
    while (std::chrono::steady_clock::now() < deadline) {
        pollfd pfd{};
        pfd.fd = ipc_fd_;
        pfd.events = POLLIN;
        const int pr = ::poll(&pfd, 1, 50);
        if (pr <= 0) continue;
        char buf[1024];
        const ssize_t n = ::read(ipc_fd_, buf, sizeof(buf));
        if (n <= 0) break;
        resp.append(buf, static_cast<size_t>(n));
        if (resp.find('\n') != std::string::npos) break;
    }
    return resp;
}

void RadioPlayer::mark_error(const std::string& msg) {
    state_ = RadioPlayState::Error;
    error_ = msg;
    icy_title_.clear();
}

void RadioPlayer::start_index_async(int index) {
    play_gen_.fetch_add(1);
    const int gen = play_gen_.load();
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this, index, gen]() {
        if (gen != play_gen_.load()) return;
        start_index(index);
    });
}

void RadioPlayer::start_index(int index) {
    RadioStation station;
    std::string early_err;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (index < 0 || index >= static_cast<int>(playlist_.size())) {
            mark_error("no station");
            early_err = error_;
        } else if (!link_up()) {
            mark_error("offline");
            early_err = error_;
        } else if (!mpv_available()) {
            mark_error("mpv not installed");
            early_err = error_;
        } else {
            index_ = index;
            state_ = RadioPlayState::Connecting;
            icy_title_.clear();
            error_.clear();
            retries_left_ = 2;
            station = playlist_[static_cast<size_t>(index_)];
        }
    }
    if (!early_err.empty()) {
        notify();
        return;
    }
    notify();

    if (!ensure_mpv()) {
        {
            std::lock_guard<std::mutex> lock(mu_);
            const std::string tip = read_mpv_log_tail();
            if (!tip.empty()) mark_error(tip);
            else if (!g_mpv_launch_err.empty()) mark_error(g_mpv_launch_err);
            else mark_error("mpv start failed");
        }
        notify();
        return;
    }

    std::string err;
    std::string url = radio_click_url(station.uuid, station.url_resolved, err);
    url = radio_resolve_stream(url, err);
    if (url.empty()) {
        {
            std::lock_guard<std::mutex> lock(mu_);
            mark_error(err.empty() ? "no stream url" : err);
        }
        notify();
        return;
    }

    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        current_url_ = url;
        const std::string cmd =
            std::string("{\"command\":[\"loadfile\",\"") + json_escape(url) + "\",\"replace\"]}";
        if (!ipc_send(cmd)) {
            mark_error("mpv load failed");
        } else {
            state_ = RadioPlayState::Playing;
            ok = true;
        }
        (void)ok;
    }
    notify();
}

void RadioPlayer::play_list(std::vector<RadioStation> list, int index) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        playlist_ = std::move(list);
    }
    start_index_async(index);
}

void RadioPlayer::play_station(const RadioStation& station) {
    play_list({station}, 0);
}

void RadioPlayer::seed_stopped(const RadioStation& station) {
    std::lock_guard<std::mutex> lock(mu_);
    playlist_ = {station};
    index_ = 0;
    state_ = RadioPlayState::Stopped;
    icy_title_.clear();
    error_.clear();
    current_url_.clear();
}

void RadioPlayer::pause() {
    std::lock_guard<std::mutex> lock(mu_);
    if (state_ != RadioPlayState::Playing) return;
    ipc_send("{\"command\":[\"set_property\",\"pause\",true]}");
    state_ = RadioPlayState::Paused;
}

void RadioPlayer::resume() {
    std::lock_guard<std::mutex> lock(mu_);
    if (state_ != RadioPlayState::Paused) return;
    ipc_send("{\"command\":[\"set_property\",\"pause\",false]}");
    state_ = RadioPlayState::Playing;
}

void RadioPlayer::toggle_pause() {
    RadioPlayState st;
    int idx = -1;
    {
        std::lock_guard<std::mutex> lock(mu_);
        st = state_;
        idx = index_;
    }
    if (st == RadioPlayState::Playing) pause();
    else if (st == RadioPlayState::Paused) resume();
    else if ((st == RadioPlayState::Stopped || st == RadioPlayState::Error) && idx >= 0) {
        start_index_async(idx);
    }
    notify();
}

void RadioPlayer::stop() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (ipc_fd_ >= 0) ipc_send("{\"command\":[\"stop\"]}");
        state_ = RadioPlayState::Stopped;
        icy_title_.clear();
        error_.clear();
        sleep_deadline_ = 0;
    }
    notify();
}

void RadioPlayer::next() {
    int next_i = -1;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (playlist_.empty()) return;
        next_i = index_ + 1;
        if (next_i >= static_cast<int>(playlist_.size())) next_i = 0;
    }
    start_index_async(next_i);
}

void RadioPlayer::previous() {
    int prev_i = -1;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (playlist_.empty()) return;
        prev_i = index_ - 1;
        if (prev_i < 0) prev_i = static_cast<int>(playlist_.size()) - 1;
    }
    start_index_async(prev_i);
}

RadioPlayerStatus RadioPlayer::status() const {
    std::lock_guard<std::mutex> lock(mu_);
    RadioPlayerStatus s;
    s.state = state_;
    s.icy_title = icy_title_;
    s.error = error_;
    s.playlist_index = index_;
    s.playlist_count = static_cast<int>(playlist_.size());
    if (index_ >= 0 && index_ < static_cast<int>(playlist_.size())) {
        s.station = playlist_[static_cast<size_t>(index_)];
    }
    return s;
}

bool RadioPlayer::is_active() const {
    std::lock_guard<std::mutex> lock(mu_);
    return state_ == RadioPlayState::Connecting || state_ == RadioPlayState::Playing ||
           state_ == RadioPlayState::Paused;
}

void RadioPlayer::set_sleep_minutes(int minutes) {
    std::lock_guard<std::mutex> lock(mu_);
    sleep_minutes_ = std::max(0, minutes);
    sleep_deadline_ = sleep_minutes_ > 0 ? now_sec() + sleep_minutes_ * 60 : 0;
}

int RadioPlayer::sleep_minutes() const {
    std::lock_guard<std::mutex> lock(mu_);
    return sleep_minutes_;
}

int RadioPlayer::sleep_remaining_sec() const {
    std::lock_guard<std::mutex> lock(mu_);
    if (sleep_deadline_ <= 0) return 0;
    const int64_t left = sleep_deadline_ - now_sec();
    return left > 0 ? static_cast<int>(left) : 0;
}

void RadioPlayer::poll() {
    bool should_retry = false;
    bool should_stop_sleep = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (sleep_deadline_ > 0 && now_sec() >= sleep_deadline_) {
            sleep_deadline_ = 0;
            sleep_minutes_ = 0;
            should_stop_sleep = true;
        }
        if (ipc_fd_ < 0 || mpv_pid_ <= 0) {
            // fall through after lock
        } else if (state_ == RadioPlayState::Playing || state_ == RadioPlayState::Connecting ||
                   state_ == RadioPlayState::Paused) {
            // Alive?
            if (::waitpid(mpv_pid_, nullptr, WNOHANG) > 0) {
                mpv_pid_ = -1;
                ipc_fd_ = -1;
                if (retries_left_ > 0 && !current_url_.empty()) {
                    --retries_left_;
                    should_retry = true;
                } else {
                    mark_error("stream ended");
                }
            } else {
                const std::string pause_resp =
                    ipc_request("{\"command\":[\"get_property\",\"pause\"]}");
                const std::string pause_val = extract_json_string(pause_resp, "data");
                if (pause_val == "true" && state_ == RadioPlayState::Playing) {
                    state_ = RadioPlayState::Paused;
                } else if (pause_val == "false" && state_ == RadioPlayState::Paused) {
                    state_ = RadioPlayState::Playing;
                }

                const std::string meta =
                    ipc_request("{\"command\":[\"get_property\",\"metadata\"]}");
                std::string title = extract_json_string(meta, "icy-title");
                if (title.empty()) title = extract_json_string(meta, "icy_title");
                if (title.empty()) title = extract_json_string(meta, "title");
                if (!title.empty() && title != icy_title_) icy_title_ = title;

                if (state_ == RadioPlayState::Connecting) state_ = RadioPlayState::Playing;
            }
        }
    }
    if (should_stop_sleep) {
        stop();
        return;
    }
    if (should_retry) {
        std::lock_guard<std::mutex> lock(mu_);
        if (ensure_mpv()) {
            const std::string cmd = std::string("{\"command\":[\"loadfile\",\"") +
                                    json_escape(current_url_) + "\",\"replace\"]}";
            if (ipc_send(cmd)) {
                state_ = RadioPlayState::Playing;
                error_.clear();
            } else {
                mark_error("reconnect failed");
            }
        } else {
            mark_error("reconnect failed");
        }
    }
    notify();
}

const char* radio_play_state_text(RadioPlayState s) {
    switch (s) {
    case RadioPlayState::Stopped:
        return N_("Stopped");
    case RadioPlayState::Connecting:
        return N_("Connecting");
    case RadioPlayState::Playing:
        return N_("Playing");
    case RadioPlayState::Paused:
        return N_("Paused");
    case RadioPlayState::Error:
        return "Error"; // i18n-ignore: error
    }
    return "";
}

} // namespace platform

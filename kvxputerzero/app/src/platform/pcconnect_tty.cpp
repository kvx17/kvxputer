#include "pcconnect_tty.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace platform {
namespace {

constexpr int kTIOCMBIC = 0x5417;
constexpr int kTIOCM_DTR = 0x002;
constexpr int kTIOCM_RTS = 0x004;

void clear_dtr_rts(int fd) {
    int bits = kTIOCM_DTR | kTIOCM_RTS;
    ::ioctl(fd, kTIOCMBIC, &bits);
}

std::string extract_quoted(const std::string& line, size_t from) {
    auto q1 = line.find('"', from);
    if (q1 == std::string::npos) return {};
    auto q2 = line.find('"', q1 + 1);
    if (q2 == std::string::npos) return {};
    return line.substr(q1 + 1, q2 - q1 - 1);
}

} // namespace

std::string json_get_string(const std::string& line, const char* key) {
    const std::string pat = std::string("\"") + key + "\"";
    auto p = line.find(pat);
    if (p == std::string::npos) return {};
    p = line.find(':', p + pat.size());
    if (p == std::string::npos) return {};
    return extract_quoted(line, p);
}

bool json_get_bool(const std::string& line, const char* key, bool fallback) {
    const std::string pat = std::string("\"") + key + "\"";
    auto p = line.find(pat);
    if (p == std::string::npos) return fallback;
    p = line.find(':', p + pat.size());
    if (p == std::string::npos) return fallback;
    auto rest = line.substr(p + 1);
    while (!rest.empty() && (rest[0] == ' ' || rest[0] == '\t')) rest.erase(rest.begin());
    if (rest.rfind("true", 0) == 0) return true;
    if (rest.rfind("false", 0) == 0) return false;
    return fallback;
}

std::vector<std::string> json_get_string_array(const std::string& line, const char* key) {
    std::vector<std::string> out;
    const std::string pat = std::string("\"") + key + "\"";
    auto p = line.find(pat);
    if (p == std::string::npos) return out;
    p = line.find('[', p);
    if (p == std::string::npos) return out;
    auto end = line.find(']', p);
    if (end == std::string::npos) return out;
    std::string body = line.substr(p + 1, end - p - 1);
    size_t i = 0;
    while (i < body.size()) {
        auto q1 = body.find('"', i);
        if (q1 == std::string::npos) break;
        auto q2 = body.find('"', q1 + 1);
        if (q2 == std::string::npos) break;
        out.push_back(body.substr(q1 + 1, q2 - q1 - 1));
        i = q2 + 1;
    }
    return out;
}

PcConnectSession::~PcConnectSession() { close(); }

bool PcConnectSession::open(const std::string& path, std::string& error) {
    error.clear();
    close();
    fd_ = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd_ < 0) {
        error = std::string("open failed: ") + path;
        return false;
    }
    termios tio{};
    if (tcgetattr(fd_, &tio) != 0) {
        error = "tcgetattr failed";
        close();
        return false;
    }
    cfmakeraw(&tio);
    cfsetispeed(&tio, B115200);
    cfsetospeed(&tio, B115200);
    tio.c_cflag |= (CLOCAL | CREAD);
    tio.c_cflag &= ~HUPCL;
    if (tcsetattr(fd_, TCSANOW, &tio) != 0) {
        error = "tcsetattr failed";
        close();
        return false;
    }
    clear_dtr_rts(fd_);
    port_ = path;
    buf_.clear();
    return true;
}

void PcConnectSession::close() {
    if (fd_ >= 0) {
        clear_dtr_rts(fd_);
        ::close(fd_);
        fd_ = -1;
    }
    buf_.clear();
}

bool PcConnectSession::write_line(const std::string& line, std::string& error) {
    if (fd_ < 0) {
        error = "port closed";
        return false;
    }
    std::string out = line;
    if (out.empty() || out.back() != '\n') out.push_back('\n');
    const char* p = out.data();
    size_t left = out.size();
    while (left) {
        ssize_t n = ::write(fd_, p, left);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
            error = "write failed";
            return false;
        }
        p += n;
        left -= static_cast<size_t>(n);
    }
    return true;
}

std::string PcConnectSession::read_line(int timeout_ms, bool& hangup) {
    hangup = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
        auto nl = buf_.find('\n');
        if (nl != std::string::npos) {
            std::string line = buf_.substr(0, nl);
            buf_.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            return line;
        }
        if (fd_ < 0) {
            hangup = true;
            return {};
        }
        auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return {};
        char tmp[256];
        ssize_t n = ::read(fd_, tmp, sizeof(tmp));
        if (n > 0) {
            buf_.append(tmp, static_cast<size_t>(n));
            continue;
        }
        if (n == 0) {
            hangup = true;
            return {};
        }
        if (errno != EAGAIN && errno != EWOULDBLOCK) {
            hangup = true;
            return {};
        }
        usleep(20000);
    }
}

bool PcConnectSession::hello(PcConnectDevice& out, std::string& error, int timeout_ms) {
    if (!write_line("hello", error)) return false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        bool hangup = false;
        std::string line = read_line(200, hangup);
        if (hangup) {
            error = "device disconnected";
            return false;
        }
        if (line.empty() || line[0] != '{') continue;
        if (json_get_string(line, "evt") != "hello") continue;
        out.port = port_;
        out.name = json_get_string(line, "name");
        out.board = json_get_string(line, "board");
        out.mac = json_get_string(line, "mac");
        out.version = json_get_string(line, "version");
        out.ready = json_get_bool(line, "ready", false);
        out.apps = json_get_string_array(line, "apps");
        return true;
    }
    error = "no hello response";
    return false;
}

bool PcConnectSession::ensure_ready(PcConnectDevice& out, std::string& error, int timeout_ms) {
    if (!hello(out, error, 3000)) return false;
    if (out.ready) return true;
    if (!write_line("pcconnect", error)) return false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        usleep(400000);
        if (hello(out, error, 2000) && out.ready) return true;
    }
    error = "timed out opening PC Connect";
    return false;
}

bool PcConnectSession::stop(std::string& error) {
    return write_line("stop", error);
}

std::vector<std::string> pcconnect_list_ports() {
    std::vector<std::string> out;
    DIR* d = ::opendir("/dev");
    if (d) {
        while (auto* ent = ::readdir(d)) {
            const std::string name = ent->d_name;
            if (name.rfind("ttyACM", 0) == 0 || name.rfind("ttyUSB", 0) == 0) {
                out.push_back("/dev/" + name);
            }
        }
        ::closedir(d);
    }
    if (const char* extra = std::getenv("KVX_PCCONNECT_PORTS")) {
        std::string s(extra);
        size_t i = 0;
        while (i < s.size()) {
            auto c = s.find(',', i);
            std::string p = s.substr(i, c == std::string::npos ? std::string::npos : c - i);
            if (!p.empty() && std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
            if (c == std::string::npos) break;
            i = c + 1;
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<PcConnectDevice> pcconnect_scan(std::string& error) {
    error.clear();
    std::vector<PcConnectDevice> found;
    for (const auto& port : pcconnect_list_ports()) {
        PcConnectSession sess;
        std::string err;
        if (!sess.open(port, err)) continue;
        PcConnectDevice dev;
        if (!sess.hello(dev, err, 1500)) continue;
        if (!dev.ready) {
            PcConnectDevice ready = dev;
            std::string e2;
            if (sess.ensure_ready(ready, e2, 12000)) dev = ready;
        }
        found.push_back(dev);
        sess.close();
    }
    if (found.empty()) error = "no device answered hello";
    return found;
}

} // namespace platform

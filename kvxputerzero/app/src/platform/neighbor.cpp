#include "neighbor.h"

#include <csignal>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace platform {
namespace {

std::string helper_path() {
    const char* installed = "/usr/lib/kvxputerzero/kvxputerzero-netdiag";
    if (::access(installed, X_OK) == 0) return installed;
    // Fall back to a binary next to the running executable (desktop build).
    char exe[4096];
    const ssize_t n = ::readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        exe[n] = '\0';
        std::string dir(exe);
        const auto slash = dir.find_last_of('/');
        if (slash != std::string::npos) {
            const std::string cand = dir.substr(0, slash) + "/kvxputerzero-netdiag";
            if (::access(cand.c_str(), X_OK) == 0) return cand;
        }
    }
    return {};
}

std::string read_line(int fd) {
    std::string line;
    char c;
    while (::read(fd, &c, 1) == 1) {
        if (c == '\n') break;
        line.push_back(c);
    }
    return line;
}

void parse_nbr(const std::string& line, NeighborInfo& info) {
    NeighborInfo n;
    n.valid = true;
    size_t pos = 0;
    while (pos < line.size()) {
        auto bar = line.find('|', pos);
        const std::string tok = line.substr(pos, bar == std::string::npos ? std::string::npos : bar - pos);
        pos = bar == std::string::npos ? line.size() : bar + 1;
        const auto eq = tok.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = tok.substr(0, eq);
        const std::string v = tok.substr(eq + 1);
        if (k == "sw") n.sw = v;
        else if (k == "port") n.port = v;
        else if (k == "pdesc") n.pdesc = v;
        else if (k == "mgmt") n.mgmt = v;
        else if (k == "poe") n.poe = v;
        else if (k == "sduplex") n.sduplex = v;
        else if (k == "eap") n.eap = v;
        else if (k == "src") n.src = v;
        else if (k == "nvlan") n.nvlan = std::atoi(v.c_str());
        else if (k == "vvlan") n.vvlan = std::atoi(v.c_str());
        else if (k == "sspeed") n.sspeed = std::atoi(v.c_str());
    }
    info = n;
}

} // namespace

NeighborListener::~NeighborListener() { stop(); }

bool NeighborListener::start(const std::string& iface, std::string& error) {
    stop();
    const std::string path = helper_path();
    if (path.empty()) {
        error = "netdiag helper not installed";
        return false;
    }
    int fds[2];
    if (::pipe(fds) != 0) {
        error = "pipe failed";
        return false;
    }
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        error = "fork failed";
        return false;
    }
    if (pid == 0) {
        ::dup2(fds[1], STDOUT_FILENO);
        ::close(fds[0]);
        ::close(fds[1]);
        const char* argv[] = {path.c_str(), "lldp", iface.c_str(), nullptr};
        ::execv(path.c_str(), const_cast<char* const*>(argv));
        _exit(127);
    }
    ::close(fds[1]);
    // First line tells us OK or ERR (blocking is fine: helper prints it immediately).
    const std::string first = read_line(fds[0]);
    if (first.rfind("OK", 0) != 0) {
        error = first.rfind("ERR", 0) == 0 ? first.substr(4) : "helper did not start";
        ::close(fds[0]);
        ::kill(pid, SIGTERM);
        ::waitpid(pid, nullptr, 0);
        return false;
    }
    pid_ = pid;
    stop_ = false;
    running_ = true;
    thr_ = std::thread(&NeighborListener::thread_main, this, fds[0]);
    return true;
}

void NeighborListener::thread_main(int rfd) {
    std::string buf;
    char tmp[512];
    ::fcntl(rfd, F_SETFL, O_NONBLOCK);
    while (!stop_) {
        const ssize_t n = ::read(rfd, tmp, sizeof(tmp));
        if (n > 0) {
            buf.append(tmp, static_cast<size_t>(n));
            size_t nl;
            while ((nl = buf.find('\n')) != std::string::npos) {
                const std::string line = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                if (line.rfind("NBR", 0) == 0) {
                    std::lock_guard<std::mutex> lock(mu_);
                    parse_nbr(line, info_);
                }
            }
        } else if (n == 0) {
            break;  // helper exited
        } else {
            usleep(80 * 1000);
        }
    }
    ::close(rfd);
    running_ = false;
}

void NeighborListener::stop() {
    stop_ = true;
    if (pid_ > 0) {
        ::kill(pid_, SIGTERM);
        ::waitpid(pid_, nullptr, 0);
        pid_ = -1;
    }
    if (thr_.joinable()) thr_.join();
    running_ = false;
    std::lock_guard<std::mutex> lock(mu_);
    info_ = NeighborInfo{};
}

NeighborInfo NeighborListener::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return info_;
}

} // namespace platform

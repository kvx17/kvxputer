#include "netdiag.h"

#include <csignal>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace platform {

std::string netdiag_path() {
    const char* installed = "/usr/lib/kvxputerzero/kvxputerzero-netdiag";
    if (::access(installed, X_OK) == 0) return installed;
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

bool run_netdiag(const std::vector<std::string>& args,
                 const std::function<void(const std::string&)>& on_line, const bool* cancel) {
    const std::string path = netdiag_path();
    if (path.empty()) return false;
    int fds[2];
    if (::pipe(fds) != 0) return false;
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        return false;
    }
    if (pid == 0) {
        ::dup2(fds[1], STDOUT_FILENO);
        ::close(fds[0]);
        ::close(fds[1]);
        std::vector<const char*> argv;
        argv.push_back(path.c_str());
        for (const auto& a : args) argv.push_back(a.c_str());
        argv.push_back(nullptr);
        ::execv(path.c_str(), const_cast<char* const*>(argv.data()));
        _exit(127);
    }
    ::close(fds[1]);
    ::fcntl(fds[0], F_SETFL, O_NONBLOCK);
    std::string buf;
    char tmp[512];
    bool killed = false;
    for (;;) {
        if (cancel && *cancel && !killed) {
            ::kill(pid, SIGTERM);
            killed = true;
        }
        const ssize_t n = ::read(fds[0], tmp, sizeof(tmp));
        if (n > 0) {
            buf.append(tmp, static_cast<size_t>(n));
            size_t nl;
            while ((nl = buf.find('\n')) != std::string::npos) {
                const std::string line = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                if (on_line) on_line(line);
            }
        } else if (n == 0) {
            break;
        } else {
            int status = 0;
            if (::waitpid(pid, &status, WNOHANG) == pid) break;
            ::usleep(60 * 1000);
        }
    }
    ::close(fds[0]);
    int status = 0;
    if (killed) ::kill(pid, SIGKILL);
    ::waitpid(pid, &status, 0);
    return true;
}

} // namespace platform

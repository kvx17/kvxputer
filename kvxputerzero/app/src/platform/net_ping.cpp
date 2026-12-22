#include "net_ping.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace platform {
namespace {

// Parse "...icmp_seq=N ... time=X ms" or "no answer yet for icmp_seq=N".
bool parse_line(const char* line, PingReply& out) {
    const char* sq = std::strstr(line, "icmp_seq=");
    if (!sq) return false;
    out.seq = std::atoi(sq + 9);
    const char* nono = std::strstr(line, "no answer yet");
    if (nono) {
        out.lost = true;
        out.rtt_ms = 0.0;
        return true;
    }
    const char* tm = std::strstr(line, "time=");
    if (!tm) return false;
    out.lost = false;
    out.rtt_ms = std::atof(tm + 5);
    return true;
}

} // namespace

void run_ping(const std::string& host, const std::string& iface, int count,
              const std::function<void(const PingReply&)>& on_reply, const bool* cancel) {
    if (host.empty()) return;
    int fds[2];
    if (::pipe(fds) != 0) return;

    const std::string cnt = std::to_string(count);
    std::vector<const char*> argv = {"ping", "-n", "-O", "-W", "1", "-i", "1", "-c", cnt.c_str()};
    if (!iface.empty()) {
        argv.push_back("-I");
        argv.push_back(iface.c_str());
    }
    argv.push_back(host.c_str());
    argv.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        return;
    }
    if (pid == 0) {
        ::dup2(fds[1], STDOUT_FILENO);
        ::dup2(fds[1], STDERR_FILENO);
        ::close(fds[0]);
        ::close(fds[1]);
        ::execvp("ping", const_cast<char* const*>(argv.data()));
        _exit(127);
    }
    ::close(fds[1]);
    // Non-blocking reads so we can poll the cancel flag.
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
                PingReply r;
                if (parse_line(line.c_str(), r) && on_reply) on_reply(r);
            }
        } else if (n == 0) {
            break;  // EOF: child closed stdout
        } else {
            // EAGAIN: no data yet. Reap if the child has exited, else wait briefly.
            int status = 0;
            if (::waitpid(pid, &status, WNOHANG) == pid) break;
            ::usleep(50 * 1000);
        }
    }
    ::close(fds[0]);
    int status = 0;
    if (!killed) {
        ::waitpid(pid, &status, 0);
    } else {
        ::kill(pid, SIGKILL);
        ::waitpid(pid, &status, 0);
    }
}

} // namespace platform

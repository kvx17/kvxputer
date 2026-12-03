// kvxputerzero-honeypot — privileged low-port TCP honeypot.
// Grant: sudo setcap cap_net_bind_service+ep <this binary>
//
// Usage: kvxputerzero-honeypot
// Stdin:  "Q\n" quit
// Stdout: text lines
//   OK
//   listening 22,23,80
//   bind 22 failed: Permission denied
//   1.2.3.4:5678 -> :22 ...
//   or a single ERR line on fatal failure.

#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

volatile sig_atomic_t g_stop = 0;

void on_signal(int) { g_stop = 1; }

void set_nonblock(int fd) {
    const int fl = ::fcntl(fd, F_GETFL, 0);
    if (fl >= 0) ::fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

int listen_port(uint16_t port, std::string& err) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        err = std::strerror(errno);
        return -1;
    }
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) != 0 || ::listen(fd, 16) != 0) {
        err = std::strerror(errno);
        ::close(fd);
        return -1;
    }
    set_nonblock(fd);
    return fd;
}

std::string peer_string(const sockaddr_in& sa) {
    char ip[INET_ADDRSTRLEN] = {};
    ::inet_ntop(AF_INET, &sa.sin_addr, ip, sizeof(ip));
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s:%u", ip, static_cast<unsigned>(ntohs(sa.sin_port)));
    return buf;
}

bool stdin_quit() {
    pollfd p{STDIN_FILENO, POLLIN, 0};
    if (::poll(&p, 1, 0) <= 0) return false;
    char buf[32];
    const ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
    if (n <= 0) return true; // EOF
    for (ssize_t i = 0; i < n; ++i) {
        if (buf[i] == 'Q' || buf[i] == 'q') return true;
    }
    return false;
}

} // namespace

int main() {
    std::signal(SIGTERM, on_signal);
    std::signal(SIGINT, on_signal);

    const uint16_t ports[] = {22, 23, 80};
    std::vector<std::pair<int, uint16_t>> ls;
    for (uint16_t p : ports) {
        std::string err;
        const int fd = listen_port(p, err);
        if (fd < 0) {
            // Port 22 is often taken by sshd — still useful to report, not fatal alone.
            if (err.find("Address already in use") != std::string::npos ||
                err.find("address already in use") != std::string::npos) {
                std::printf("bind %u skipped: already in use\n", static_cast<unsigned>(p));
            } else {
                std::printf("bind %u failed: %s\n", static_cast<unsigned>(p), err.c_str());
            }
            std::fflush(stdout);
        } else {
            ls.emplace_back(fd, p);
        }
    }
    if (ls.empty()) {
        std::printf("ERR no ports bound\n");
        std::fflush(stdout);
        return 1;
    }

    std::string plist;
    for (const auto& l : ls) {
        if (!plist.empty()) plist += ",";
        plist += std::to_string(l.second);
    }
    std::printf("OK\n");
    std::printf("listening %s\n", plist.c_str());
    std::fflush(stdout);

    int hits = 0;
    while (!g_stop) {
        if (stdin_quit()) break;
        std::vector<pollfd> pfds;
        pfds.reserve(ls.size());
        for (const auto& l : ls) pfds.push_back({l.first, POLLIN, 0});
        const int pr = ::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), 250);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;
        for (size_t i = 0; i < pfds.size(); ++i) {
            if (!(pfds[i].revents & POLLIN)) continue;
            sockaddr_in sa{};
            socklen_t len = sizeof(sa);
            const int cfd = ::accept(ls[i].first, reinterpret_cast<sockaddr*>(&sa), &len);
            if (cfd < 0) continue;
            ++hits;
            std::string first;
            pollfd cp{cfd, POLLIN, 0};
            if (::poll(&cp, 1, 250) > 0) {
                char buf[64];
                const ssize_t n = ::recv(cfd, buf, sizeof(buf), MSG_DONTWAIT);
                if (n > 0) first.assign(buf, static_cast<size_t>(n));
            }
            const char* reply = "honeypot\n";
            (void)::send(cfd, reply, std::strlen(reply), MSG_NOSIGNAL);
            ::close(cfd);
            for (char& c : first) {
                if (c < 32 || c > 126) c = '.';
            }
            if (first.size() > 24) first.resize(24);
            std::printf("%s -> :%u %s\n", peer_string(sa).c_str(),
                        static_cast<unsigned>(ls[i].second), first.c_str());
            std::printf("hits %d\n", hits);
            std::fflush(stdout);
        }
    }

    for (auto& l : ls) ::close(l.first);
    return 0;
}

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "traceroute.h"

#include <cstring>
#include <ctime>

#include <arpa/inet.h>
#include <linux/errqueue.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace platform {
namespace {

double now_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

} // namespace

void run_traceroute(const std::string& host, const std::string& iface, int max_hops,
                    const std::function<void(const TraceHop&)>& on_hop, const bool* cancel) {
    if (host.empty()) return;

    // Resolve to one IPv4 address.
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) return;
    sockaddr_in dest{};
    std::memcpy(&dest, res->ai_addr, sizeof(sockaddr_in));
    freeaddrinfo(res);

    const char* payload = "kvx trace";
    int silent = 0;
    for (int ttl = 1; ttl <= max_hops; ++ttl) {
        if (cancel && *cancel) return;

        int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) return;
        int on = 1;
        ::setsockopt(fd, IPPROTO_IP, IP_TTL, &ttl, sizeof(ttl));
        ::setsockopt(fd, IPPROTO_IP, IP_RECVERR, &on, sizeof(on));
        if (!iface.empty())
            ::setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, iface.c_str(),
                         static_cast<socklen_t>(iface.size()));

        sockaddr_in to = dest;
        to.sin_port = htons(static_cast<uint16_t>(33434 + ttl));
        const double t0 = now_ms();
        ::sendto(fd, payload, std::strlen(payload), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));

        TraceHop hop;
        hop.ttl = ttl;
        hop.timeout = true;

        // Wait up to 1.5s for the ICMP error on the error queue.
        const double deadline = t0 + 1500.0;
        for (;;) {
            const double remain = deadline - now_ms();
            if (remain <= 0) break;
            pollfd pfd{fd, POLLIN | POLLERR, 0};
            const int pr = ::poll(&pfd, 1, static_cast<int>(remain));
            if (pr <= 0) break;

            char cbuf[512];
            char dbuf[256];
            iovec iov{dbuf, sizeof(dbuf)};
            sockaddr_in from{};
            msghdr msg{};
            msg.msg_name = &from;
            msg.msg_namelen = sizeof(from);
            msg.msg_iov = &iov;
            msg.msg_iovlen = 1;
            msg.msg_control = cbuf;
            msg.msg_controllen = sizeof(cbuf);
            const ssize_t n = ::recvmsg(fd, &msg, MSG_ERRQUEUE);
            if (n < 0) continue;
            for (cmsghdr* cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
                if (cm->cmsg_level != IPPROTO_IP || cm->cmsg_type != IP_RECVERR) continue;
                auto* ee = reinterpret_cast<sock_extended_err*>(CMSG_DATA(cm));
                if (ee->ee_origin != SO_EE_ORIGIN_ICMP) continue;
                auto* off = reinterpret_cast<sockaddr_in*>(SO_EE_OFFENDER(ee));
                char ip[INET_ADDRSTRLEN] = {0};
                if (off->sin_family == AF_INET)
                    inet_ntop(AF_INET, &off->sin_addr, ip, sizeof(ip));
                hop.ip = ip;
                hop.rtt_ms = now_ms() - t0;
                hop.timeout = false;
                // type 3 = dest unreachable (port unreach code 3 => reached); 11 = TTL expired.
                if (ee->ee_type == 3) hop.reached = true;
            }
            if (!hop.timeout) break;
        }
        ::close(fd);

        if (on_hop) on_hop(hop);
        if (hop.reached) return;
        silent = hop.timeout ? silent + 1 : 0;
        if (silent >= 5) return;  // give up after five silent hops
    }
}

} // namespace platform

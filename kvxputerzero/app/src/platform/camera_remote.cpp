#include "camera_remote.h"

#include "file_share_server.h"  // listen_first_free(), lan_url()
#include "net_info.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace platform {
namespace {

// Minimal single-screen remote UI: live preview image + three control buttons.
// Polls /snap.jpg for the frame and /state for the status line.
const char* kPage = R"HTML(<!doctype html><html><head><meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1">
<title>kvxputer camera</title><style>
body{margin:0;background:#111;color:#eee;font:16px system-ui,sans-serif;text-align:center}
#v{width:100%;max-width:480px;background:#000;display:block;margin:0 auto}
#s{padding:8px;min-height:20px;color:#8f8}
.row{display:flex;gap:8px;justify-content:center;padding:8px;max-width:480px;margin:0 auto}
button{flex:1;padding:16px 0;font-size:18px;border:0;border-radius:8px;background:#333;color:#eee}
button:active{background:#555}
#shot{background:#a22}#rec{background:#226}
</style></head><body>
<img id=v src="/snap.jpg">
<div id=s>-</div>
<div class=row><button onclick="d('prev')">&#9664; Filter</button><button onclick="d('next')">Filter &#9654;</button></div>
<div class=row><button id=shot onclick="d('shutter')">Shutter</button><button id=rec onclick="d('record')">Rec</button></div>
<script>
function d(a){fetch('/do?a='+a).then(r=>r.json()).then(st)}
function st(j){document.getElementById('s').textContent=
 j.filter+(j.me?(' x'+j.me):'')+(j.recording?'  REC':'')+'  '+j.status}
setInterval(()=>{document.getElementById('v').src='/snap.jpg?t='+Date.now()},400);
setInterval(()=>{fetch('/state').then(r=>r.json()).then(st)},800);
</script></body></html>)HTML";

void set_nonblock(int fd, bool on) {
    const int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0) return;
    fcntl(fd, F_SETFL, on ? (fl | O_NONBLOCK) : (fl & ~O_NONBLOCK));
}

bool send_all(int fd, const void* data, size_t len) {
    const char* p = static_cast<const char*>(data);
    size_t sent = 0;
    while (sent < len) {
        const ssize_t n = ::send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

void send_response(int fd, int code, const char* reason, const char* ctype, const void* body, size_t len) {
    char h[256];
    const int n = std::snprintf(h, sizeof(h),
                                "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                                "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                                code, reason, ctype, len);
    if (n <= 0) return;
    if (!send_all(fd, h, static_cast<size_t>(n))) return;
    if (body && len) send_all(fd, body, len);
}

std::string json_escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '"' || c == '\\') out.push_back('\\');
        if (c == '\n' || c == '\r') continue;
        out.push_back(c);
    }
    return out;
}

} // namespace

CameraRemote::~CameraRemote() {
    stop();
}

void CameraRemote::start() {
    if (started_) return;
    started_ = true;
    cancel_ = false;
    thread_ = std::thread([this]() { run(); });
}

void CameraRemote::stop() {
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
    started_ = false;
    running_ = false;
}

std::string CameraRemote::url() const {
    std::lock_guard<std::mutex> lock(mu_);
    return url_;
}

std::string CameraRemote::error() const {
    std::lock_guard<std::mutex> lock(mu_);
    return error_;
}

bool CameraRemote::pop_command(CamRemoteCmd& out) {
    std::lock_guard<std::mutex> lock(mu_);
    if (cmds_.empty()) return false;
    out = cmds_.front();
    cmds_.pop_front();
    return true;
}

void CameraRemote::publish_state(const CamRemoteState& s) {
    std::lock_guard<std::mutex> lock(mu_);
    state_ = s;
}

void CameraRemote::publish_jpeg(const std::vector<uint8_t>& jpeg) {
    std::lock_guard<std::mutex> lock(mu_);
    jpeg_ = jpeg;
}

void CameraRemote::run() {
    auto listen = tools::file_share::listen_first_free(8088, 8099);
    if (listen.fd < 0) {
        std::lock_guard<std::mutex> lock(mu_);
        error_ = listen.error.empty() ? "listen failed" : listen.error;
        return;
    }
    std::string url_err;
    std::string url = tools::file_share::lan_url(listen.port, url_err);
    if (url.empty()) {
        // A hotspot/AP interface often isn't the default route; use the first up
        // interface that has an IPv4 (prefer WiFi, which is the hotspot here).
        std::string e;
        const auto ifaces = list_net_ifaces(e);
        const NetIface* best = nullptr;
        for (const auto& i : ifaces) {
            if (i.ipv4.empty() || i.ipv4 == "127.0.0.1") continue;
            if (!best || (i.kind == "wifi" && best->kind != "wifi")) best = &i;
        }
        if (best) {
            char b[64];
            std::snprintf(b, sizeof(b), "http://%s:%u/", best->ipv4.c_str(),
                          static_cast<unsigned>(listen.port));
            url = b;
            url_err.clear();
        }
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        url_ = url;
        error_ = url.empty() ? url_err : std::string();
    }
    running_ = true;
    while (!cancel_) {
        pollfd p{listen.fd, POLLIN, 0};
        if (::poll(&p, 1, 200) <= 0) continue;
        const int cfd = ::accept(listen.fd, nullptr, nullptr);
        if (cfd < 0) continue;
        set_nonblock(cfd, false);
        handle(cfd);
        ::close(cfd);
    }
    ::close(listen.fd);
    running_ = false;
}

void CameraRemote::handle(int fd) {
    std::string req;
    char buf[1024];
    int idle = 0;
    while (!cancel_ && idle < 20 && req.size() < 4096) {
        pollfd p{fd, POLLIN, 0};
        if (::poll(&p, 1, 100) <= 0) {
            ++idle;
            continue;
        }
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.append(buf, static_cast<size_t>(n));
        if (req.find("\r\n\r\n") != std::string::npos) break;
    }
    // Request target is the second token of the first line.
    std::istringstream iss(req);
    std::string method, target;
    iss >> method >> target;
    std::string path = target;
    std::string query;
    const auto q = target.find('?');
    if (q != std::string::npos) {
        path = target.substr(0, q);
        query = target.substr(q + 1);
    }

    if (path == "/" || path.empty()) {
        send_response(fd, 200, "OK", "text/html; charset=utf-8", kPage, std::strlen(kPage));
        return;
    }
    if (path == "/snap.jpg") {
        std::vector<uint8_t> jpeg;
        {
            std::lock_guard<std::mutex> lock(mu_);
            jpeg = jpeg_;
        }
        if (jpeg.empty()) {
            send_response(fd, 503, "Unavailable", "text/plain", "no frame", 8);
            return;
        }
        send_response(fd, 200, "OK", "image/jpeg", jpeg.data(), jpeg.size());
        return;
    }
    if (path == "/do") {
        // a=shutter|next|prev|record
        std::string a;
        const auto k = query.find("a=");
        if (k != std::string::npos) {
            a = query.substr(k + 2);
            const auto amp = a.find('&');
            if (amp != std::string::npos) a = a.substr(0, amp);
        }
        CamRemoteCmd cmd;
        bool ok = true;
        if (a == "shutter") cmd = CamRemoteCmd::Shutter;
        else if (a == "next") cmd = CamRemoteCmd::FilterNext;
        else if (a == "prev") cmd = CamRemoteCmd::FilterPrev;
        else if (a == "record") cmd = CamRemoteCmd::RecordToggle;
        else ok = false;
        if (ok) {
            std::lock_guard<std::mutex> lock(mu_);
            if (cmds_.size() < 8) cmds_.push_back(cmd);
        }
        // fall through to return current state
    }
    if (path == "/state" || path == "/do") {
        CamRemoteState s;
        {
            std::lock_guard<std::mutex> lock(mu_);
            s = state_;
        }
        std::ostringstream js;
        js << "{\"filter\":\"" << json_escape(s.filter) << "\",\"status\":\"" << json_escape(s.status)
           << "\",\"recording\":" << (s.recording ? "true" : "false") << ",\"me\":" << s.me_shots << "}";
        const std::string body = js.str();
        send_response(fd, 200, "OK", "application/json", body.data(), body.size());
        return;
    }
    send_response(fd, 404, "Not Found", "text/plain", "nf", 2);
}

} // namespace platform

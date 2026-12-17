#include "map_gateway.h"

#include "map_limits.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <thread>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <csignal>
#include <unistd.h>

namespace platform {
namespace {

namespace fs = std::filesystem;
using namespace map_limits;

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

int64_t unix_day() {
    return static_cast<int64_t>(std::time(nullptr)) / 86400;
}

bool have_cmd(const char* name) {
    const std::string cmd = std::string("command -v ") + name + " >/dev/null 2>&1";
    return std::system(cmd.c_str()) == 0;
}

std::string url_encode(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
            c == '_' || c == '.' || c == '~')
            o.push_back(static_cast<char>(c));
        else {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            o += buf;
        }
    }
    return o;
}

int64_t free_bytes(const std::string& path) {
    struct statvfs st {};
    if (statvfs(path.c_str(), &st) != 0) return 0;
    return static_cast<int64_t>(st.f_bavail) * static_cast<int64_t>(st.f_frsize);
}

} // namespace

MapGateway::MapGateway() {
    day_ = unix_day();
    transport_ = [this](const MapHttpRequest& r) { return do_curl(r); };
}

MapGateway& map_gateway() {
    static MapGateway g;
    return g;
}

void MapGateway::set_transport(MapHttpTransport t) {
    std::lock_guard<std::mutex> lock(mu_);
    transport_ = std::move(t);
}

void MapGateway::set_kill_switch(bool on) {
    std::lock_guard<std::mutex> lock(mu_);
    kill_ok_ = on;
}

void MapGateway::set_user_online(bool on) {
    std::lock_guard<std::mutex> lock(mu_);
    user_online_ = on;
}

void MapGateway::set_pmtiles_bulk(bool on) {
    std::lock_guard<std::mutex> lock(mu_);
    pmtiles_bulk_ = on;
}

void MapGateway::set_pack_host(const std::string& host) {
    std::lock_guard<std::mutex> lock(mu_);
    pack_host_ = host;
}

void MapGateway::reset_day_for_test(int64_t day) {
    std::lock_guard<std::mutex> lock(mu_);
    day_ = day;
    nominatim_today_ = pmtiles_today_ = pack_today_ = 0;
}

void MapGateway::roll_day() {
    const int64_t d = unix_day();
    if (d != day_) {
        day_ = d;
        nominatim_today_ = pmtiles_today_ = pack_today_ = 0;
    }
}

bool MapGateway::host_allowed(MapHostRole role, const std::string& host) const {
    if (host.empty()) return false;
    switch (role) {
    case MapHostRole::NominatimSearch:
        return host == "nominatim.openstreetmap.org";
    case MapHostRole::PmtilesRange:
        if (host == kPmtilesHost) return true;
        if (pmtiles_fallback_ && host == kPmtilesFallbackHost) return true;
        return false;
    case MapHostRole::PackFile:
        if (host == "tile.openstreetmap.org") return false;
        if (host == "build.protomaps.com") return false;
        if (host == "maps.protomaps.com") return false;
        if (pack_host_.empty()) return false;
        return host == pack_host_;
    }
    return false;
}

bool MapGateway::wait_backoff(MapHostRole role, std::string& reason) {
    int64_t until = 0;
    switch (role) {
    case MapHostRole::NominatimSearch: until = backoff_until_nom_; break;
    case MapHostRole::PmtilesRange: until = backoff_until_pmtiles_; break;
    case MapHostRole::PackFile: until = backoff_until_pack_; break;
    }
    const int64_t t = now_ms();
    if (until > t) {
        reason = "backoff; retry later";
        return false;
    }
    return true;
}

void MapGateway::set_counts_for_test(int nominatim, int pmtiles, int pack) {
    std::lock_guard<std::mutex> lock(mu_);
    nominatim_today_ = nominatim;
    pmtiles_today_ = pmtiles;
    pack_today_ = pack;
}

bool MapGateway::can_request(MapHostRole role, std::string& reason) {
    if (!kOnlineMapAccess || !kill_ok_) {
        reason = "online map access disabled";
        return false;
    }
    if (!user_online_) {
        reason = "online tiles off";
        return false;
    }
    if (role == MapHostRole::PmtilesRange && pmtiles_session_blocked_) {
        reason = "online tiles stopped this session (403/429)";
        return false;
    }
    switch (role) {
    case MapHostRole::NominatimSearch:
        if (nominatim_today_ >= kNominatimMaxPerDay) {
            reason = "nominatim daily cap";
            return false;
        }
        break;
    case MapHostRole::PmtilesRange:
        break;
    case MapHostRole::PackFile:
        if (pack_active_) {
            reason = "pack download already active";
            return false;
        }
        break;
    }
    return true;
}

void MapGateway::note_failure(MapHostRole role, int status, const std::string& retry_after) {
    int* fails = &fail_count_pmtiles_;
    int* backoff_ms = &backoff_ms_pmtiles_;
    int64_t* until = &backoff_until_pmtiles_;
    if (role == MapHostRole::NominatimSearch) {
        fails = &fail_count_nom_;
        backoff_ms = &backoff_ms_nom_;
        until = &backoff_until_nom_;
    } else if (role == MapHostRole::PackFile) {
        fails = &fail_count_pack_;
        backoff_ms = &backoff_ms_pack_;
        until = &backoff_until_pack_;
    }
    (*fails)++;
    if (*backoff_ms <= 0) *backoff_ms = kBackoffStartMs;
    else *backoff_ms = std::min(*backoff_ms * 2, kBackoffCapMs);
    int wait = *backoff_ms;
    if (!retry_after.empty()) {
        const int ra = std::atoi(retry_after.c_str());
        if (ra > 0) wait = std::max(wait, ra * 1000);
    }
    *until = now_ms() + wait;
    if (role == MapHostRole::PmtilesRange && (status == 403 || status == 429)) {
        pmtiles_session_blocked_ = true;
    }
    if (*fails >= kMaxFailuresBeforeStop) {
        *until = now_ms() + kBackoffCapMs;
    }
}

void MapGateway::note_success(MapHostRole role) {
    switch (role) {
    case MapHostRole::NominatimSearch:
        fail_count_nom_ = 0;
        backoff_ms_nom_ = 0;
        break;
    case MapHostRole::PmtilesRange:
        fail_count_pmtiles_ = 0;
        backoff_ms_pmtiles_ = 0;
        break;
    case MapHostRole::PackFile:
        fail_count_pack_ = 0;
        backoff_ms_pack_ = 0;
        break;
    }
}

MapHttpResponse MapGateway::do_curl(const MapHttpRequest& req) const {
    MapHttpResponse r;
    if (!have_cmd("curl")) {
        r.error = "curl not installed";
        return r;
    }
    // Write body to a temp file; headers to another.
    char body_tmpl[] = "/tmp/kvxmapXXXXXX";
    char hdr_tmpl[] = "/tmp/kvxmaphXXXXXX";
    const int bfd = ::mkstemp(body_tmpl);
    const int hfd = ::mkstemp(hdr_tmpl);
    if (bfd < 0 || hfd < 0) {
        if (bfd >= 0) {
            ::close(bfd);
            ::unlink(body_tmpl);
        }
        if (hfd >= 0) {
            ::close(hfd);
            ::unlink(hdr_tmpl);
        }
        r.error = "temp file failed";
        return r;
    }
    ::close(bfd);
    ::close(hfd);

    std::vector<std::string> args;
    args.push_back("curl");
    args.push_back("-sS");
    args.push_back("-L");
    args.push_back("--max-time");
    args.push_back(req.role == MapHostRole::PmtilesRange ? "120" : "60");
    const int64_t range_cap =
        (req.role == MapHostRole::PmtilesRange && pmtiles_bulk_) ? kPmtilesBulkMaxRangeBytes
                                                                : kPmtilesMaxRangeBytes;
    if (req.role == MapHostRole::PmtilesRange) {
        args.push_back("--max-filesize");
        args.push_back(std::to_string(range_cap));
        // Fresh TLS each fork is expensive; TCP_NODELAY helps a little on small ranges.
        args.push_back("--tcp-nodelay");
    }
    args.push_back("-A");
    args.push_back(kUserAgent);
    args.push_back("-D");
    args.push_back(hdr_tmpl);
    args.push_back("-o");
    args.push_back(body_tmpl);
    args.push_back("-w");
    args.push_back("%{http_code}");
    if (!req.if_none_match.empty()) {
        args.push_back("-H");
        args.push_back("If-None-Match: " + req.if_none_match);
    }
    if (!req.if_modified_since.empty()) {
        args.push_back("-H");
        args.push_back("If-Modified-Since: " + req.if_modified_since);
    }
    if (req.role == MapHostRole::PmtilesRange) {
        if (req.range_start < 0 || req.range_end < req.range_start) {
            r.error = "pmtiles range requires start and end";
            ::unlink(body_tmpl);
            ::unlink(hdr_tmpl);
            return r;
        }
        if (req.range_end - req.range_start + 1 > range_cap) {
            r.error = "pmtiles range too large";
            ::unlink(body_tmpl);
            ::unlink(hdr_tmpl);
            return r;
        }
    }
    if (req.range_start >= 0) {
        char range[64];
        if (req.range_end >= 0)
            std::snprintf(range, sizeof(range), "%lld-%lld", static_cast<long long>(req.range_start),
                          static_cast<long long>(req.range_end));
        else if (req.role == MapHostRole::PmtilesRange) {
            r.error = "pmtiles range requires end";
            ::unlink(body_tmpl);
            ::unlink(hdr_tmpl);
            return r;
        } else
            std::snprintf(range, sizeof(range), "%lld-", static_cast<long long>(req.range_start));
        args.push_back("-H");
        args.push_back(std::string("Range: bytes=") + range);
    }
    args.push_back(req.url);

    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);

    int pipefd[2];
    if (::pipe(pipefd) != 0) {
        r.error = "pipe failed";
        ::unlink(body_tmpl);
        ::unlink(hdr_tmpl);
        return r;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (curl_abort_) {
            ::close(pipefd[0]);
            ::close(pipefd[1]);
            ::unlink(body_tmpl);
            ::unlink(hdr_tmpl);
            r.error = "cancelled";
            return r;
        }
    }
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        r.error = "fork failed";
        ::unlink(body_tmpl);
        ::unlink(hdr_tmpl);
        return r;
    }
    if (pid == 0) {
        ::close(pipefd[0]);
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::close(pipefd[1]);
        ::execvp("curl", argv.data());
        _exit(127);
    }
    bool killed = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        curl_pids_.push_back(pid);
        killed = curl_abort_;
    }
    if (killed) ::kill(pid, SIGKILL);
    ::close(pipefd[1]);
    std::string code_s;
    char buf[64];
    while (true) {
        const ssize_t n = ::read(pipefd[0], buf, sizeof(buf));
        if (n <= 0) break;
        code_s.append(buf, static_cast<size_t>(n));
    }
    ::close(pipefd[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (auto it = curl_pids_.begin(); it != curl_pids_.end(); ++it) {
            if (*it == pid) {
                curl_pids_.erase(it);
                break;
            }
        }
    }
    r.status = std::atoi(code_s.c_str());
    {
        std::ifstream in(body_tmpl, std::ios::binary);
        r.body.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    {
        std::ifstream in(hdr_tmpl);
        std::string line;
        while (std::getline(in, line)) {
            if (line.size() > 1 && line.back() == '\r') line.pop_back();
            const auto colon = line.find(':');
            if (colon == std::string::npos) continue;
            std::string k = line.substr(0, colon);
            std::string v = line.substr(colon + 1);
            while (!v.empty() && v[0] == ' ') v.erase(v.begin());
            for (char& c : k)
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (k == "etag") r.etag = v;
            else if (k == "last-modified") r.last_modified = v;
            else if (k == "retry-after") r.retry_after = v;
        }
    }
    ::unlink(body_tmpl);
    ::unlink(hdr_tmpl);
    if (!WIFEXITED(status) || WEXITSTATUS(status) == 127) {
        r.error = "curl failed";
        if (r.status == 0) r.status = -1;
    }
    return r;
}

MapHttpResponse MapGateway::request(const MapHttpRequest& req) {
    MapHttpResponse r;
    std::unique_lock<std::mutex> lock(mu_);
    roll_day();
    std::string reason;
    if (!can_request(req.role, reason)) {
        r.error = reason;
        return r;
    }
    if (!host_allowed(req.role, req.host)) {
        r.error = "host not allow-listed for role";
        return r;
    }
    if (req.role == MapHostRole::PmtilesRange) {
        if (req.range_start < 0 || req.range_end < req.range_start) {
            r.error = "pmtiles range requires start and end";
            return r;
        }
        const int64_t range_cap = pmtiles_bulk_ ? kPmtilesBulkMaxRangeBytes : kPmtilesMaxRangeBytes;
        if (req.range_end - req.range_start + 1 > range_cap) {
            r.error = "pmtiles range too large";
            return r;
        }
    }
    if (!wait_backoff(req.role, reason)) {
        r.error = reason;
        return r;
    }
    // Rate limits. Nominatim stays a hard fail (1/s search). Pmtiles waits
    // unless bulk extract is active (each call already pays a curl+TLS cost).
    if (req.role == MapHostRole::NominatimSearch) {
        const int64_t t = now_ms();
        if (t - last_nominatim_ms_ < 1000 / kNominatimMaxPerSecond) {
            r.error = "nominatim rate limit";
            return r;
        }
    } else if (req.role == MapHostRole::PmtilesRange) {
        const int per_sec = pmtiles_bulk_ ? kPmtilesBulkMaxPerSecond : kPmtilesMaxPerSecond;
        for (;;) {
            if (pmtiles_inflight_ >= kPmtilesMaxConnections) {
                // Pan peeks fail fast; region extract waits for a free slot.
                if (!pmtiles_bulk_) {
                    r.error = "pmtiles concurrency";
                    return r;
                }
                lock.unlock();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                lock.lock();
                std::string again;
                if (!can_request(req.role, again) || !wait_backoff(req.role, again)) {
                    r.error = again;
                    return r;
                }
                continue;
            }
            if (per_sec > 0) {
                const int64_t wait_ms = last_pmtiles_ms_ + std::max<int64_t>(1, 1000 / per_sec) - now_ms();
                if (wait_ms > 0) {
                    lock.unlock();
                    std::this_thread::sleep_for(std::chrono::milliseconds(wait_ms));
                    lock.lock();
                    std::string again;
                    if (!can_request(req.role, again) || !wait_backoff(req.role, again)) {
                        r.error = again;
                        return r;
                    }
                    continue;
                }
            }
            break;
        }
        pmtiles_inflight_++;
    } else if (req.role == MapHostRole::PackFile) {
        if (now_ms() - last_pack_ms_ < kPackMinDelayMs) {
            r.error = "pack rate limit";
            return r;
        }
        pack_active_ = true;
        pack_inflight_++;
    }

    auto transport = transport_;
    lock.unlock();
    r = transport(req);
    lock.lock();

    if (req.role == MapHostRole::PmtilesRange) pmtiles_inflight_ = std::max(0, pmtiles_inflight_ - 1);
    if (req.role == MapHostRole::PackFile) {
        pack_inflight_ = std::max(0, pack_inflight_ - 1);
        pack_active_ = false;
        last_pack_ms_ = now_ms();
    }
    if (req.role == MapHostRole::NominatimSearch) last_nominatim_ms_ = now_ms();
    if (req.role == MapHostRole::PmtilesRange) last_pmtiles_ms_ = now_ms();

    {
        const int64_t body_cap = pmtiles_bulk_ ? kPmtilesBulkMaxRangeBytes : kPmtilesMaxRangeBytes;
        if (req.role == MapHostRole::PmtilesRange && static_cast<int64_t>(r.body.size()) > body_cap) {
            r.body.clear();
            r.error = "pmtiles response over cap";
            note_failure(req.role, r.status, r.retry_after);
            return r;
        }
    }

    const bool hard = (r.status == 429 || r.status == 503 || r.status == 509 || r.status < 0 ||
                       (r.status == 0 && !r.error.empty()));
    if (hard || r.status == 403) {
        note_failure(req.role, r.status, r.retry_after);
        if (r.error.empty()) r.error = "http " + std::to_string(r.status);
        return r;
    }
    if (r.status >= 200 && r.status < 400) {
        note_success(req.role);
        if (req.role == MapHostRole::NominatimSearch) nominatim_today_++;
        else if (req.role == MapHostRole::PmtilesRange) pmtiles_today_++;
        else pack_today_++;
    }
    return r;
}

MapHttpResponse MapGateway::nominatim_search(const std::string& query) {
    MapHttpRequest req;
    req.role = MapHostRole::NominatimSearch;
    req.host = "nominatim.openstreetmap.org";
    req.url = "https://nominatim.openstreetmap.org/search?format=json&limit=5&q=" + url_encode(query);
    return request(req);
}

void MapGateway::abort_curl() {
    std::vector<pid_t> pids;
    {
        std::lock_guard<std::mutex> lock(mu_);
        curl_abort_ = true;
        pids = curl_pids_;
    }
    for (const pid_t pid : pids) {
        if (pid > 0) ::kill(pid, SIGKILL);
    }
}

void MapGateway::clear_curl_abort() {
    std::lock_guard<std::mutex> lock(mu_);
    curl_abort_ = false;
}

MapHttpResponse MapGateway::fetch_pmtiles_range(int64_t start, int64_t end_inclusive) {
    MapHttpRequest req;
    req.role = MapHostRole::PmtilesRange;
    req.host = kPmtilesHost;
    req.url = kPmtilesUrl;
    req.range_start = start;
    req.range_end = end_inclusive;
    return request(req);
}

bool MapGateway::download_pack(const std::string& url, const std::string& dest_path,
                               int64_t expected_bytes, std::string& error,
                               const std::function<void(int64_t, int64_t)>& progress) {
    // Parse host from URL.
    std::string host;
    if (url.rfind("https://", 0) == 0) {
        const auto rest = url.substr(8);
        const auto slash = rest.find('/');
        host = slash == std::string::npos ? rest : rest.substr(0, slash);
    } else if (url.rfind("http://", 0) == 0) {
        error = "https required";
        return false;
    } else {
        error = "bad url";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (pack_host_.empty()) pack_host_ = host;
    }
    const fs::path dest(dest_path);
    std::error_code ec;
    fs::create_directories(dest.parent_path(), ec);
    const int64_t free = free_bytes(dest.parent_path().string());
    if (expected_bytes > 0 && free < expected_bytes + kFreeSpaceMarginBytes) {
        error = "not enough free space";
        return false;
    }

    const std::string part = dest_path + ".part";
    int64_t have = 0;
    if (fs::exists(part, ec)) have = static_cast<int64_t>(fs::file_size(part, ec));

    while (expected_bytes <= 0 || have < expected_bytes) {
        MapHttpRequest req;
        req.role = MapHostRole::PackFile;
        req.host = host;
        req.url = url;
        req.range_start = have;
        auto resp = request(req);
        if (resp.status != 200 && resp.status != 206) {
            error = resp.error.empty() ? ("http " + std::to_string(resp.status)) : resp.error;
            return false;
        }
        if (resp.body.empty()) break;
        std::ofstream out(part, std::ios::binary | std::ios::app);
        if (!out) {
            error = "cannot write part file";
            return false;
        }
        out.write(resp.body.data(), static_cast<std::streamsize>(resp.body.size()));
        have += static_cast<int64_t>(resp.body.size());
        if (progress) progress(have, expected_bytes);
        if (expected_bytes <= 0 && resp.status == 200) break; // whole file in one go
        if (static_cast<int64_t>(resp.body.size()) < 1024) break;
    }
    fs::rename(part, dest_path, ec);
    if (ec) {
        error = "rename failed";
        return false;
    }
    return true;
}

} // namespace platform

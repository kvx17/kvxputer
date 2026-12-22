#include "radio_browser.h"

#define JSMN_STATIC
#include "../tools/third_party/jsmn/jsmn.h"
#include "../tools/json_scan.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <random>
#include <sstream>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace platform {
namespace {

constexpr const char* kUserAgent = "WorldRadio/1.0";
constexpr size_t kBodyCap = 512 * 1024;
constexpr int kMaxTokens = 65536;

std::string& cached_base() {
    static std::string base;
    return base;
}

bool have_cmd(const char* name) {
    const std::string cmd = std::string("command -v ") + name + " >/dev/null 2>&1";
    return std::system(cmd.c_str()) == 0;
}

std::string url_encode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

// Run curl with an argv vector. Captures stdout. No shell interpolation.
bool curl_get(const std::string& url, std::string& body, std::string& error, int timeout_sec = 20) {
    body.clear();
    if (!have_cmd("curl")) {
        error = "curl not installed";
        return false;
    }
    int pipefd[2];
    if (::pipe(pipefd) != 0) {
        error = "pipe failed";
        return false;
    }
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        error = "fork failed";
        return false;
    }
    if (pid == 0) {
        ::close(pipefd[0]);
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::close(pipefd[1]);
        ::dup2(STDOUT_FILENO, STDERR_FILENO);
        const char* argv[] = {"curl",
                              "-fsSL",
                              "--max-time",
                              "20",
                              "-A",
                              kUserAgent,
                              "--compressed",
                              url.c_str(),
                              nullptr};
        (void)timeout_sec;
        ::execvp("curl", const_cast<char* const*>(argv));
        _exit(127);
    }
    ::close(pipefd[1]);
    char buf[4096];
    while (true) {
        const ssize_t n = ::read(pipefd[0], buf, sizeof(buf));
        if (n <= 0) break;
        if (body.size() + static_cast<size_t>(n) > kBodyCap) {
            body.append(buf, static_cast<size_t>(kBodyCap - body.size()));
            break;
        }
        body.append(buf, static_cast<size_t>(n));
    }
    ::close(pipefd[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        if (body.empty()) {
            error = "curl failed";
        } else {
            // Keep a short error snippet from stderr-merged stdout.
            error = body.substr(0, 120);
            body.clear();
        }
        return false;
    }
    return true;
}

std::string tok_prim(const char* js, const jsmntok_t* t, int i) {
    if (i < 0) return {};
    if (t[i].type == JSMN_STRING) return tools::json::tok_str(js, t, i);
    if (t[i].type == JSMN_PRIMITIVE) {
        return std::string(js + t[i].start, static_cast<size_t>(t[i].end - t[i].start));
    }
    return {};
}

RadioStation parse_station_obj(const char* js, const jsmntok_t* t, int obj_i) {
    RadioStation s;
    auto get = [&](const char* key) {
        return tools::json::obj_get(js, t, obj_i, key);
    };
    s.uuid = tools::json::tok_str(js, t, get("stationuuid"));
    s.name = tools::json::tok_str(js, t, get("name"));
    s.url_resolved = tools::json::tok_str(js, t, get("url_resolved"));
    if (s.url_resolved.empty()) s.url_resolved = tools::json::tok_str(js, t, get("url"));
    s.country = tools::json::tok_str(js, t, get("country"));
    s.countrycode = tools::json::tok_str(js, t, get("countrycode"));
    s.codec = tools::json::tok_str(js, t, get("codec"));
    s.tags = tools::json::tok_str(js, t, get("tags"));
    s.favicon = tools::json::tok_str(js, t, get("favicon"));
    s.bitrate = static_cast<int>(tools::json::tok_num(js, t, get("bitrate")));
    s.lastcheckok = static_cast<int>(tools::json::tok_num(js, t, get("lastcheckok")));
    s.votes = static_cast<int>(tools::json::tok_num(js, t, get("votes")));
    s.clickcount = static_cast<int>(tools::json::tok_num(js, t, get("clickcount")));
    const int lat_i = get("geo_lat");
    const int lon_i = get("geo_long");
    if (lat_i >= 0 && lon_i >= 0 && t[lat_i].type == JSMN_PRIMITIVE && js[t[lat_i].start] != 'n') {
        s.geo_lat = tools::json::tok_num(js, t, lat_i);
        s.geo_long = tools::json::tok_num(js, t, lon_i);
        s.has_geo = true;
    }
    return s;
}

std::vector<RadioStation> parse_station_array(const std::string& body, std::string& error) {
    std::vector<RadioStation> out;
    if (body.empty()) {
        error = "empty response";
        return out;
    }
    std::vector<jsmntok_t> tokens(kMaxTokens);
    jsmn_parser parser;
    jsmn_init(&parser);
    const int n = jsmn_parse(&parser, body.c_str(), body.size(), tokens.data(),
                             static_cast<unsigned>(tokens.size()));
    if (n < 0) {
        error = "JSON parse failed";
        return out;
    }
    if (n < 1 || tokens[0].type != JSMN_ARRAY) {
        error = "expected station array";
        return out;
    }
    int i = 1;
    for (int m = 0; m < tokens[0].size && i < n; ++m) {
        if (tokens[i].type == JSMN_OBJECT) {
            out.push_back(parse_station_obj(body.c_str(), tokens.data(), i));
        }
        i = tools::json::tok_end(tokens.data(), i);
    }
    return out;
}

RadioStation parse_one_station(const std::string& body, std::string& error) {
    auto list = parse_station_array(body, error);
    if (!list.empty()) return list.front();
    // Some endpoints return a bare object.
    std::vector<jsmntok_t> tokens(4096);
    jsmn_parser parser;
    jsmn_init(&parser);
    const int n = jsmn_parse(&parser, body.c_str(), body.size(), tokens.data(),
                             static_cast<unsigned>(tokens.size()));
    if (n > 0 && tokens[0].type == JSMN_OBJECT) {
        error.clear();
        return parse_station_obj(body.c_str(), tokens.data(), 0);
    }
    if (error.empty()) error = "station not found";
    return {};
}

std::string opts_query(const RadioSearchOpts& opts) {
    std::ostringstream q;
    q << "limit=" << opts.limit << "&offset=" << opts.offset;
    q << "&hidebroken=" << (opts.hidebroken ? "true" : "false");
    q << "&order=" << url_encode(opts.order);
    q << "&reverse=" << (opts.reverse ? "true" : "false");
    return q.str();
}

std::vector<std::string> discover_mirrors() {
    std::vector<std::string> hosts;
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (getaddrinfo("all.api.radio-browser.info", nullptr, &hints, &res) != 0 || !res) {
        return hosts;
    }
    for (addrinfo* p = res; p; p = p->ai_next) {
        char host[NI_MAXHOST]{};
        if (getnameinfo(p->ai_addr, p->ai_addrlen, host, sizeof(host), nullptr, 0,
                        NI_NAMEREQD) == 0) {
            const std::string h(host);
            if (std::find(hosts.begin(), hosts.end(), h) == hosts.end()) hosts.push_back(h);
        }
    }
    freeaddrinfo(res);
    if (hosts.size() > 1) {
        std::random_device rd;
        std::mt19937 gen(rd());
        std::shuffle(hosts.begin(), hosts.end(), gen);
    }
    return hosts;
}

bool probe_base(const std::string& base, std::string& error) {
    std::string body;
    return curl_get(base + "/json/stats", body, error, 10) && body.find("status") != std::string::npos;
}

std::string ensure_base(std::string& error) {
    if (!cached_base().empty()) return cached_base();
    const auto hosts = discover_mirrors();
    int tried = 0;
    for (const auto& h : hosts) {
        if (tried >= 3) break;
        ++tried;
        const std::string base = "https://" + h;
        std::string err;
        if (probe_base(base, err)) {
            cached_base() = base;
            return cached_base();
        }
    }
    const std::string fallback = "https://de1.api.radio-browser.info";
    std::string err;
    if (probe_base(fallback, err)) {
        cached_base() = fallback;
        // Optional: refresh mirror list from /json/servers for next session use.
        std::string body;
        if (curl_get(fallback + "/json/servers", body, err)) {
            // Prefer first named host if present.
            std::vector<jsmntok_t> tokens(2048);
            jsmn_parser parser;
            jsmn_init(&parser);
            const int n = jsmn_parse(&parser, body.c_str(), body.size(), tokens.data(),
                                     static_cast<unsigned>(tokens.size()));
            if (n > 0 && tokens[0].type == JSMN_ARRAY) {
                int i = 1;
                for (int m = 0; m < tokens[0].size && i < n; ++m) {
                    if (tokens[i].type == JSMN_OBJECT) {
                        const int name_i =
                            tools::json::obj_get(body.c_str(), tokens.data(), i, "name");
                        const std::string name = tools::json::tok_str(body.c_str(), tokens.data(), name_i);
                        if (!name.empty()) {
                            const std::string alt = "https://" + name;
                            std::string pe;
                            if (probe_base(alt, pe)) {
                                cached_base() = alt;
                                break;
                            }
                        }
                    }
                    i = tools::json::tok_end(tokens.data(), i);
                }
            }
        }
        return cached_base();
    }
    error = err.empty() ? "no Radio Browser mirror" : err;
    return {};
}

std::vector<RadioStation> get_search(const std::string& path_and_query, std::string& error) {
    const std::string base = ensure_base(error);
    if (base.empty()) return {};
    std::string body;
    if (!curl_get(base + path_and_query, body, error)) {
        // One failover: clear cache and retry once.
        cached_base().clear();
        const std::string base2 = ensure_base(error);
        if (base2.empty() || !curl_get(base2 + path_and_query, body, error)) return {};
    }
    return parse_station_array(body, error);
}

std::string lower_ext(const std::string& url) {
    auto q = url.find('?');
    auto path = q == std::string::npos ? url : url.substr(0, q);
    auto slash = path.find_last_of('/');
    auto name = slash == std::string::npos ? path : path.substr(slash + 1);
    for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return name;
}

std::string first_http_line(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // PLS
        auto eq = line.find('=');
        if (eq != std::string::npos) {
            auto key = line.substr(0, eq);
            for (auto& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (key.find("file") == 0) {
                auto val = line.substr(eq + 1);
                if (val.rfind("http://", 0) == 0 || val.rfind("https://", 0) == 0) return val;
            }
        }
        // M3U
        if (line.rfind("http://", 0) == 0 || line.rfind("https://", 0) == 0) return line;
    }
    return {};
}

} // namespace

bool radio_browser_available() { return have_cmd("curl"); }

std::string radio_browser_base(std::string& error) { return ensure_base(error); }

std::vector<RadioStation> radio_search_name(const std::string& query, const RadioSearchOpts& opts,
                                            std::string& error) {
    std::ostringstream path;
    path << "/json/stations/search?name=" << url_encode(query) << "&" << opts_query(opts);
    return get_search(path.str(), error);
}

std::vector<RadioStation> radio_search_place(const std::string& query, const RadioSearchOpts& opts,
                                             std::string& error) {
    std::string q = query;
    while (!q.empty() && q.front() == ' ') q.erase(q.begin());
    while (!q.empty() && q.back() == ' ') q.pop_back();
    std::ostringstream path;
    if (q.size() == 2) {
        std::string cc = q;
        cc[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(cc[0])));
        cc[1] = static_cast<char>(std::toupper(static_cast<unsigned char>(cc[1])));
        path << "/json/stations/search?countrycode=" << url_encode(cc) << "&" << opts_query(opts);
        auto list = get_search(path.str(), error);
        if (!list.empty() || !error.empty()) return list;
    }
    path.str("");
    path.clear();
    path << "/json/stations/search?country=" << url_encode(q) << "&" << opts_query(opts);
    auto list = get_search(path.str(), error);
    if (!list.empty()) return list;
    path.str("");
    path.clear();
    error.clear();
    path << "/json/stations/search?state=" << url_encode(q) << "&" << opts_query(opts);
    return get_search(path.str(), error);
}

std::vector<RadioStation> radio_search_tag(const std::string& query, const RadioSearchOpts& opts,
                                           std::string& error) {
    std::ostringstream path;
    path << "/json/stations/search?tag=" << url_encode(query) << "&" << opts_query(opts);
    return get_search(path.str(), error);
}

std::vector<RadioStation> radio_search_geo(double lat, double lon, int radius_km,
                                           const RadioSearchOpts& opts, std::string& error) {
    // API documents geo_distance in meters.
    const int meters = std::max(1, radius_km) * 1000;
    auto opts_geo = opts;
    // Distance search ranks better by votes than global clickcount.
    if (opts_geo.order == "clickcount") opts_geo.order = "votes";
    std::ostringstream path;
    path.setf(std::ios::fixed);
    path.precision(5);
    path << "/json/stations/search?geo_lat=" << lat << "&geo_long=" << lon
         << "&geo_distance=" << meters << "&" << opts_query(opts_geo);
    auto list = get_search(path.str(), error);
    if (!list.empty()) return list;
    // Some mirrors ignore geo filters with reverse=true; retry ascending.
    if (opts_geo.reverse) {
        error.clear();
        opts_geo.reverse = false;
        path.str("");
        path.clear();
        path.setf(std::ios::fixed);
        path.precision(5);
        path << "/json/stations/search?geo_lat=" << lat << "&geo_long=" << lon
             << "&geo_distance=" << meters << "&" << opts_query(opts_geo);
        list = get_search(path.str(), error);
    }
    return list;
}

std::vector<RadioStation> radio_search_countrycode(const std::string& iso2, const RadioSearchOpts& opts,
                                                   std::string& error) {
    std::string cc = iso2;
    while (!cc.empty() && cc.front() == ' ') cc.erase(cc.begin());
    while (!cc.empty() && cc.back() == ' ') cc.pop_back();
    if (cc.size() != 2) {
        error = "bad country code";
        return {};
    }
    cc[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(cc[0])));
    cc[1] = static_cast<char>(std::toupper(static_cast<unsigned char>(cc[1])));
    std::ostringstream path;
    path << "/json/stations/search?countrycode=" << url_encode(cc) << "&" << opts_query(opts);
    return get_search(path.str(), error);
}

std::vector<RadioCountry> radio_countries(std::string& error) {
    std::vector<RadioCountry> out;
    const std::string base = ensure_base(error);
    if (base.empty()) return out;
    std::string body;
    // Order by name ascending; hidebroken so counts match playable stations.
    if (!curl_get(base + "/json/countries?order=name&hidebroken=true", body, error)) {
        cached_base().clear();
        const std::string base2 = ensure_base(error);
        if (base2.empty() ||
            !curl_get(base2 + "/json/countries?order=name&hidebroken=true", body, error)) {
            return out;
        }
    }
    std::vector<jsmntok_t> tokens(kMaxTokens);
    jsmn_parser parser;
    jsmn_init(&parser);
    const int n = jsmn_parse(&parser, body.c_str(), body.size(), tokens.data(),
                             static_cast<unsigned>(tokens.size()));
    if (n < 1 || tokens[0].type != JSMN_ARRAY) {
        error = "countries parse failed";
        return out;
    }
    int i = 1;
    for (int m = 0; m < tokens[0].size && i < n; ++m) {
        if (tokens[i].type == JSMN_OBJECT) {
            RadioCountry c;
            c.name = tools::json::tok_str(body.c_str(), tokens.data(),
                                          tools::json::obj_get(body.c_str(), tokens.data(), i, "name"));
            c.iso2 = tools::json::tok_str(
                body.c_str(), tokens.data(),
                tools::json::obj_get(body.c_str(), tokens.data(), i, "iso_3166_1"));
            c.stationcount = static_cast<int>(tools::json::tok_num(
                body.c_str(), tokens.data(),
                tools::json::obj_get(body.c_str(), tokens.data(), i, "stationcount")));
            if (!c.name.empty() && !c.iso2.empty() && c.stationcount > 0) out.push_back(std::move(c));
        }
        i = tools::json::tok_end(tokens.data(), i);
    }
    if (out.empty() && error.empty()) error = "no countries";
    return out;
}

RadioStation radio_by_uuid(const std::string& uuid, std::string& error) {
    if (uuid.empty()) {
        error = "empty uuid";
        return {};
    }
    const std::string base = ensure_base(error);
    if (base.empty()) return {};
    std::string body;
    if (!curl_get(base + "/json/stations/byuuid/" + url_encode(uuid), body, error)) return {};
    return parse_one_station(body, error);
}

std::string radio_click_url(const std::string& uuid, const std::string& fallback_url,
                            std::string& error) {
    if (uuid.empty()) {
        error = "empty uuid";
        return fallback_url;
    }
    const std::string base = ensure_base(error);
    if (base.empty()) return fallback_url;
    std::string body;
    if (!curl_get(base + "/json/url/" + url_encode(uuid), body, error)) {
        error.clear();
        return fallback_url;
    }
    std::vector<jsmntok_t> tokens(512);
    jsmn_parser parser;
    jsmn_init(&parser);
    const int n = jsmn_parse(&parser, body.c_str(), body.size(), tokens.data(),
                             static_cast<unsigned>(tokens.size()));
    if (n < 1 || tokens[0].type != JSMN_OBJECT) return fallback_url;
    const int url_i = tools::json::obj_get(body.c_str(), tokens.data(), 0, "url");
    const std::string url = tools::json::tok_str(body.c_str(), tokens.data(), url_i);
    return url.empty() ? fallback_url : url;
}

bool radio_vote(const std::string& uuid, std::string& error) {
    if (uuid.empty()) {
        error = "empty uuid";
        return false;
    }
    const std::string base = ensure_base(error);
    if (base.empty()) return false;
    std::string body;
    if (!curl_get(base + "/json/vote/" + url_encode(uuid), body, error)) return false;
    return body.find("\"ok\"") != std::string::npos || body.find("true") != std::string::npos;
}

std::string radio_resolve_stream(const std::string& url, std::string& error) {
    if (url.empty()) {
        error = "empty url";
        return {};
    }
    const std::string name = lower_ext(url);
    if (name.size() >= 5 && name.compare(name.size() - 5, 5, ".m3u8") == 0) return url;
    const bool is_m3u = name.size() >= 4 && name.compare(name.size() - 4, 4, ".m3u") == 0;
    const bool is_pls = name.size() >= 4 && name.compare(name.size() - 4, 4, ".pls") == 0;
    if (!is_m3u && !is_pls) return url;
    std::string body;
    if (!curl_get(url, body, error)) {
        error.clear();
        return url;
    }
    const std::string first = first_http_line(body);
    return first.empty() ? url : first;
}

} // namespace platform

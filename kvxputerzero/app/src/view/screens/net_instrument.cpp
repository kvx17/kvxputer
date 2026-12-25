#include "net_instrument.h"

#include "asset_manager.h"
#include "dns_query.h"
#include "elevate.h"
#include "http_get.h"
#include "i18n.h"
#include "instrument.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "menu_icons.h"
#include "net_ping.h"
#include "netdiag.h"
#include "cvelib.h"
#include "oui_lib.h"
#include "tcp_probe.h"
#include "tool_registry.h"
#include "theme.h"
#include "traceroute.h"
#include "ui_const.h"
#include "user_paths.h"
#include "wifi_scan.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>

namespace screen {

const char* const NetInstrument::kTabNames[NetInstrument::kTabCount] = {
    "STAT", "DHCP", "VLAN", "PING", "NET", "ARP", "PORT", "LOG"}; // i18n-ignore: name

namespace {

uint16_t pack565(lv_color_t c) {
    return static_cast<uint16_t>(((c.red & 0xF8) << 8) | ((c.green & 0xFC) << 3) | (c.blue >> 3));
}
void put_px(uint8_t* d, int st, int w, int h, int x, int y, uint16_t c) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    reinterpret_cast<uint16_t*>(d + y * st)[x] = c;
}

constexpr int kHeadW = ui::px(248);  // the first line of a tab ends before the status chip

// A result as shown. The stored one stays English: it goes into netscans.txt.
std::string shown_result(const std::string& text) {
    for (const char* word : {N_("online"), N_("blocked"), N_("captive"), N_("captive portal"), N_("timeout"),
                             N_("(private)"), N_("! ROGUE: multiple DHCP servers")}) { // i18n-ignore: stored value
        if (text == word) return tr(word);
    }
    int hop = 0;
    if (std::sscanf(text.c_str(), "hop %d", &hop) == 1) return sfmt(tr("hop %d"), hop); // i18n-ignore: stored value
    return text;
}

}  // namespace

NetInstrument::NetInstrument(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, Config cfg,
                             std::function<void(int delta)> move_strip,
                             std::function<void(Tab)> select_tab,
                             std::function<void(bool busy)> on_scan_busy,
                             std::function<void()> on_network_actions)
    : view_model_(view_model), assets_(assets), cfg_(std::move(cfg)), move_strip_(std::move(move_strip)),
      select_tab_(std::move(select_tab)), on_scan_busy_(std::move(on_scan_busy)),
      on_network_actions_(std::move(on_network_actions)) {
    view_idx_.fill(-1);
    load_ports();
    resolve_iface();
    if (!iface_.empty()) {
        platform::EthStat s = platform::read_eth_stat(iface_, 0);
        flap_base_ = s.carrier_changes;
        flap_set_ = true;
        last_resolved_iface_ = iface_;
        stat_ = platform::read_eth_stat(iface_, flap_base_);
    }
}

NetInstrument::~NetInstrument() {
    stop_probe();
    stop_vlan_watch();
    // Safety: never leave a joined VLAN sub-interface behind.
    if (joined_vlan_ >= 0) {
        bool cancel = false;
        platform::run_netdiag({"vlan-leave", base_iface_, std::to_string(joined_vlan_)},
                              [](const std::string&) {}, &cancel);
    }
    platform::set_text_entry(false);
    if (timer_) lv_timer_delete(timer_);
    if (ping_draw_) lv_draw_buf_destroy(ping_draw_);
}

view::KvxTokens NetInstrument::tokens() const {
    return view::make_tokens(view_model_.pri_color(), view_model_.sec_color(), view_model_.bg_color());
}

void NetInstrument::resolve_iface() {
    if (joined_vlan_ >= 0 && !joined_sub_.empty()) {
        iface_ = joined_sub_;
        return;
    }
    if (cfg_.link == Link::Wired) {
        if (base_iface_.empty()) base_iface_ = platform::pick_eth_iface();
        iface_ = base_iface_;
        return;
    }
    // WifiSta: associated device only. VLAN join still pins joined_sub_ above.
    const platform::WifiLinkInfo link = platform::wifi_active_link();
    if (link.associated && !link.device.empty()) {
        base_iface_ = link.device;
        iface_ = link.device;
    } else {
        base_iface_.clear();
        iface_.clear();
    }
}

bool NetInstrument::iface_ready() const {
    return !iface_.empty() && stat_.present;
}

void NetInstrument::ask_caps() {
    view_model_.open_tool(cfg_.caps_tool, "ask_caps");
}

void NetInstrument::attach(lv_obj_t* body, lv_obj_t* chip, const lv_font_t* font, const lv_font_t* small_font,
                           const lv_font_t* icon_font) {
    body_ = body;
    chip_ = chip;
    font_ = font;
    small_font_ = small_font;
    icon_font_ = icon_font;
}

void NetInstrument::start() {
    // Idempotent: WiFi host calls start() on every probe-tab visit; do not restart
    // the neighbor listener (that would wipe the live switch card).
    if (timer_) return;
    rebuild_body();
    if (tab_ == Stat && platform::net_helpers_ready() && iface_ready() && !neighbor_.running()) {
        std::string e;
        neighbor_.start(iface_, e);
    }
    timer_ = lv_timer_create(timer_cb, 150, this);
}

void NetInstrument::stop_active() {
    stop_probe();
    if (editing_) cancel_edit();
    port_edit_ = false;
}

void NetInstrument::timer_cb(lv_timer_t* t) {
    auto* self = static_cast<NetInstrument*>(lv_timer_get_user_data(t));
    if (self) self->on_timer();
}

void NetInstrument::on_timer() {
    if (++tick_ % 14 == 0) refresh_stat();  // ~2s STAT refresh
    // Auto-log each newly seen (switch, port). Keep last good switch card in memory.
    const platform::NeighborInfo nb = neighbor_.snapshot();
    if (nb.valid) {
        cached_neighbor_ = nb;
        if (!nb.sw.empty()) {
            const std::string key = nb.sw + "|" + nb.port;
            if (key != last_logged_key_) {
                last_logged_key_ = key;
                append_log_row("");
            }
        }
    }
    flush_probe();
    update_chip();
}

void NetInstrument::refresh_stat() {
    resolve_iface();
    if (iface_.empty()) {
        stat_ = {};
        flap_set_ = false;
        last_resolved_iface_.clear();
    } else {
        if (!flap_set_ || iface_ != last_resolved_iface_) {
            platform::EthStat s = platform::read_eth_stat(iface_, 0);
            flap_base_ = s.carrier_changes;
            flap_set_ = true;
            last_resolved_iface_ = iface_;
        }
        stat_ = platform::read_eth_stat(iface_, flap_base_);
    }
    update_chip();
    if (tab_ == Stat && !editing_) build_stat();
}

void NetInstrument::update_chip() {
    if (!chip_) return;
    const auto tok = tokens();
    if (joined_vlan_ >= 0) {
        view::set_status_pill(chip_, ("V" + std::to_string(joined_vlan_)).c_str(), // i18n-ignore: name
                              view::StatusPillKind::Ok, tok);
    } else if (running_)
        view::set_status_pill(chip_, trc("state", "scan"), view::StatusPillKind::Busy, tok);
    else if (!iface_ready())
        view::set_status_pill(chip_, cfg_.link == Link::WifiSta ? tr("no assoc") : tr("no link"),
                              view::StatusPillKind::Error, tok);
    else if (stat_.carrier)
        view::set_status_pill(chip_, tr("up"), view::StatusPillKind::Ok, tok);
    else
        view::set_status_pill(chip_, tr("down"), view::StatusPillKind::Missing, tok);
}

void NetInstrument::set_tab(Tab tab) {
    stop_probe();
    if (editing_) cancel_edit();
    detail_mode_ = false;
    detail_row_ = {};
    detail_list_ = nullptr;
    tab_ = tab;
    if ((tab_ == Ping || tab_ == Port || tab_ == Net) && host_.empty())
        host_ = stat_.gateway.empty() ? "" : stat_.gateway;
    // The passive listeners keep running once started, so their captured data
    // stays live when the user leaves and returns to the tab (they are only
    // stopped in the destructor).
    if (tab_ == Stat && platform::net_helpers_ready() && iface_ready() && !neighbor_.running()) {
        std::string e;
        neighbor_.start(iface_, e);
    }
    if (tab_ == Vlan) start_vlan_watch();
    if (tab_ != Port) port_edit_ = false;
    rebuild_body();
}

void NetInstrument::rebuild_body() {
    ping_canvas_ = nullptr;
    ping_stats_ = nullptr;
    res_list_ = nullptr;
    res_header_ = nullptr;
    res_title_ = nullptr;
    detail_list_ = nullptr;
    detail_actions_ = nullptr;
    res_rows_.clear();
    res_h_inners_.clear();
    res_last_.clear();
    h_scroll_ = 0;
    h_scroll_max_ = 0;
    port_cells_.clear();
    switch (tab_) {
    case Stat: build_stat(); break;
    case Ping: build_ping(); break;
    case Port: build_port(); break;
    case Net: build_net(); break;
    case Dhcp: build_dhcp(); break;
    case Arp: build_arp(); break;
    case Vlan: build_vlan(); break;
    case Log: build_log(); break;
    default: {
        build_placeholder(sfmt(tr("%s\n\nComing in a later phase."), kTabNames[tab_]).c_str());
        break;
    }
    }
}

void NetInstrument::build_placeholder(const char* text) {
    lv_obj_clean(body_);
    const auto tok = tokens();
    auto* l = lv_label_create(body_);
    lv_obj_set_style_text_font(l, font_ ? font_ : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(l, tok.ink_dim, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, view::kScreenWidth - ui::px(16));
    view::set_label_text(l, text);
}

void NetInstrument::build_stat() {
    lv_obj_clean(body_);
    if (body_) {
        lv_obj_add_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(body_, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(body_, LV_SCROLLBAR_MODE_ACTIVE);
    }
    const auto tok = tokens();
    const lv_font_t* f = font_ ? font_ : KVX_FONT(14);

    if (!iface_ready()) {
        auto* l = lv_label_create(body_);
        lv_obj_set_style_text_font(l, f, 0);
        lv_obj_set_style_text_color(l, tok.ink, 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(l, kHeadW);
        view::set_label_text(l, cfg_.link == Link::WifiSta
                                    ? tr("Not associated.\nConnect to a Wi-Fi network.")
                                    : tr("No wired interface.\nAttach the USB Ethernet adapter."));
        return;
    }

    auto duplex = [](const std::string& d) {
        return d == "full" ? tr("full") : d == "half" ? tr("half") : d.c_str(); // i18n-ignore: compared value
    };
    // Compact local info (3 lines) so the switch card + alerts stay on screen.
    const lv_font_t* sf = small_font_ ? small_font_ : f;
    auto add_line = [&](const char* text, lv_color_t color) {
        auto* l = lv_label_create(body_);
        lv_obj_set_style_text_font(l, sf, 0);
        lv_obj_set_style_text_color(l, color, 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_width(l, view::kScreenWidth - ui::px(16));
        view::set_label_text(l, text);
    };

    std::string v;
    if (stat_.carrier) {
        if (stat_.speed_mbps > 0)
            v = sfmt(tr("%s  up  %d Mb %s"), stat_.iface.c_str(), stat_.speed_mbps,
                     stat_.duplex.empty() ? "?" : duplex(stat_.duplex));
        else
            v = sfmt(tr("%s  up"), stat_.iface.c_str());
    } else {
        v = sfmt(tr("%s  down (no carrier)"), stat_.iface.c_str());
    }
    auto* link = lv_label_create(body_);
    lv_obj_set_style_text_font(link, f, 0);
    lv_obj_set_style_text_color(link, stat_.carrier ? tok.ink : tok.ink_dim, 0);
    lv_label_set_long_mode(link, LV_LABEL_LONG_DOT);
    lv_obj_set_width(link, kHeadW);
    view::set_label_text(link, v.c_str());

    const std::string ip = stat_.ipv4.empty()
                               ? "-"
                               : (stat_.prefix >= 0 ? stat_.ipv4 + "/" + std::to_string(stat_.prefix)
                                                    : stat_.ipv4);
    v = sfmt("IP %s   GW %s", ip.c_str(), stat_.gateway.empty() ? "-" : stat_.gateway.c_str()); // i18n-ignore: codes
    add_line(v.c_str(), tok.ink);
    v = sfmt(tr("DNS %s   flaps %ld"), stat_.dns.empty() ? "-" : stat_.dns.c_str(), stat_.flaps);
    add_line(v.c_str(), tok.ink);
    const lv_color_t red = lv_color_hex(0xE04030);
    const lv_color_t amber = lv_color_hex(0xF0A020);

    if (!platform::net_helpers_ready()) {
        add_line(tr("Switch: press K to enable neighbor (needs root)"), tok.ink_dim);
        return;
    }
    // Prefer the live snapshot; fall back to the cached card so leaving/returning
    // to STAT does not wipe a switch that was already seen this session.
    platform::NeighborInfo nb = neighbor_.snapshot();
    if (nb.valid) cached_neighbor_ = nb;
    else nb = cached_neighbor_;
    if (!nb.valid) {
        add_line(neighbor_.running() ? tr("Switch: listening for LLDP/CDP...")
                                     : tr("Switch: listener idle"),
                 tok.ink_dim);
        return;
    }

    add_line(tr("- Switch -"), tok.accent);
    char b[96];
    std::snprintf(b, sizeof(b), "%s  %s", nb.sw.empty() ? "?" : nb.sw.c_str(), nb.port.c_str());
    add_line(b, tok.ink);
    if (nb.nvlan >= 0 || nb.vvlan >= 0) {
        v = nb.vvlan >= 0 ? sfmt(tr("VLAN %d  voice %d"), nb.nvlan, nb.vvlan) : sfmt("VLAN %d", nb.nvlan); // i18n-ignore: code
        add_line(v.c_str(), tok.ink);
    }
    if (!nb.poe.empty()) add_line(nb.poe.c_str(), tok.ink);
    if (!nb.mgmt.empty()) {
        add_line(sfmt(tr("mgmt %s"), nb.mgmt.c_str()).c_str(), tok.ink);
    }
    if (nb.sspeed > 0) {
        add_line(sfmt(tr("switch %d Mb %s"), nb.sspeed, duplex(nb.sduplex)).c_str(), tok.ink);
    }

    // Alerts.
    if (nb.sspeed > 0 && stat_.speed_mbps > 0 && nb.sspeed != stat_.speed_mbps)
        add_line(tr("! speed mismatch"), red);
    if (!nb.sduplex.empty() && !stat_.duplex.empty() && nb.sduplex != stat_.duplex)
        add_line(tr("! duplex mismatch"), red);
    if (stat_.duplex == "half" || nb.sduplex == "half") add_line(tr("! half duplex"), red);
    if (stat_.speed_mbps == 10) add_line(tr("! 10M link"), amber);
    if (stat_.flaps > 0) add_line(tr("! link flapping"), amber);
    if (nb.eap == "request-identity") {
        if (stat_.ipv4.empty()) add_line(tr("! 802.1X: needs login, no DHCP until then"), red);
        else add_line(tr("? 802.1X: in via MAB / guest VLAN?"), amber);
    } else if (nb.eap == "failure") {
        add_line("! 802.1X authentication failed", red); // i18n-ignore: error
    } else if (!nb.eap.empty()) {
        std::snprintf(b, sizeof(b), "802.1X: %s", nb.eap.c_str()); // i18n-ignore: code
        add_line(b, tok.ink_dim);
    }
}

void NetInstrument::build_needs_assoc(const char* feature) {
    lv_obj_clean(body_);
    res_list_ = nullptr;
    res_header_ = nullptr;
    res_title_ = nullptr;
    detail_list_ = nullptr;
    const auto tok = tokens();
    const lv_font_t* f = font_ ? font_ : KVX_FONT(14);
    const lv_color_t red = lv_color_hex(0xE04030);
    auto* title = lv_label_create(body_);
    lv_obj_set_style_text_font(title, f, 0);
    lv_obj_set_style_text_color(title, red, 0);
    lv_label_set_long_mode(title, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(title, kHeadW);
    view::set_label_text(title, tr("Not connected to Wi-Fi"));

    auto* body = lv_label_create(body_);
    lv_obj_set_style_text_font(body, small_font_ ? small_font_ : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(body, tok.ink, 0);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(body, view::kScreenWidth - ui::px(16));
    view::set_label_text(body, sfmt(tr("Connect to a network first to use %s.\n\n"
                                       "Open Network Actions (detail) or Wi-Fi Connect."),
                                    feature).c_str());
}

void NetInstrument::build_ping() {
    if (cfg_.link == Link::WifiSta && !iface_ready()) {
        build_needs_assoc("PING"); // i18n-ignore: name
        return;
    }
    lv_obj_clean(body_);
    const auto tok = tokens();
    const lv_font_t* f = small_font_ ? small_font_ : KVX_FONT(12);

    auto* tgt = lv_label_create(body_);
    lv_obj_set_style_text_font(tgt, f, 0);
    lv_obj_set_style_text_color(tgt, tok.ink, 0);
    lv_label_set_long_mode(tgt, LV_LABEL_LONG_DOT);
    lv_obj_set_width(tgt, kHeadW);
    view::set_label_text(tgt, sfmt((ui::kLarge ? tr("%s  E edit  Shift+S run/stop  R restart  C clear") : tr("%s  E edit  S run/stop  R restart  C clear")),
                                   host_.empty() ? "-" : host_.c_str()).c_str());

    ping_w_ = view::kScreenWidth - ui::px(16);
    lv_obj_update_layout(tgt);
    ping_h_ = lv_obj_get_height(tgt) > 20 ? 40 : 54;  // a header of two lines leaves less room
    if (ping_draw_ && (ping_draw_->header.w != static_cast<uint32_t>(ping_w_) ||
                       ping_draw_->header.h != static_cast<uint32_t>(ping_h_))) {
        lv_draw_buf_destroy(ping_draw_);
        ping_draw_ = nullptr;
    }
    if (!ping_draw_) ping_draw_ = lv_draw_buf_create(ping_w_, ping_h_, LV_COLOR_FORMAT_RGB565, 0);
    if (ping_draw_ && ping_draw_->data) {
        ping_stride_ = static_cast<int>(ping_draw_->header.stride);
        ping_canvas_ = lv_canvas_create(body_);
        lv_canvas_set_draw_buf(ping_canvas_, ping_draw_);
        lv_obj_set_size(ping_canvas_, ping_w_, ping_h_);        // flex must not resize it
        lv_obj_set_style_flex_grow(ping_canvas_, 0, 0);
        lv_obj_set_style_border_width(ping_canvas_, ui::px(1), 0);
        lv_obj_set_style_border_color(ping_canvas_, tok.rule, 0);
        lv_obj_remove_flag(ping_canvas_, LV_OBJ_FLAG_SCROLLABLE);
    }

    ping_stats_ = lv_label_create(body_);
    lv_obj_set_style_text_font(ping_stats_, f, 0);
    lv_obj_set_style_text_color(ping_stats_, tok.ink, 0);
    lv_obj_set_width(ping_stats_, view::kScreenWidth - ui::px(16));
    view::set_label_text(ping_stats_, tr("recv 0  loss 0%  avg - min - max -"));
    flush_probe();
}

void NetInstrument::load_ports() {
    ports_.clear();
    std::ifstream in(tools::config_file("netports.txt"));
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::istringstream ss(line);
        int num = 0;
        std::string name;
        ss >> num;
        std::getline(ss, name);
        while (!name.empty() && name.front() == ' ') name.erase(name.begin());
        if (num > 0 && num < 65536) ports_.push_back({num, name});
    }
    if (ports_.empty()) {
        static const std::pair<int, const char*> kDefault[] = {
            {21, "ftp"},   {22, "ssh"},    {23, "telnet"}, {25, "smtp"},   {53, "dns"},
            {80, "http"},  {88, "krb"},    {110, "pop3"},  {135, "msrpc"}, {139, "nbios"},
            {143, "imap"}, {389, "ldap"},  {443, "https"}, {445, "smb"},   {502, "modbus"},
            {515, "lpd"},  {554, "rtsp"},  {631, "ipp"},   {1883, "mqtt"}, {3306, "mysql"},
            {3389, "rdp"}, {5000, "upnp"}, {5432, "pgsql"},{5900, "vnc"},  {8000, "http"},
            {8080, "http"},{8443, "https"},{9100, "jetd"}};
        for (const auto& p : kDefault) ports_.push_back({p.first, p.second});
    }
}

void NetInstrument::save_ports() {
    std::ofstream out(tools::config_file("netports.txt"), std::ios::trunc);
    for (const auto& p : ports_) out << p.first << " " << p.second << "\n";
}

void NetInstrument::build_port() {
    lv_obj_clean(body_);
    port_cells_.clear();
    const auto tok = tokens();
    const lv_font_t* small = small_font_ ? small_font_ : KVX_FONT(12);
    const lv_font_t* big = font_ ? font_ : KVX_FONT(14);

    auto* tgt = lv_label_create(body_);
    lv_obj_set_style_text_font(tgt, small, 0);
    lv_obj_set_style_text_color(tgt, tok.accent, 0);
    lv_label_set_long_mode(tgt, LV_LABEL_LONG_DOT);
    lv_obj_set_width(tgt, kHeadW);
    view::set_label_text(tgt, port_edit_ ? (ui::kLarge ? tr("Edit ports: Enter edit  Shift+D del  P done") : tr("Edit ports: Enter edit  D del  P done"))
                                         : sfmt((ui::kLarge ? tr("%s   Shift+S scan  Enter open  P ports") : tr("%s   S scan  Enter open  P ports")),
                                                host_.empty() ? "-" : host_.c_str()).c_str());

    auto* grid = lv_obj_create(body_);
    lv_obj_remove_style_all(grid);
    lv_obj_set_width(grid, view::kScreenWidth - ui::px(10));
    lv_obj_set_height(grid, view::kContentHeight - ui::px(56));
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(grid, ui::px(3), 0);
    lv_obj_set_style_pad_column(grid, ui::px(3), 0);
    lv_obj_set_scroll_dir(grid, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(grid, LV_SCROLLBAR_MODE_OFF);

    const int total = static_cast<int>(ports_.size()) + (port_edit_ ? 1 : 0);  // +1 = "+" tile
    for (int i = 0; i < total; ++i) {
        const bool plus = i >= static_cast<int>(ports_.size());
        auto* key = lv_obj_create(grid);
        lv_obj_remove_style_all(key);
        lv_obj_set_size(key, ui::px(48), ui::px(30));
        lv_obj_set_style_radius(key, ui::px(4), 0);
        lv_obj_set_style_bg_opa(key, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(key, tok.surface, 0);
        lv_obj_set_style_border_width(key, ui::px(1), 0);
        lv_obj_clear_flag(key, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(key, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(key, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_all(key, 0, 0);

        auto* num = lv_label_create(key);
        lv_obj_set_style_text_font(num, big, 0);
        auto* nm = lv_label_create(key);
        lv_obj_set_style_text_font(nm, small, 0);
        if (plus) {
            lv_label_set_text(num, "+");
            // i18n: max 44 px at 11
            view::set_label_text(nm, tr("add"));
        } else {
            char n[8];
            std::snprintf(n, sizeof(n), "%d", ports_[static_cast<size_t>(i)].first);
            lv_label_set_text(num, n);
            lv_label_set_text(nm, ports_[static_cast<size_t>(i)].second.c_str());
        }
        port_cells_.push_back(key);
    }
    if (port_sel_ >= total) port_sel_ = total - 1;
    if (port_sel_ < 0) port_sel_ = 0;
    restyle_ports();
}

void NetInstrument::restyle_ports() {
    const auto tok = tokens();
    std::vector<int> st;
    {
        std::lock_guard<std::mutex> lock(mu_);
        st = port_state_vec_;
    }
    for (size_t i = 0; i < port_cells_.size(); ++i) {
        lv_obj_t* key = port_cells_[i];
        if (!key || !lv_obj_is_valid(key)) continue;
        const bool plus = i >= ports_.size();
        const bool sel = static_cast<int>(i) == port_sel_;  // focus highlight in both modes
        lv_color_t border = tok.rule, numc = tok.ink, namec = tok.ink_dim;
        if (port_edit_) {
            border = sel ? tok.accent : tok.rule;
            numc = sel ? tok.accent : tok.ink_dim;
            namec = tok.ink_dim;
        } else if (!plus) {
            const int s = i < st.size() ? st[i] : 0;
            border = sel ? tok.accent : (s == 1 ? tok.accent : tok.rule);
            numc = s == 1 ? tok.accent : (s == 2 ? tok.ink_dim : tok.ink);
            namec = s == 1 ? tok.accent : tok.ink_dim;
        }
        lv_obj_set_style_border_color(key, border, 0);
        lv_obj_set_style_border_width(key, sel ? ui::px(2) : ui::px(1), 0);
        auto* num = lv_obj_get_child(key, 0);
        auto* nm = lv_obj_get_child(key, 1);
        if (num) lv_obj_set_style_text_color(num, numc, 0);
        if (nm) lv_obj_set_style_text_color(nm, namec, 0);
    }
    if (port_sel_ >= 0 && port_sel_ < static_cast<int>(port_cells_.size()))
        lv_obj_scroll_to_view(port_cells_[static_cast<size_t>(port_sel_)], LV_ANIM_OFF);
}

void NetInstrument::port_edit_selected() {
    // Enter on a port tile (edit mode): edit it; on the "+" tile: add a new one.
    port_field_edit_ = true;
    if (port_sel_ < static_cast<int>(ports_.size())) {
        char b[48];
        std::snprintf(b, sizeof(b), "%d %s", ports_[static_cast<size_t>(port_sel_)].first,
                      ports_[static_cast<size_t>(port_sel_)].second.c_str());
        edit_buf_ = b;
    } else {
        edit_buf_.clear();  // add new
    }
    editing_ = true;
    platform::set_text_entry(true);
    lv_obj_clean(body_);
    port_cells_.clear();
    const auto tok = tokens();
    const lv_font_t* f = font_ ? font_ : KVX_FONT(14);
    auto* h = lv_label_create(body_);
    lv_obj_set_style_text_font(h, small_font_ ? small_font_ : f, 0);
    lv_obj_set_style_text_color(h, tok.ink_dim, 0);
    lv_obj_set_width(h, kHeadW);
    view::set_label_text(h, tr("Port:  <number> <name>   (Enter ok, Esc cancel)"));
    input_ = lv_label_create(body_);
    lv_obj_set_style_text_font(input_, f, 0);
    lv_obj_set_style_text_color(input_, tok.accent, 0);
    lv_obj_set_width(input_, view::kScreenWidth - ui::px(16));
    lv_label_set_text(input_, (edit_buf_ + "_").c_str());
}

void NetInstrument::build_net() {
    if (cfg_.link == Link::WifiSta && !iface_ready()) {
        build_needs_assoc("NET"); // i18n-ignore: name
        return;
    }
    res_sel_ = 0;
    make_result_table(sfmt((ui::kLarge ? tr("Target %s   E edit  Shift+S run  Enter open") : tr("Target %s   E edit  S run  Enter open")), host_.empty() ? "-" : host_.c_str()).c_str(),
                      tr("Kind"), tr("Value"), tr("Extra"), tr("Note"));
    flush_probe();
}

lv_obj_t* NetInstrument::make_table_row(lv_obj_t* parent, bool header) {
    const auto tok = tokens();
    const lv_font_t* f = small_font_ ? small_font_ : KVX_FONT(12);
    const int row_w = view::kScreenWidth - ui::px(10);
    const int clip_w = std::max(40, row_w - table_w0_ - 4);

    auto* row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, row_w, ui::px(16));
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    // Frozen first column (IP / VLAN id / Kind …).
    auto* freeze = lv_label_create(row);
    lv_obj_set_pos(freeze, ui::px(2), ui::px(1));
    lv_obj_set_width(freeze, table_w0_);
    lv_label_set_long_mode(freeze, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(freeze, f, 0);
    lv_label_set_text(freeze, "");
    lv_obj_set_style_text_color(freeze, header ? tok.ink_dim : tok.ink, 0);

    // Clip window for the wide scrollable columns (children clipped to this box).
    auto* clip = lv_obj_create(row);
    lv_obj_remove_style_all(clip);
    lv_obj_set_pos(clip, table_w0_ + ui::px(4), 0);
    lv_obj_set_size(clip, clip_w, ui::px(16));
    lv_obj_clear_flag(clip, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(clip, LV_OBJ_FLAG_OVERFLOW_VISIBLE);

    auto* inner = lv_obj_create(clip);
    lv_obj_remove_style_all(inner);
    const int inner_w = table_w1_ + table_w2_ + table_w3_ + ui::px(8);
    lv_obj_set_size(inner, inner_w, ui::px(16));
    lv_obj_set_pos(inner, -h_scroll_, 0);
    lv_obj_set_flex_flow(inner, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(inner, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(inner, ui::px(2), 0);
    lv_obj_clear_flag(inner, LV_OBJ_FLAG_SCROLLABLE);
    res_h_inners_.push_back(inner);

    auto add = [&](int w) {
        auto* label = lv_label_create(inner);
        lv_obj_set_width(label, w);
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_font(label, f, 0);
        lv_label_set_text(label, "");
        lv_obj_set_style_text_color(label, header ? tok.ink_dim : tok.ink, 0);
        return label;
    };
    add(table_w1_);
    add(table_w2_);
    add(table_w3_);

    if (header) {
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(row, ui::px(1), 0);
        lv_obj_set_style_border_color(row, tok.rule, 0);
        lv_obj_set_style_border_opa(row, LV_OPA_COVER, 0);
    }
    // Store freeze as child 0 for set_table_rows (clip is child 1).
    return row;
}

void NetInstrument::apply_hscroll() {
    for (lv_obj_t* inner : res_h_inners_) {
        if (inner && lv_obj_is_valid(inner)) lv_obj_set_x(inner, -h_scroll_);
    }
}

bool NetInstrument::table_can_hscroll() const {
    return res_list_ && lv_obj_is_valid(res_list_) && !detail_mode_ && h_scroll_max_ > 0;
}

bool NetInstrument::hscroll_table(int dir) {
    if (!table_can_hscroll()) return false;
    const int step = 48;
    const int next = std::max(0, std::min(h_scroll_max_, h_scroll_ + (dir > 0 ? step : -step)));
    if (next == h_scroll_) return true;  // at edge, still "handled" by arrows
    h_scroll_ = next;
    apply_hscroll();
    return true;
}

void NetInstrument::make_result_table(const char* header, const char* h0, const char* h1, const char* h2,
                                      const char* h3, int w0, int w1, int w2, int w3) {
    lv_obj_clean(body_);
    // Body must not steal vertical scroll from the list / detail.
    if (body_) lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
    res_rows_.clear();
    res_h_inners_.clear();
    res_last_.clear();
    res_header_ = nullptr;
    res_title_ = nullptr;
    h_scroll_ = 0;
    table_w0_ = w0;
    table_w1_ = w1;
    table_w2_ = w2;
    table_w3_ = w3;
    const int row_w = view::kScreenWidth - ui::px(10);
    const int clip_w = std::max(40, row_w - table_w0_ - 4);
    const int inner_w = table_w1_ + table_w2_ + table_w3_ + ui::px(8);
    h_scroll_max_ = std::max(0, inner_w - clip_w);

    const auto tok = tokens();
    const lv_font_t* f = small_font_ ? small_font_ : KVX_FONT(12);
    res_title_ = lv_label_create(body_);
    lv_obj_set_style_text_font(res_title_, f, 0);
    lv_obj_set_style_text_color(res_title_, tok.ink, 0);
    lv_label_set_long_mode(res_title_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(res_title_, kHeadW);
    view::set_label_text(res_title_, h_scroll_max_ > 0 ? sfmt(tr("%s   5/7 cols"), header).c_str() : header);

    res_header_ = make_table_row(body_, true);
    // freeze = child 0; clip/inner labels = c1..c3
    if (lv_obj_get_child_cnt(res_header_) >= 1)
        view::set_label_text(lv_obj_get_child(res_header_, 0), h0);
    if (!res_h_inners_.empty() && lv_obj_get_child_cnt(res_h_inners_.back()) >= 3) {
        view::set_label_text(lv_obj_get_child(res_h_inners_.back(), 0), h1);
        view::set_label_text(lv_obj_get_child(res_h_inners_.back(), 1), h2);
        view::set_label_text(lv_obj_get_child(res_h_inners_.back(), 2), h3);
    }

    res_list_ = lv_obj_create(body_);
    lv_obj_remove_style_all(res_list_);
    lv_obj_set_width(res_list_, view::kScreenWidth - ui::px(8));
    lv_obj_set_flex_grow(res_list_, 1);
    lv_obj_set_style_min_height(res_list_, ui::px(40), 0);
    lv_obj_set_flex_flow(res_list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(res_list_, 0, 0);
    lv_obj_set_scroll_dir(res_list_, LV_DIR_VER);
    lv_obj_add_flag(res_list_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(res_list_, LV_SCROLLBAR_MODE_ACTIVE);
}

void NetInstrument::set_table_rows(const std::vector<ResultRow>& rows) {
    if (!res_list_ || !lv_obj_is_valid(res_list_)) return;
    const auto tok = tokens();
    if (rows != res_last_) {
        // Keep header's inner (index 0); rebuild data row inners only.
        if (!res_h_inners_.empty()) {
            lv_obj_t* header_inner = res_h_inners_.front();
            res_h_inners_.clear();
            res_h_inners_.push_back(header_inner);
        }
        lv_obj_clean(res_list_);
        res_rows_.clear();
        for (const auto& r : rows) {
            auto* row = make_table_row(res_list_, false);
            if (lv_obj_get_child_cnt(row) >= 1)
                view::set_label_text(lv_obj_get_child(row, 0), shown_result(r.c0).c_str());
            if (!res_h_inners_.empty()) {
                lv_obj_t* inner = res_h_inners_.back();
                if (lv_obj_get_child_cnt(inner) >= 3) {
                    view::set_label_text(lv_obj_get_child(inner, 0), shown_result(r.c1).c_str());
                    view::set_label_text(lv_obj_get_child(inner, 1), shown_result(r.c2).c_str());
                    view::set_label_text(lv_obj_get_child(inner, 2), shown_result(r.c3).c_str());
                }
            }
            res_rows_.push_back(row);
        }
        res_last_ = rows;
        apply_hscroll();
    }
    if (res_sel_ >= static_cast<int>(res_rows_.size())) res_sel_ = static_cast<int>(res_rows_.size()) - 1;
    if (res_sel_ < 0) res_sel_ = 0;
    for (size_t i = 0; i < res_rows_.size(); ++i) {
        lv_obj_t* row = res_rows_[i];
        const bool sel = static_cast<int>(i) == res_sel_;
        lv_obj_set_style_bg_color(row, tok.surface_sel, 0);
        lv_obj_set_style_bg_opa(row, sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(row, ui::px(1), 0);
        lv_obj_set_style_border_color(row, sel ? tok.accent : tok.rule, 0);
        lv_obj_set_style_border_opa(row, LV_OPA_COVER, 0);
        const lv_color_t ink = sel ? tok.ink : tok.ink_dim;
        if (lv_obj_get_child_cnt(row) >= 1)
            lv_obj_set_style_text_color(lv_obj_get_child(row, 0), ink, 0);
        // Data inners start after header inner.
        const size_t ii = i + 1;
        if (ii < res_h_inners_.size() && res_h_inners_[ii] && lv_obj_is_valid(res_h_inners_[ii])) {
            for (uint32_t c = 0; c < lv_obj_get_child_cnt(res_h_inners_[ii]); ++c)
                lv_obj_set_style_text_color(lv_obj_get_child(res_h_inners_[ii], c), ink, 0);
        }
    }
    if (!res_rows_.empty() && res_sel_ < static_cast<int>(res_rows_.size()))
        lv_obj_scroll_to_view(res_rows_[static_cast<size_t>(res_sel_)], LV_ANIM_OFF);
}

void NetInstrument::move_result_sel(int delta) {
    const int n = static_cast<int>(res_rows_.size());
    if (n <= 0) return;
    res_sel_ = std::max(0, std::min(n - 1, res_sel_ + delta));
    set_table_rows(res_last_);  // restyle selection
}

void NetInstrument::build_dhcp() {
    res_sel_ = 0;
    if (cfg_.link == Link::WifiSta && !iface_ready()) {
        build_needs_assoc("DHCP"); // i18n-ignore: name
        return;
    }
    const char* h;
    if (!platform::net_helpers_ready())
        h = tr("DHCP discover   K to enable (needs root)");
    else
        h = (ui::kLarge ? tr("DHCP discover   Shift+S scan  Enter open") : tr("DHCP discover   S scan  Enter open"));
    make_result_table(h, tr("Server"), tr("Offer IP"), tr("Gateway"), "DNS"); // i18n-ignore: name
    flush_probe();
}

void NetInstrument::build_arp() {
    res_sel_ = 0;
    if (cfg_.link == Link::WifiSta && !iface_ready()) {
        build_needs_assoc("ARP"); // i18n-ignore: name
        return;
    }
    std::string h;
    if (!platform::net_helpers_ready())
        h = tr("ARP sweep   K to enable (needs root)");
    else if (!stat_.ipv4.empty())
        h = sfmt((ui::kLarge ? tr("ARP %s/24   Shift+S scan  Enter open") : tr("ARP %s/24   S scan  Enter open")), stat_.ipv4.c_str());
    else
        h = cfg_.link == Link::WifiSta ? tr("ARP sweep   (no IP on Wi-Fi)") : tr("ARP sweep   (no IP on wired port)");
    // Freeze IP; double-width MAC/vendor. Last column = known-exploited CVE count for the vendor.
    make_result_table(h.c_str(), "IP", "MAC", view::detail_label("Vendor"), "CVE", 100, 192, 160, 64); // i18n-ignore: detail_label
    flush_probe();
}

void NetInstrument::build_vlan() {
    res_sel_ = 0;
    if (cfg_.link == Link::WifiSta && !iface_ready()) {
        build_needs_assoc("VLAN"); // i18n-ignore: name
        return;
    }
    std::string h;
    if (!platform::net_helpers_ready())
        h = tr("VLAN trunk   K to enable (needs root)");
    else if (joined_vlan_ >= 0)
        h = sfmt(tr("Joined V%d  %s   X = leave"), joined_vlan_, joined_ip_.c_str());
    else {
        std::lock_guard<std::mutex> lock(mu_);
        if (!vlan_status_.empty() && vlan_info_.empty())
            h = tr(vlan_status_.c_str());
        else
            h = tr("VLAN trunk   Up/Dn pick  Enter join");
    }
    // One VLAN per row; wide subnet column pans with 5/7.
    // i18n: max 80 px at 11
    const char* frames = tr("Frames");
    // i18n: max 72 px at 11
    const char* hosts = tr("Hosts");
    make_result_table(h.c_str(), "VLAN", frames, hosts, tr("Subnet"), 48, 80, 72, 200); // i18n-ignore: name
    flush_probe();
}

void NetInstrument::start_vlan_watch() {
    resolve_iface();
    if (!platform::net_helpers_ready() || !iface_ready() || vlan_worker_.joinable()) return;
    vlan_cancel_ = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        // Keep any previously seen VLANs (persist across tab switches).
        if (vlan_info_.empty()) vlan_status_ = N_("Listening on trunk…");
    }
    const std::string iface = base_iface_;
    vlan_worker_ = std::thread([this, iface]() {
        platform::run_netdiag(
            {"vlan-watch", iface},
            [this](const std::string& line) {
                if (line.rfind("ERR", 0) == 0) { // i18n-ignore: helper output
                    std::lock_guard<std::mutex> lock(mu_);
                    vlan_status_ = line;
                    return;
                }
                if (line.rfind("VLAN|", 0) != 0) return; // i18n-ignore: helper output
                int id = -1, frames = 0, hosts = 0;
                char subnet[64] = {0};
                std::sscanf(line.c_str(), "VLAN|id=%d|frames=%d|hosts=%d|subnet=%63s", &id, &frames, // i18n-ignore: helper output
                            &hosts, subnet);
                if (id < 0) return;
                std::lock_guard<std::mutex> lock(mu_);
                VlanInfo& info = vlan_info_[id];
                info.frames = frames;
                info.hosts = hosts;
                if (subnet[0]) info.subnet = subnet;
                vlan_status_.clear();
            },
            &vlan_cancel_);
    });
}

void NetInstrument::stop_vlan_watch() {
    vlan_cancel_ = true;
    if (vlan_worker_.joinable()) vlan_worker_.join();
}

void NetInstrument::do_vlan_join() {
    // Pick the selected VLAN id from the sorted map.
    int id = -1;
    {
        std::lock_guard<std::mutex> lock(mu_);
        int i = 0;
        for (const auto& kv : vlan_info_) {
            if (i == res_sel_) { id = kv.first; break; }
            ++i;
        }
    }
    if (id < 0) return;
    stop_probe();
    cancel_ = false;
    running_ = true;
    update_chip();
    const std::string iface = base_iface_;
    const std::string idstr = std::to_string(id);
    worker_ = std::thread([this, iface, idstr, id]() {
        platform::run_netdiag(
            {"vlan-join", iface, idstr},
            [this, id](const std::string& line) {
                if (line.rfind("JOINED|", 0) == 0) { // i18n-ignore: helper output
                    std::string sub, ipp;
                    const auto ps = line.find("|sub="); // i18n-ignore: helper output
                    const auto pi = line.find("|ip="); // i18n-ignore: helper output
                    const auto pe = line.find("|server="); // i18n-ignore: helper output
                    if (ps != std::string::npos && pi != std::string::npos)
                        sub = line.substr(ps + 5, pi - (ps + 5));
                    if (pi != std::string::npos)
                        ipp = line.substr(pi + 4, pe == std::string::npos ? std::string::npos : pe - (pi + 4));
                    std::lock_guard<std::mutex> lock(mu_);
                    joined_vlan_ = id;
                    joined_sub_ = sub;
                    joined_ip_ = ipp;
                } else if (line.rfind("ERR", 0) == 0) { // i18n-ignore: helper output
                    std::lock_guard<std::mutex> lock(mu_);
                    vlan_status_ = line;
                }
            },
            &cancel_);
        // Route the other tabs onto the VLAN sub-interface while joined.
        if (joined_vlan_ == id && !joined_sub_.empty()) iface_ = joined_sub_;
        running_ = false;
    });
}

void NetInstrument::do_vlan_leave() {
    if (joined_vlan_ < 0) return;
    stop_probe();
    const std::string iface = base_iface_;
    const std::string idstr = std::to_string(joined_vlan_);
    cancel_ = false;
    running_ = true;
    update_chip();
    worker_ = std::thread([this, iface, idstr]() {
        platform::run_netdiag({"vlan-leave", iface, idstr}, [](const std::string&) {}, &cancel_);
        std::lock_guard<std::mutex> lock(mu_);
        joined_vlan_ = -1;
        joined_sub_.clear();
        joined_ip_.clear();
        iface_ = base_iface_;
        running_ = false;
    });
}

void NetInstrument::append_log_row(const std::string& note) {
    const std::string path = tools::data_dir(cfg_.data_slug.c_str()) + "/netlog.csv";
    std::ifstream probe(path);
    const bool fresh = !probe.good() || probe.peek() == std::ifstream::traits_type::eof();
    probe.close();
    std::ofstream out(path, std::ios::app);
    if (!out) return;
    if (fresh)
        out << "time,switch,port,vlan,voice_vlan,mgmt,poe,link,ip,gateway,flaps,eap,note\n";
    const platform::NeighborInfo nb = neighbor_.snapshot();
    char ts[32];
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#if !defined(_WIN32)
    localtime_r(&t, &tm);
#endif
    std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M", &tm);
    auto q = [](const std::string& s) { std::string r; for (char c : s) if (c != ',' && c != '\n') r += c; return r; };
    char link[32];
    if (stat_.carrier) std::snprintf(link, sizeof(link), "%dMb/%s", stat_.speed_mbps, stat_.duplex.c_str()); // i18n-ignore: name
    else std::snprintf(link, sizeof(link), "down");
    out << ts << "," << q(nb.sw) << "," << q(nb.port) << "," << (nb.nvlan >= 0 ? std::to_string(nb.nvlan) : "")
        << "," << (nb.vvlan >= 0 ? std::to_string(nb.vvlan) : "") << "," << q(nb.mgmt) << "," << q(nb.poe)
        << "," << link << "," << q(stat_.ipv4) << "," << q(stat_.gateway) << "," << stat_.flaps << ","
        << q(nb.eap) << "," << q(note) << "\n";
}

void NetInstrument::build_log() {
    lv_obj_clean(body_);
    const auto tok = tokens();
    const lv_font_t* f = small_font_ ? small_font_ : KVX_FONT(12);
    auto* hdr = lv_label_create(body_);
    lv_obj_set_style_text_font(hdr, f, 0);
    lv_obj_set_style_text_color(hdr, tok.accent, 0);
    lv_obj_set_width(hdr, kHeadW);
    view::set_label_text(hdr, tr("Port log   E = add note"));

    // Tail of the CSV (last few rows).
    std::vector<std::string> lines;
    {
        std::ifstream in(tools::data_dir(cfg_.data_slug.c_str()) + "/netlog.csv");
        std::string l;
        while (std::getline(in, l)) lines.push_back(l);
    }
    std::string body;
    const int start = std::max(0, static_cast<int>(lines.size()) - 6);
    for (int i = start; i < static_cast<int>(lines.size()); ++i) {
        // Show time + switch + port + note (cols 0,1,2,12) compactly.
        std::stringstream ss(lines[static_cast<size_t>(i)]);
        std::string c;
        std::vector<std::string> cols;
        while (std::getline(ss, c, ',')) cols.push_back(c);
        if (i == 0) continue;  // header
        if (cols.size() >= 3) {
            body += cols[0] + "  " + (cols[1].empty() ? "?" : cols[1]) + " " + cols[2];
            if (cols.size() >= 13 && !cols[12].empty()) body += "  \"" + cols[12] + "\"";
            body += "\n";
        }
    }
    if (body.empty()) body = tr("No rows yet. A row is logged when a switch+port\nis seen (STAT tab). E adds a labelled note.");
    auto* b = lv_label_create(body_);
    lv_obj_set_style_text_font(b, f, 0);
    lv_obj_set_style_text_color(b, tok.ink, 0);
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(b, view::kScreenWidth - ui::px(16));
    view::set_label_text(b, body.c_str());
}

// ---- host editing -----------------------------------------------------------

void NetInstrument::begin_edit() {
    stop_probe();
    editing_ = true;
    edit_buf_ = host_;
    platform::set_text_entry(true);
    // Cleaning body_ frees the per-tab widgets; drop the stale pointers so the
    // flush timer never dereferences them.
    ping_canvas_ = nullptr;
    ping_stats_ = nullptr;
    res_list_ = nullptr;
    res_rows_.clear();
    port_cells_.clear();
    lv_obj_clean(body_);
    const auto tok = tokens();
    const lv_font_t* f = font_ ? font_ : KVX_FONT(14);
    auto* h = lv_label_create(body_);
    lv_obj_set_style_text_font(h, small_font_ ? small_font_ : f, 0);
    lv_obj_set_style_text_color(h, tok.ink_dim, 0);
    lv_obj_set_width(h, kHeadW);
    view::set_label_text(h, note_mode_ ? tr("Log note (<=40 chars)   (Enter ok, Esc cancel)")
                                       : tr("Target host / IP   (Enter ok, Esc cancel)"));
    if (note_mode_) edit_buf_.clear();
    // Plain label editor (the textarea widget does not lay out in this flex body).
    input_ = lv_label_create(body_);
    lv_obj_set_style_text_font(input_, f, 0);
    lv_obj_set_style_text_color(input_, tok.accent, 0);
    lv_label_set_long_mode(input_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(input_, view::kScreenWidth - ui::px(16));
    lv_label_set_text(input_, (edit_buf_ + "_").c_str());
}

void NetInstrument::commit_edit() {
    if (port_field_edit_) {
        std::istringstream ss(edit_buf_);
        int num = 0;
        std::string name;
        ss >> num;
        std::getline(ss, name);
        while (!name.empty() && name.front() == ' ') name.erase(name.begin());
        if (num > 0 && num < 65536) {
            if (port_sel_ < static_cast<int>(ports_.size()))
                ports_[static_cast<size_t>(port_sel_)] = {num, name};
            else
                ports_.push_back({num, name});
            save_ports();
        }
        port_field_edit_ = false;
    } else if (note_mode_) {
        if (edit_buf_.size() > 40) edit_buf_.resize(40);
        append_log_row(edit_buf_);
        note_mode_ = false;
    } else {
        host_ = edit_buf_;
    }
    editing_ = false;
    input_ = nullptr;
    platform::set_text_entry(false);
    rebuild_body();
}

void NetInstrument::cancel_edit() {
    editing_ = false;
    note_mode_ = false;
    port_field_edit_ = false;
    input_ = nullptr;
    platform::set_text_entry(false);
    rebuild_body();
}

const char* NetInstrument::typing_hint() const {
    // i18n: max 264 px at 11
    return editing_ ? tr("Type host - Enter ok - Esc cancel") : nullptr;
}

// ---- probe worker -----------------------------------------------------------

void NetInstrument::start_probe() {
    resolve_iface();
    if ((tab_ == Ping || tab_ == Port || tab_ == Net) && host_.empty()) {
        begin_edit();
        return;
    }
    if ((tab_ == Dhcp || tab_ == Arp || tab_ == Vlan) && cfg_.link == Link::WifiSta && !iface_ready()) {
        rebuild_body();
        return;
    }
    if ((tab_ == Dhcp || tab_ == Arp) && !platform::net_helpers_ready()) {
        ask_caps();
        return;
    }
    stop_probe();
    cancel_ = false;
    running_ = true;
    if (on_scan_busy_) on_scan_busy_(true);
    const int tab = tab_;
    // List tabs accumulate independent scan sessions; open the new one.
    int scan_idx = -1;
    if (tab == Arp || tab == Dhcp || tab == Net) {
        scans_[static_cast<size_t>(tab)].push_back({});
        scan_idx = static_cast<int>(scans_[static_cast<size_t>(tab)].size()) - 1;
        view_idx_[static_cast<size_t>(tab)] = scan_idx;
        res_sel_ = 0;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        // PING keeps its history across S (pause/resume) and tab switches; only
        // R (restart) and C (clear) wipe it.
        if (tab == Ping && ping_rtts_.empty()) ping_min_ = 1e9f;
        if (tab == Port) port_state_vec_.assign(ports_.size(), 0);
    }
    update_chip();

    const std::string host = host_;
    const std::string iface = iface_;
    const std::string dns = stat_.dns;
    const std::string cidr = stat_.ipv4.empty() ? "" : (stat_.ipv4 + "/24");
    std::vector<int> port_nums;
    for (const auto& p : ports_) port_nums.push_back(p.first);
    worker_ = std::thread([this, tab, scan_idx, host, iface, dns, cidr, port_nums]() {
        auto push = [this, tab, scan_idx](ResultRow r) {
            std::lock_guard<std::mutex> lock(mu_);
            auto& sv = scans_[static_cast<size_t>(tab)];
            if (scan_idx >= 0 && scan_idx < static_cast<int>(sv.size()))
                sv[static_cast<size_t>(scan_idx)].push_back(std::move(r));
        };
        auto push_msg = [&push](const std::string& msg) {
            ResultRow r;
            r.kind = "msg";
            r.c0 = msg;
            r.fields = {{N_("Message"), msg}};
            push(std::move(r));
        };
        if (tab == Ping) {
            platform::run_ping(host, iface, 60,
                               [this](const platform::PingReply& r) {
                                   std::lock_guard<std::mutex> lock(mu_);
                                   ping_rtts_.push_back(r.lost ? -1.f : static_cast<float>(r.rtt_ms));
                                   if (r.lost) {
                                       ++ping_lost_;
                                   } else {
                                       ++ping_recv_;
                                       ping_sum_ += static_cast<float>(r.rtt_ms);
                                       ping_min_ = std::min(ping_min_, static_cast<float>(r.rtt_ms));
                                       ping_max_ = std::max(ping_max_, static_cast<float>(r.rtt_ms));
                                   }
                               },
                               &cancel_);
        } else if (tab == Port) {
            for (size_t i = 0; i < port_nums.size(); ++i) {
                if (cancel_) break;
                const auto res = platform::tcp_probe(host, static_cast<uint16_t>(port_nums[i]), 700);
                std::lock_guard<std::mutex> lock(mu_);
                if (i < port_state_vec_.size()) port_state_vec_[i] = res.open ? 1 : 2;
            }
        } else if (tab == Net) {
            std::vector<platform::DnsAnswer> ans;
            std::string err;
            if (platform::dns_query(host, platform::DnsType::A, dns, ans, err) && !ans.empty()) {
                for (size_t k = 0; k < ans.size() && k < 8; ++k) {
                    ResultRow r;
                    r.kind = "net";
                    r.c0 = "DNS"; // i18n-ignore: name
                    r.c1 = ans[k].text;
                    r.c2 = host;
                    r.c3 = "A";
                    r.ip = ans[k].text;
                    r.fields = {{N_("Kind"), "DNS A"}, {N_("Host"), host}, {N_("Answer"), ans[k].text}}; // i18n-ignore: name
                    push(std::move(r));
                }
            } else {
                ResultRow r;
                r.kind = "net";
                r.c0 = "DNS"; // i18n-ignore: name
                r.c1 = err.empty() ? "no answer" : err; // i18n-ignore: error
                r.c2 = host;
                r.fields = {{N_("Kind"), "DNS"}, {N_("Host"), host}, {"Error", err.empty() ? "no answer" : err}}; // i18n-ignore: error
                push(std::move(r));
            }
            const auto http = platform::http_request(
                "GET", "http://connectivitycheck.gstatic.com/generate_204", {}, 5, 4096); // i18n-ignore: helper output
            {
                ResultRow r;
                r.kind = "net";
                r.c0 = "Internet"; // i18n-ignore: name
                if (!http.error.empty()) {
                    r.c1 = "blocked";
                    r.c2 = http.error;
                    r.fields = {{N_("Kind"), "Internet"}, {N_("Status"), "blocked"}, {"Error", http.error}}; // i18n-ignore: error
                } else if (http.status == 204) {
                    r.c1 = "online";
                    r.fields = {{N_("Kind"), "Internet"}, {N_("Status"), "online"}, {"HTTP", "204"}}; // i18n-ignore: stored value
                } else {
                    r.c1 = "captive";
                    const auto loc = http.headers.find("Location:"); // i18n-ignore: helper output
                    if (loc != std::string::npos) {
                        const auto eol = http.headers.find('\n', loc);
                        r.c2 = http.headers.substr(loc + 9, eol - loc - 9);
                    }
                    r.fields = {{N_("Kind"), "Internet"}, // i18n-ignore: name
                                {N_("Status"), "captive portal"}, // i18n-ignore: stored value
                                {"HTTP", std::to_string(http.status)}, // i18n-ignore: name
                                {N_("Location"), r.c2}};
                }
                push(std::move(r));
            }
            platform::run_traceroute(host, iface, 20,
                                     [&push](const platform::TraceHop& h) {
                                         ResultRow r;
                                         r.kind = "net";
                                         r.c0 = "hop " + std::to_string(h.ttl); // i18n-ignore: stored value
                                         if (h.timeout) {
                                             r.c1 = "*";
                                             r.fields = {{N_("Kind"), "traceroute"},
                                                         {"TTL", std::to_string(h.ttl)}, // i18n-ignore: name
                                                         {N_("Status"), "timeout"}};
                                         } else {
                                             r.c1 = h.ip;
                                             char ms[16];
                                             std::snprintf(ms, sizeof(ms), "%.0fms", h.rtt_ms); // i18n-ignore: stored value
                                             r.c2 = ms;
                                             r.ip = h.ip;
                                             r.fields = {{N_("Kind"), "traceroute"},
                                                         {"TTL", std::to_string(h.ttl)}, // i18n-ignore: name
                                                         {"IP", h.ip}, // i18n-ignore: name
                                                         {"RTT", ms}}; // i18n-ignore: name
                                         }
                                         push(std::move(r));
                                     },
                                     &cancel_);
        } else if (tab == Dhcp) {
            auto parse_kv = [](const std::string& s) {
                std::map<std::string, std::string> m;
                size_t pos = 0;
                while (pos < s.size()) {
                    auto bar = s.find('|', pos);
                    const std::string tok = s.substr(pos, bar == std::string::npos ? std::string::npos : bar - pos);
                    pos = bar == std::string::npos ? s.size() : bar + 1;
                    const auto eq = tok.find('=');
                    if (eq == std::string::npos) continue;
                    m[tok.substr(0, eq)] = tok.substr(eq + 1);
                }
                return m;
            };
            const bool ok = platform::run_netdiag(
                {"dhcp", iface},
                [&push, &push_msg, &parse_kv](const std::string& line) {
                    if (line.rfind("OFFER|", 0) == 0) { // i18n-ignore: helper output
                        const auto m = parse_kv(line.substr(6));
                        ResultRow r;
                        r.kind = "dhcp";
                        r.c0 = m.count("server") ? m.at("server") : "?";
                        r.c1 = m.count("ip") ? m.at("ip") : "-";
                        r.c2 = m.count("gw") ? m.at("gw") : "-";
                        r.c3 = m.count("dns") ? m.at("dns") : "-";
                        r.ip = r.c1;
                        r.fields = {{N_("Server"), r.c0},
                                    {N_("Offered IP"), r.c1},
                                    {N_("Gateway"), r.c2},
                                    {"DNS", r.c3}, // i18n-ignore: helper output
                                    {N_("Lease"), m.count("lease") ? m.at("lease") + "s" : "-"},
                                    {N_("Domain"), m.count("domain") ? m.at("domain") : "-"},
                                    {"TFTP", m.count("tftp") ? m.at("tftp") : "-"}, // i18n-ignore: helper output
                                    {N_("Relay"), m.count("relay") ? m.at("relay") : "-"}};
                        push(std::move(r));
                    } else if (line.rfind("ROGUE|", 0) == 0) { // i18n-ignore: helper output
                        push_msg("! ROGUE: multiple DHCP servers"); // i18n-ignore: stored, shown_result() translates it
                    } else if (line.rfind("ERR", 0) == 0) { // i18n-ignore: helper output
                        push_msg(line);
                    }
                },
                &cancel_);
            if (!ok) push_msg("helper unavailable"); // i18n-ignore: error
        } else if (tab == Arp) {
            const bool ok = platform::run_netdiag(
                {"arp", iface, cidr},
                [&push, &push_msg](const std::string& line) {
                    if (line.rfind("ERR", 0) == 0) { // i18n-ignore: helper output
                        push_msg(line);
                        return;
                    }
                    if (line.rfind("ARP|", 0) != 0) return; // i18n-ignore: helper output
                    std::string ip, mac;
                    const auto p1 = line.find("ip=");
                    const auto p2 = line.find("|mac="); // i18n-ignore: helper output
                    if (p1 != std::string::npos && p2 != std::string::npos) {
                        ip = line.substr(p1 + 3, p2 - (p1 + 3));
                        mac = line.substr(p2 + 5);
                    }
                    ResultRow r;
                    r.kind = "arp";
                    r.c0 = ip;
                    r.c1 = mac;
                    r.ip = ip;
                    r.mac = mac;
                    tools::oui::Match match;
                    if (tools::oui::ensure_loaded()) match = tools::oui::lookup(mac);
                    r.confidence = oui_confidence(match.bit_length, match.found);
                    r.c2 = match.vendor.empty() ? (match.found ? "(private)" : "?") : match.vendor; // i18n-ignore: stored value
                    std::string conf_str = "-";
                    if (r.confidence >= 0) {
                        char conf[8];
                        std::snprintf(conf, sizeof(conf), "%d%%", r.confidence);
                        conf_str = conf;
                    }
                    // Known-exploited CVEs for this vendor (cached per vendor token).
                    static std::map<std::string, int> cve_cache;
                    const std::string tok = tools::cve_vendor_token(r.c2);
                    int ncve = 0;
                    if (!tok.empty()) {
                        auto it = cve_cache.find(tok);
                        ncve = it != cve_cache.end() ? it->second
                                                     : (cve_cache[tok] = tools::cve_count(tools::cve_shared(), tok));
                    }
                    r.c3 = ncve > 0 ? std::to_string(ncve) : "-";
                    r.fields = {{"IP", ip}, // i18n-ignore: name
                                {"MAC", mac}, // i18n-ignore: name
                                {"Vendor", r.c2}, // i18n-ignore: stored value
                                {"CVE", r.c3},
                                {N_("Confidence"), conf_str},
                                {N_("OUI block"), match.block_type ? match.block_type : ""},
                                {N_("Prefix bits"), match.found ? std::to_string(match.bit_length) : "-"}};
                    push(std::move(r));
                },
                &cancel_);
            if (!ok) push_msg("helper unavailable"); // i18n-ignore: error
        }
        running_ = false;
    });
}

void NetInstrument::begin_scan_session() { start_probe(); }

void NetInstrument::add_scan_row(int tab, ResultRow row) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!scans_[static_cast<size_t>(tab)].empty())
        scans_[static_cast<size_t>(tab)].back().push_back(std::move(row));
}

int NetInstrument::oui_confidence(int bit_length, bool found) {
    if (!found) return 0;
    if (bit_length >= 36) return 95;
    if (bit_length >= 28) return 85;
    if (bit_length >= 24) return 70;
    return 50;
}

void NetInstrument::stop_probe() {
    cancel_ = true;
    if (worker_.joinable()) worker_.join();
    const bool was = running_;
    running_ = false;
    if (was && on_scan_busy_) on_scan_busy_(false);
}

void NetInstrument::flush_probe() {
    if (editing_ || detail_mode_ || save_prompt_) return;
    if (!running_ && on_scan_busy_) on_scan_busy_(false);
    const auto tok = tokens();
    if (tab_ == Ping && ping_canvas_ && ping_draw_ && ping_draw_->data) {
        std::vector<float> rtts;
        int recv, lost;
        float sum, mn, mx;
        {
            std::lock_guard<std::mutex> lock(mu_);
            rtts = ping_rtts_;
            recv = ping_recv_;
            lost = ping_lost_;
            sum = ping_sum_;
            mn = ping_min_;
            mx = ping_max_;
        }
        const uint16_t bg = pack565(tok.bg);
        const uint16_t accent = pack565(tok.accent);
        const uint16_t red = pack565(lv_color_hex(0xE04030));
        uint8_t* d = static_cast<uint8_t*>(ping_draw_->data);
        for (int y = 0; y < ping_h_; ++y)
            for (int x = 0; x < ping_w_; ++x) put_px(d, ping_stride_, ping_w_, ping_h_, x, y, bg);
        const uint16_t grid = pack565(tok.rule);
        const int n = static_cast<int>(rtts.size());
        const int bw = 4;
        const int show = std::min(n, (ping_w_ - 2) / bw);
        const float scale = mx > 0.2f ? mx * 1.1f : 5.f;  // 10% headroom; floor so LAN RTT shows
        const int mid = ping_h_ / 2;
        for (int x = 1; x < ping_w_ - 1; x += 6) put_px(d, ping_stride_, ping_w_, ping_h_, x, mid, grid);
        for (int i = 0; i < show; ++i) {
            const float v = rtts[static_cast<size_t>(n - show + i)];
            const int x = ui::px(1) + i * bw;
            if (v < 0.f) {  // lost: red X from the top
                for (int k = 0; k < 6; ++k) {
                    put_px(d, ping_stride_, ping_w_, ping_h_, x + k % 3, 1 + k, red);
                    put_px(d, ping_stride_, ping_w_, ping_h_, x + 2 - k % 3, 1 + k, red);
                }
            } else {
                int bh = static_cast<int>(v / scale * (ping_h_ - 2));
                if (bh < 2) bh = 2;
                if (bh > ping_h_ - 2) bh = ping_h_ - 2;
                for (int y = ping_h_ - 1 - bh; y < ping_h_ - 1; ++y)
                    for (int bx = x; bx < x + bw - 1; ++bx) put_px(d, ping_stride_, ping_w_, ping_h_, bx, y, accent);
            }
        }
        lv_obj_invalidate(ping_canvas_);
        if (ping_stats_) {
            const int tot = recv + lost;
            view::set_label_text(ping_stats_, sfmt(tr("recv %d  loss %d%%  avg %.0f min %.0f max %.0f"), recv,
                                                   tot ? lost * 100 / tot : 0, recv ? sum / recv : 0.f,
                                                   recv ? mn : 0.f, recv ? mx : 0.f).c_str());
        }
    } else if (tab_ == Port) {
        if (!port_cells_.empty()) restyle_ports();
    } else if (tab_ == Net || tab_ == Dhcp || tab_ == Arp) {
        const int tab = tab_;
        std::vector<ResultRow> rows;
        if (view_idx_[static_cast<size_t>(tab)] == -1) {
            std::lock_guard<std::mutex> lock(mu_);
            const auto& sv = scans_[static_cast<size_t>(tab)];
            for (size_t i = 0; i < sv.size(); ++i) {
                ResultRow r;
                r.kind = "session";
                r.c0 = sfmt(tr("Scan %d"), static_cast<int>(i + 1));
                r.c1 = sfmt(trn("%d row", "%d rows", sv[i].size()), static_cast<int>(sv[i].size()));
                rows.push_back(std::move(r));
            }
            if (rows.empty()) {
                ResultRow r;
                r.kind = "msg";
                // i18n: max 96 px at 11
                r.c0 = tr("No scans yet");
                r.c1 = tr("press S");
                rows.push_back(std::move(r));
            }
        } else {
            std::lock_guard<std::mutex> lock(mu_);
            const auto& sv = scans_[static_cast<size_t>(tab)];
            const int vi = view_idx_[static_cast<size_t>(tab)];
            if (vi >= 0 && vi < static_cast<int>(sv.size())) rows = sv[static_cast<size_t>(vi)];
            if (rows.empty()) {
                ResultRow r;
                r.kind = "msg";
                r.c0 = running_ ? tr("scanning...") : tr("no results");
                rows.push_back(std::move(r));
            }
        }
        set_table_rows(rows);
    } else if (tab_ == Vlan) {
        std::vector<ResultRow> rows;
        std::string status;
        {
            std::lock_guard<std::mutex> lock(mu_);
            status = vlan_status_;
            for (const auto& kv : vlan_info_) {
                // One table row per VLAN id; subnet stays in its own wide column.
                ResultRow r;
                r.kind = "vlan";
                r.c0 = std::to_string(kv.first);
                r.c1 = std::to_string(kv.second.frames);
                r.c2 = std::to_string(kv.second.hosts);
                r.c3 = kv.second.subnet.empty() ? "-" : kv.second.subnet;
                r.fields = {{"VLAN", r.c0}, // i18n-ignore: name
                            {N_("Frames"), r.c1},
                            {N_("Hosts"), r.c2},
                            {N_("Subnet"), r.c3}};
                rows.push_back(std::move(r));
            }
        }
        if (res_title_ && lv_obj_is_valid(res_title_)) {
            const auto tok = tokens();
            if (joined_vlan_ >= 0) {
                // keep join header from build_vlan
            } else if (!status.empty() && rows.empty()) {
                view::set_label_text(res_title_, tr(status.c_str()));
            } else if (rows.empty()) {
                view::set_label_text(res_title_, tr("VLAN trunk   no tagged VLANs yet"));
            } else {
                view::set_label_text(res_title_, tr("VLAN trunk   Up/Dn pick  Enter join"));
            }
            lv_obj_set_style_text_color(res_title_, tok.accent, 0);
        }
        set_table_rows(rows);
    }
}

void NetInstrument::activate_result() {
    const int tab = tab_;
    if (!(tab == Arp || tab == Dhcp || tab == Net)) return;
    if (view_idx_[static_cast<size_t>(tab)] == -1) {
        if (res_sel_ < static_cast<int>(scans_[static_cast<size_t>(tab)].size())) {
            view_idx_[static_cast<size_t>(tab)] = res_sel_;
            res_sel_ = 0;
            rebuild_body();
        }
    } else {
        ResultRow row;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            const auto& sv = scans_[static_cast<size_t>(tab)];
            const int vi = view_idx_[static_cast<size_t>(tab)];
            if (vi >= 0 && vi < static_cast<int>(sv.size()) &&
                res_sel_ < static_cast<int>(sv[static_cast<size_t>(vi)].size())) {
                row = sv[static_cast<size_t>(vi)][static_cast<size_t>(res_sel_)];
                ok = true;
            }
        }
        if (ok) show_item_detail(row);
    }
}

void NetInstrument::show_text_detail(const std::string& text) {
    ResultRow r;
    r.kind = "msg";
    r.c0 = text;
    r.fields = {{N_("Detail"), text}};
    show_item_detail(r);
}

void NetInstrument::scroll_detail(int dy) {
    if (!detail_list_ || !lv_obj_is_valid(detail_list_)) return;
    lv_obj_scroll_by(detail_list_, 0, dy, LV_ANIM_OFF);
}

void NetInstrument::open_network_actions() {
    if (on_network_actions_) on_network_actions_();
}

void NetInstrument::show_item_detail(const ResultRow& row) {
    detail_mode_ = true;
    detail_row_ = row;
    lv_obj_clean(body_);
    if (body_) lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
    res_list_ = nullptr;
    res_header_ = nullptr;
    res_title_ = nullptr;
    detail_list_ = nullptr;
    detail_actions_ = nullptr;
    res_rows_.clear();
    res_h_inners_.clear();
    const auto tok = tokens();
    const lv_font_t* f = small_font_ ? small_font_ : KVX_FONT(12);

    auto* hdr = lv_label_create(body_);
    lv_obj_set_style_text_font(hdr, f, 0);
    lv_obj_set_style_text_color(hdr, tok.ink, 0);
    lv_obj_set_width(hdr, kHeadW);
    lv_label_set_long_mode(hdr, LV_LABEL_LONG_DOT);
    if (row.kind == "arp" && !row.ip.empty())
        view::set_label_text(hdr, tr("Detail   Up/Dn  P=Ports  N=Actions"));
    else
        view::set_label_text(hdr, tr("Detail   Up/Dn scroll  N=Actions"));

    detail_list_ = lv_obj_create(body_);
    lv_obj_remove_style_all(detail_list_);
    lv_obj_set_width(detail_list_, view::kScreenWidth - ui::px(8));
    lv_obj_set_flex_grow(detail_list_, 1);
    lv_obj_set_style_min_height(detail_list_, ui::px(36), 0);
    lv_obj_set_flex_flow(detail_list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(detail_list_, ui::px(1), 0);
    lv_obj_set_style_pad_bottom(detail_list_, ui::px(4), 0);
    lv_obj_set_scroll_dir(detail_list_, LV_DIR_VER);
    lv_obj_add_flag(detail_list_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(detail_list_, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_style_base_dir(detail_list_, view::language_dir(), 0);

    if (!row.fields.empty()) {
        for (const auto& fpair : row.fields) {
            if (fpair.second.empty()) continue;
            view::make_kv_row(detail_list_, view::detail_label(fpair.first), shown_result(fpair.second).c_str(), f, tok);
        }
    } else {
        view::make_kv_row(detail_list_, tr("Value"),
                          (row.c0 + " " + row.c1 + " " + row.c2 + " " + row.c3).c_str(), f, tok);
    }
    if (row.kind == "arp" && !row.ip.empty()) {
        view::make_kv_row(detail_list_, tr("Hint"), tr("P / Check > Ports scan this IP"), f, tok);
    }

    // Bottom Network Actions affordance (Wi-Fi host provides the menu).
    detail_actions_ = lv_label_create(body_);
    lv_obj_set_style_text_font(detail_actions_, f, 0);
    lv_obj_set_style_text_color(detail_actions_,
                                on_network_actions_ ? tok.accent : tok.ink_dim, 0);
    lv_obj_set_width(detail_actions_, view::kScreenWidth - ui::px(16));
    lv_label_set_long_mode(detail_actions_, LV_LABEL_LONG_DOT);
    view::set_label_text(detail_actions_, on_network_actions_ ? tr("N / Check  >  Network Actions") : "");
}

void NetInstrument::exit_detail_or_up() {
    if (detail_mode_) {
        detail_mode_ = false;
        detail_row_ = {};
        rebuild_body();
        return;
    }
    if ((tab_ == Arp || tab_ == Dhcp || tab_ == Net) && view_idx_[static_cast<size_t>(tab_)] != -1) {
        view_idx_[static_cast<size_t>(tab_)] = -1;  // back to the session list
        res_sel_ = 0;
        rebuild_body();
        return;
    }
    prompt_save_on_exit(ExitDest::Back);
}

bool NetInstrument::has_scans() const {
    for (const auto& v : scans_)
        if (!v.empty()) return true;
    return false;
}

void NetInstrument::request_exit(ExitDest dest) { prompt_save_on_exit(dest); }

void NetInstrument::finish_exit() {
    save_prompt_ = false;
    if (exit_dest_ == ExitDest::Home) view_model_.go_home();
    else view_model_.go_back();
}

void NetInstrument::prompt_save_on_exit(ExitDest dest) {
    exit_dest_ = dest;
    if (!has_scans()) {
        finish_exit();
        return;
    }
    save_prompt_ = true;
    stop_probe();
    lv_obj_clean(body_);
    res_list_ = nullptr;
    res_header_ = nullptr;
    res_rows_.clear();
    const auto tok = tokens();
    auto* l = lv_label_create(body_);
    lv_obj_set_style_text_font(l, font_ ? font_ : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(l, tok.ink, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, view::kScreenWidth - ui::px(16));
    view::set_label_text(l, tr("Save scan results?\n\nEnter = save    Esc = discard"));
    view::set_status_pill(chip_, tr("save?"), view::StatusPillKind::Busy, tok);
}

void NetInstrument::save_sessions() {
    std::ofstream out(tools::data_dir(cfg_.data_slug.c_str()) + "/netscans.txt", std::ios::app);
    if (!out) return;
    std::time_t t = std::time(nullptr);
    char ts[32];
    std::tm tm{};
#if !defined(_WIN32)
    localtime_r(&t, &tm);
#endif
    std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M", &tm);
    for (size_t tab = 0; tab < scans_.size(); ++tab) {
        for (size_t i = 0; i < scans_[tab].size(); ++i) {
            out << "# " << ts << "  " << kTabNames[tab] << " scan " << (i + 1) << "\n";
            for (const auto& row : scans_[tab][i]) {
                out << row.c0 << '\t' << row.c1 << '\t' << row.c2 << '\t' << row.c3;
                for (const auto& f : row.fields) out << '\t' << f.first << '=' << f.second;
                out << "\n";
            }
        }
    }
}

void NetInstrument::open_ports_for_detail() {
    if (detail_row_.ip.empty()) return;
    host_ = detail_row_.ip;
    detail_mode_ = false;
    detail_row_ = {};
    if (select_tab_) select_tab_(Port);
    else set_tab(Port);
}

// ---- keys -------------------------------------------------------------------

bool NetInstrument::handle_key(uint32_t key) {
    // Save-on-exit prompt takes priority.
    if (save_prompt_) {
        if (key == LV_KEY_ENTER) {
            save_sessions();
            finish_exit();
            return true;
        }
        if (key == LV_KEY_ESC) {
            finish_exit();
            return true;
        }
        return true;
    }
    // Item-detail overlay: Esc backs out; Up/Down scroll; P opens Ports; N = Network Actions.
    if (detail_mode_) {
        if (key == LV_KEY_ESC) {
            exit_detail_or_up();
            return true;
        }
        if (key == LV_KEY_UP || ui::cp_arrow(key, 'z')) {
            scroll_detail(18);
            return true;
        }
        if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'c')) {
            scroll_detail(-18);
            return true;
        }
        if (key == 'n' || key == 'N') {
            open_network_actions();
            return true;
        }
        if ((key == 'p' || key == 'P') && detail_row_.kind == "arp" && !detail_row_.ip.empty()) {
            open_ports_for_detail();
            return true;
        }
        if (key == LV_KEY_ENTER) {
            if (detail_row_.kind == "arp" && !detail_row_.ip.empty()) open_ports_for_detail();
            else open_network_actions();
            return true;
        }
        // 5/7 still switch tabs from detail.
        if (key == '5') {
            detail_mode_ = false;
            detail_list_ = nullptr;
            if (move_strip_) move_strip_(-1);
            return true;
        }
        if (key == '7') {
            detail_mode_ = false;
            detail_list_ = nullptr;
            if (move_strip_) move_strip_(1);
            return true;
        }
        return true;
    }
    if (editing_) {
        if (key == LV_KEY_ENTER) {
            commit_edit();
            return true;
        }
        if (key == LV_KEY_ESC) {
            cancel_edit();
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8) {
            if (!edit_buf_.empty()) edit_buf_.pop_back();
        } else if (key >= 32 && key <= 126 && edit_buf_.size() < 63) {
            // Don't type action-bar digits into the host field.
            if (key == '4' || key == '5' || key == '6' || key == '7' || key == '8') return false;
            edit_buf_.push_back(static_cast<char>(key));
        }
        if (input_) lv_label_set_text(input_, (edit_buf_ + "_").c_str());
        return true;
    }

    // PORT edit mode captures the arrows (grid nav) before tab switching.
    if (tab_ == Port && port_edit_) {
        const int total = static_cast<int>(port_cells_.size());
        const int cols = 6;
        if (key == LV_KEY_ESC || key == 'p' || key == 'P') {
            port_edit_ = false;
            build_port();
            return true;
        }
        if (key == LV_KEY_LEFT) { if (port_sel_ > 0) --port_sel_; restyle_ports(); return true; }
        if (key == LV_KEY_RIGHT) { if (port_sel_ < total - 1) ++port_sel_; restyle_ports(); return true; }
        if (key == LV_KEY_UP) { port_sel_ = std::max(0, port_sel_ - cols); restyle_ports(); return true; }
        if (key == LV_KEY_DOWN) { port_sel_ = std::min(total - 1, port_sel_ + cols); restyle_ports(); return true; }
        if (key == LV_KEY_ENTER) { port_edit_selected(); return true; }
        if ((key == 'd' || key == 'D') && port_sel_ < static_cast<int>(ports_.size()) && ports_.size() > 1) {
            ports_.erase(ports_.begin() + port_sel_);
            save_ports();
            build_port();
            return true;
        }
        if (key == '5' || key == '7') {
            // Allow tab strip keys even while editing the port grid.
        } else {
            return true;  // swallow everything else while editing ports
        }
    }

    // 5/7 always move the tab strip (horizontal pan is on Left/Right).
    if (key == '5') {
        if (move_strip_) move_strip_(-1);
        return true;
    }
    if (key == '7') {
        if (move_strip_) move_strip_(1);
        return true;
    }

    if (key == LV_KEY_ESC) {
        exit_detail_or_up();
        return true;
    }
    // Arrows stay inside the tab: pan wide tables, otherwise no-op here.
    if (key == LV_KEY_LEFT || ui::cp_arrow(key, 'z')) {
        if (hscroll_table(-1)) return true;
        return true;
    }
    if (key == LV_KEY_RIGHT || ui::cp_arrow(key, 'c')) {
        if (hscroll_table(1)) return true;
        return true;
    }
    // PING: S pauses/resumes (keeps history), R restarts, C clears.
    if (tab_ == Ping) {
        auto clear_ping = [this]() {
            std::lock_guard<std::mutex> lock(mu_);
            ping_rtts_.clear();
            ping_recv_ = ping_lost_ = 0;
            ping_sum_ = ping_max_ = 0.f;
            ping_min_ = 1e9f;
        };
        if (key == 's' || key == 'S') {
            if (running_) stop_probe();  // pause (keep graph)
            else start_probe();          // resume (append)
            update_chip();
            return true;
        }
        if (key == 'r' || key == 'R') {  // restart from zero
            stop_probe();
            clear_ping();
            start_probe();
            update_chip();
            return true;
        }
        if (key == 'c' || key == 'C') {  // clear the display
            stop_probe();
            clear_ping();
            build_ping();
            update_chip();
            return true;
        }
    }
    // S starts a NEW, independent scan on the other scannable tabs.
    if ((key == 's' || key == 'S') &&
        (tab_ == Arp || tab_ == Dhcp || tab_ == Net || tab_ == Port)) {
        if ((tab_ == Dhcp || tab_ == Arp) && cfg_.link == Link::WifiSta && !iface_ready()) {
            rebuild_body();
        } else if ((tab_ == Dhcp || tab_ == Arp) && !platform::net_helpers_ready())
            ask_caps();
        else
            start_probe();  // creates a fresh session; stops the previous worker first
        update_chip();
        return true;
    }
    if (tab_ == Port && (key == 'p' || key == 'P')) {
        port_edit_ = true;
        port_sel_ = 0;
        build_port();
        return true;
    }
    // PORT normal mode: Up/Down scroll the keys; Enter opens the focused port.
    if (tab_ == Port) {
        const int total = static_cast<int>(ports_.size());
        if (key == LV_KEY_UP) { port_sel_ = std::max(0, port_sel_ - 6); restyle_ports(); return true; }
        if (key == LV_KEY_DOWN) { port_sel_ = std::min(total - 1, port_sel_ + 6); restyle_ports(); return true; }
        if (key == LV_KEY_ENTER && port_sel_ < total) {
            int st = 0;
            { std::lock_guard<std::mutex> lock(mu_); if (port_sel_ < static_cast<int>(port_state_vec_.size())) st = port_state_vec_[static_cast<size_t>(port_sel_)]; }
            ResultRow r;
            r.kind = "msg";
            r.c0 = std::to_string(ports_[static_cast<size_t>(port_sel_)].first);
            r.c1 = ports_[static_cast<size_t>(port_sel_)].second;
            r.c2 = st == 1 ? tr("OPEN") : (st == 2 ? tr("closed") : tr("pending"));
            r.fields = {{N_("Port"), r.c0},
                        {N_("Name"), r.c1},
                        {N_("State"), r.c2},
                        {N_("Target"), host_.empty() ? "-" : host_}};
            show_item_detail(r);
            return true;
        }
    }
    if (tab_ == Vlan) {
        if (key == LV_KEY_UP) { move_result_sel(-1); return true; }
        if (key == LV_KEY_DOWN) { move_result_sel(1); return true; }
        if (key == LV_KEY_ENTER) {
            if (cfg_.link == Link::WifiSta && !iface_ready())
                rebuild_body();
            else if (!platform::net_helpers_ready())
                ask_caps();
            else if (joined_vlan_ >= 0)
                return true;
            else
                do_vlan_join();
            return true;
        }
        if (key == 'x' || key == 'X') {
            do_vlan_leave();
            return true;
        }
        if ((key == 'k' || key == 'K') && !platform::net_helpers_ready()) {
            ask_caps();
            return true;
        }
        return false;  // let 4/6/8 reach the action bar
    }

    if (tab_ == Log && (key == 'e' || key == 'E')) {
        note_mode_ = true;
        begin_edit();
        return true;
    }

    // Result lists (ARP/DHCP/NET) scroll + select with Up/Down.
    if ((tab_ == Arp || tab_ == Dhcp || tab_ == Net) && key == LV_KEY_UP) {
        move_result_sel(-1);
        return true;
    }
    if ((tab_ == Arp || tab_ == Dhcp || tab_ == Net) && key == LV_KEY_DOWN) {
        move_result_sel(1);
        return true;
    }

    const bool probe_tab = tab_ == Ping || tab_ == Port || tab_ == Net;
    if (probe_tab && (key == 'e' || key == 'E')) {
        begin_edit();
        return true;
    }
    if (tab_ == Stat) {
        if (key == LV_KEY_UP || ui::cp_arrow(key, 'z')) {
            if (body_ && lv_obj_is_valid(body_)) lv_obj_scroll_by(body_, 0, ui::px(24), LV_ANIM_OFF);
            return true;
        }
        if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'c')) {
            if (body_ && lv_obj_is_valid(body_)) lv_obj_scroll_by(body_, 0, -ui::px(24), LV_ANIM_OFF);
            return true;
        }
    }

    if (key == LV_KEY_ENTER) {
        if (tab_ == Arp || tab_ == Dhcp || tab_ == Net) {
            activate_result();  // open session / open item
            return true;
        }
        if (tab_ == Stat) {
            refresh_stat();
            return true;
        }
    }
    if ((key == 'k' || key == 'K') && (tab_ == Stat || tab_ == Dhcp || tab_ == Arp) &&
        !platform::net_helpers_ready()) {
        // Reuse the existing net-caps password prompt; on grant it reopens the tool.
        ask_caps();
        return true;
    }
    return false;
}

void NetInstrument::handle_back() {
    if (save_prompt_) {
        finish_exit();
        return;
    }
    if (editing_) {
        cancel_edit();
        return;
    }
    if (tab_ == Port && port_edit_) {
        port_edit_ = false;
        build_port();
        return;
    }
    exit_detail_or_up();
}

void NetInstrument::nav_check() {
    if (detail_mode_) {
        if (detail_row_.kind == "arp" && !detail_row_.ip.empty()) open_ports_for_detail();
        else open_network_actions();
        return;
    }
    if (save_prompt_) {
        save_sessions();
        finish_exit();
        return;
    }
    if (tab_ == Arp || tab_ == Dhcp || tab_ == Net) {
        if (view_idx_[static_cast<size_t>(tab_)] == -1) start_probe();
        else activate_result();
        update_chip();
    } else if (tab_ == Ping || tab_ == Port) {
        start_probe();
        update_chip();
    } else if (tab_ == Stat) {
        refresh_stat();
    }
}

} // namespace screen

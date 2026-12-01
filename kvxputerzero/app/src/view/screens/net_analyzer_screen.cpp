#include "net_analyzer_screen.h"

#include "asset_manager.h"
#include "dns_query.h"
#include "elevate.h"
#include "http_get.h"
#include "instrument.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "net_ping.h"
#include "netdiag.h"
#include "oui_lib.h"
#include "tcp_probe.h"
#include "tool_registry.h"
#include "theme.h"
#include "traceroute.h"
#include "ui_const.h"
#include "user_paths.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>

namespace screen {
namespace {

const char* kTabName[8] = {"STAT", "DHCP", "VLAN", "PING", "NET", "ARP", "PORT", "LOG"};

uint16_t pack565(lv_color_t c) {
    return static_cast<uint16_t>(((c.red & 0xF8) << 8) | ((c.green & 0xFC) << 3) | (c.blue >> 3));
}
void put_px(uint8_t* d, int st, int w, int h, int x, int y, uint16_t c) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    reinterpret_cast<uint16_t*>(d + y * st)[x] = c;
}

}  // namespace

NetAnalyzerScreen::NetAnalyzerScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    iface_ = platform::pick_eth_iface();
    base_iface_ = iface_;
    view_idx_.fill(-1);
    load_ports();
    platform::EthStat s = platform::read_eth_stat(iface_, 0);
    flap_base_ = s.carrier_changes;
    stat_ = platform::read_eth_stat(iface_, flap_base_);
    init();
}

NetAnalyzerScreen::~NetAnalyzerScreen() {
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

void NetAnalyzerScreen::build() {
    auto* root = content();
    const auto tok = tokens();
    make_header(root, "Network Analyzer");

    font_ = assets().load_standard_font(13);
    small_font_ = assets().load_standard_font(11);
    icon_font_ = assets().load_font("Phosphor-Fill.ttf", 14);

    chip_ = view::widgets::make_status_chip(root, "", view::StatusPillKind::Idle, small_font_, tok);

    body_ = lv_obj_create(root);
    lv_obj_remove_style_all(body_);
    lv_obj_set_pos(body_, 4, 20);
    lv_obj_set_size(body_, view::kScreenWidth - 8, view::kContentHeight - 38);
    lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(body_, 2, 0);
    lv_obj_set_scroll_dir(body_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body_, LV_SCROLLBAR_MODE_OFF);

    const int strip_y = view::kContentHeight - 14;
    const int cell_w = view::kScreenWidth / kTabCount;
    for (int i = 0; i < kTabCount; ++i) {
        auto* c = lv_label_create(root);
        lv_obj_set_style_text_font(c, small_font_ ? small_font_ : &lv_font_montserrat_12, 0);
        lv_obj_set_width(c, cell_w);
        lv_obj_set_style_text_align(c, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(c, i * cell_w, strip_y);
        lv_label_set_text(c, kTabName[i]);
        lv_obj_set_style_text_color(c, i == tab_ ? tok.accent : tok.ink_dim, 0);
        tab_cells_[i] = c;
    }
    tab_underline_ = lv_obj_create(root);
    lv_obj_remove_style_all(tab_underline_);
    lv_obj_set_size(tab_underline_, cell_w - 10, 2);
    lv_obj_set_style_bg_color(tab_underline_, tok.accent, 0);
    lv_obj_set_style_bg_opa(tab_underline_, LV_OPA_COVER, 0);
    lv_obj_set_pos(tab_underline_, tab_ * cell_w + 5, view::kContentHeight - 2);

    rebuild_body();
    if (tab_ == Stat && platform::net_helpers_ready() && stat_.present) {
        std::string e;
        neighbor_.start(iface_, e);
    }
    timer_ = lv_timer_create(timer_cb, 150, this);
}

void NetAnalyzerScreen::timer_cb(lv_timer_t* t) {
    auto* self = static_cast<NetAnalyzerScreen*>(lv_timer_get_user_data(t));
    if (self) self->on_timer();
}

void NetAnalyzerScreen::on_timer() {
    if (++tick_ % 14 == 0) refresh_stat();  // ~2s STAT refresh
    // Auto-log each newly seen (switch, port).
    const platform::NeighborInfo nb = neighbor_.snapshot();
    if (nb.valid && !nb.sw.empty()) {
        const std::string key = nb.sw + "|" + nb.port;
        if (key != last_logged_key_) {
            last_logged_key_ = key;
            append_log_row("");
        }
    }
    flush_probe();
    update_chip();
}

void NetAnalyzerScreen::refresh_stat() {
    stat_ = platform::read_eth_stat(iface_, flap_base_);
    update_chip();
    if (tab_ == Stat && !editing_) build_stat();
}

void NetAnalyzerScreen::update_chip() {
    if (!chip_) return;
    const auto tok = tokens();
    if (joined_vlan_ >= 0) {
        view::set_status_pill(chip_, ("V" + std::to_string(joined_vlan_)).c_str(),
                              view::StatusPillKind::Ok, tok);
    } else if (running_)
        view::set_status_pill(chip_, "scan", view::StatusPillKind::Busy, tok);
    else if (!stat_.present)
        view::set_status_pill(chip_, "no link", view::StatusPillKind::Error, tok);
    else if (stat_.carrier)
        view::set_status_pill(chip_, "up", view::StatusPillKind::Ok, tok);
    else
        view::set_status_pill(chip_, "down", view::StatusPillKind::Missing, tok);
}

void NetAnalyzerScreen::set_tab(int tab) {
    stop_probe();
    if (editing_) cancel_edit();
    tab_ = (tab + kTabCount) % kTabCount;
    const auto tok = tokens();
    const int cell_w = view::kScreenWidth / kTabCount;
    for (int i = 0; i < kTabCount; ++i)
        lv_obj_set_style_text_color(tab_cells_[i], i == tab_ ? tok.accent : tok.ink_dim, 0);
    if (tab_underline_) lv_obj_set_x(tab_underline_, tab_ * cell_w + 5);
    if ((tab_ == Ping || tab_ == Port || tab_ == Net) && host_.empty())
        host_ = stat_.gateway.empty() ? "" : stat_.gateway;
    // The passive listeners keep running once started, so their captured data
    // stays live when the user leaves and returns to the tab (they are only
    // stopped in the destructor).
    if (tab_ == Stat && platform::net_helpers_ready() && stat_.present && !neighbor_.running()) {
        std::string e;
        neighbor_.start(iface_, e);
    }
    if (tab_ == Vlan) start_vlan_watch();
    if (tab_ != Port) port_edit_ = false;
    rebuild_body();
}

void NetAnalyzerScreen::rebuild_body() {
    ping_canvas_ = nullptr;
    ping_stats_ = nullptr;
    res_list_ = nullptr;
    res_rows_.clear();
    res_last_.clear();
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
        char b[96];
        std::snprintf(b, sizeof(b), "%s\n\nComing in a later phase.", kTabName[tab_]);
        build_placeholder(b);
        break;
    }
    }
}

void NetAnalyzerScreen::build_placeholder(const char* text) {
    lv_obj_clean(body_);
    const auto tok = tokens();
    auto* l = lv_label_create(body_);
    lv_obj_set_style_text_font(l, font_ ? font_ : &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, tok.ink_dim, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, view::kScreenWidth - 16);
    lv_label_set_text(l, text);
}

void NetAnalyzerScreen::build_stat() {
    lv_obj_clean(body_);
    const auto tok = tokens();
    const lv_font_t* f = font_ ? font_ : &lv_font_montserrat_14;

    if (!stat_.present) {
        auto* l = lv_label_create(body_);
        lv_obj_set_style_text_font(l, f, 0);
        lv_obj_set_style_text_color(l, tok.ink, 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(l, view::kScreenWidth - 16);
        lv_label_set_text(l, "No wired interface.\nAttach the USB Ethernet adapter.");
        return;
    }

    // Compact local info (3 lines) so the switch card + alerts stay on screen.
    const lv_font_t* sf = small_font_ ? small_font_ : f;
    auto add_line = [&](const char* text, lv_color_t color) {
        auto* l = lv_label_create(body_);
        lv_obj_set_style_text_font(l, sf, 0);
        lv_obj_set_style_text_color(l, color, 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_width(l, view::kScreenWidth - 16);
        lv_label_set_text(l, text);
    };

    char v[120];
    if (stat_.carrier) {
        if (stat_.speed_mbps > 0)
            std::snprintf(v, sizeof(v), "%s  up  %d Mb %s", stat_.iface.c_str(), stat_.speed_mbps,
                          stat_.duplex.empty() ? "?" : stat_.duplex.c_str());
        else
            std::snprintf(v, sizeof(v), "%s  up", stat_.iface.c_str());
    } else {
        std::snprintf(v, sizeof(v), "%s  down (no carrier)", stat_.iface.c_str());
    }
    auto* link = lv_label_create(body_);
    lv_obj_set_style_text_font(link, f, 0);
    lv_obj_set_style_text_color(link, stat_.carrier ? tok.ink : tok.ink_dim, 0);
    lv_label_set_long_mode(link, LV_LABEL_LONG_DOT);
    lv_obj_set_width(link, view::kScreenWidth - 16);
    lv_label_set_text(link, v);

    const std::string ip = stat_.ipv4.empty()
                               ? "-"
                               : (stat_.prefix >= 0 ? stat_.ipv4 + "/" + std::to_string(stat_.prefix)
                                                    : stat_.ipv4);
    std::snprintf(v, sizeof(v), "IP %s   GW %s", ip.c_str(),
                  stat_.gateway.empty() ? "-" : stat_.gateway.c_str());
    add_line(v, tok.ink);
    std::snprintf(v, sizeof(v), "DNS %s   flaps %ld", stat_.dns.empty() ? "-" : stat_.dns.c_str(),
                  stat_.flaps);
    add_line(v, tok.ink);
    const lv_color_t red = lv_color_hex(0xE04030);
    const lv_color_t amber = lv_color_hex(0xF0A020);

    if (!platform::net_helpers_ready()) {
        add_line("Switch: press K to enable neighbor (needs root)", tok.ink_dim);
        return;
    }
    const platform::NeighborInfo nb = neighbor_.snapshot();
    if (!nb.valid) {
        add_line(neighbor_.running() ? "Switch: listening for LLDP/CDP..."
                                     : "Switch: listener idle",
                 tok.ink_dim);
        return;
    }

    add_line("- Switch -", tok.accent);
    char b[96];
    std::snprintf(b, sizeof(b), "%s  %s", nb.sw.empty() ? "?" : nb.sw.c_str(), nb.port.c_str());
    add_line(b, tok.ink);
    if (nb.nvlan >= 0 || nb.vvlan >= 0) {
        std::snprintf(b, sizeof(b), "VLAN %d%s", nb.nvlan,
                      nb.vvlan >= 0 ? ("  voice " + std::to_string(nb.vvlan)).c_str() : "");
        add_line(b, tok.ink);
    }
    if (!nb.poe.empty()) add_line(nb.poe.c_str(), tok.ink);
    if (!nb.mgmt.empty()) {
        std::snprintf(b, sizeof(b), "mgmt %s", nb.mgmt.c_str());
        add_line(b, tok.ink);
    }
    if (nb.sspeed > 0) {
        std::snprintf(b, sizeof(b), "switch %d Mb %s", nb.sspeed, nb.sduplex.c_str());
        add_line(b, tok.ink);
    }

    // Alerts.
    if (nb.sspeed > 0 && stat_.speed_mbps > 0 && nb.sspeed != stat_.speed_mbps)
        add_line("! speed mismatch", red);
    if (!nb.sduplex.empty() && !stat_.duplex.empty() && nb.sduplex != stat_.duplex)
        add_line("! duplex mismatch", red);
    if (stat_.duplex == "half" || nb.sduplex == "half") add_line("! half duplex", red);
    if (stat_.speed_mbps == 10) add_line("! 10M link", amber);
    if (stat_.flaps > 0) add_line("! link flapping", amber);
    if (nb.eap == "request-identity") {
        if (stat_.ipv4.empty()) add_line("! 802.1X: needs login, no DHCP until then", red);
        else add_line("? 802.1X: in via MAB / guest VLAN?", amber);
    } else if (nb.eap == "failure") {
        add_line("! 802.1X authentication failed", red);
    } else if (!nb.eap.empty()) {
        std::snprintf(b, sizeof(b), "802.1X: %s", nb.eap.c_str());
        add_line(b, tok.ink_dim);
    }
}

void NetAnalyzerScreen::build_ping() {
    lv_obj_clean(body_);
    const auto tok = tokens();
    const lv_font_t* f = small_font_ ? small_font_ : &lv_font_montserrat_12;

    auto* tgt = lv_label_create(body_);
    lv_obj_set_style_text_font(tgt, f, 0);
    lv_obj_set_style_text_color(tgt, tok.accent, 0);
    lv_label_set_long_mode(tgt, LV_LABEL_LONG_DOT);
    lv_obj_set_width(tgt, view::kScreenWidth - 16);
    char t[80];
    std::snprintf(t, sizeof(t), "%s  e edit  S run/stop  R restart  C clear", host_.empty() ? "-" : host_.c_str());
    lv_label_set_text(tgt, t);

    ping_w_ = view::kScreenWidth - 16;
    ping_h_ = 54;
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
        lv_obj_set_style_border_width(ping_canvas_, 1, 0);
        lv_obj_set_style_border_color(ping_canvas_, tok.rule, 0);
        lv_obj_remove_flag(ping_canvas_, LV_OBJ_FLAG_SCROLLABLE);
    }

    ping_stats_ = lv_label_create(body_);
    lv_obj_set_style_text_font(ping_stats_, f, 0);
    lv_obj_set_style_text_color(ping_stats_, tok.ink, 0);
    lv_obj_set_width(ping_stats_, view::kScreenWidth - 16);
    lv_label_set_text(ping_stats_, "recv 0  loss 0%  avg - min - max -");
    flush_probe();
}

void NetAnalyzerScreen::load_ports() {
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

void NetAnalyzerScreen::save_ports() {
    std::ofstream out(tools::config_file("netports.txt"), std::ios::trunc);
    for (const auto& p : ports_) out << p.first << " " << p.second << "\n";
}

void NetAnalyzerScreen::build_port() {
    lv_obj_clean(body_);
    port_cells_.clear();
    const auto tok = tokens();
    const lv_font_t* small = small_font_ ? small_font_ : &lv_font_montserrat_12;
    const lv_font_t* big = font_ ? font_ : &lv_font_montserrat_14;

    auto* tgt = lv_label_create(body_);
    lv_obj_set_style_text_font(tgt, small, 0);
    lv_obj_set_style_text_color(tgt, tok.accent, 0);
    lv_label_set_long_mode(tgt, LV_LABEL_LONG_DOT);
    lv_obj_set_width(tgt, view::kScreenWidth - 16);
    char t[96];
    if (port_edit_)
        std::snprintf(t, sizeof(t), "Edit ports: Enter edit  D del  P done");
    else
        std::snprintf(t, sizeof(t), "%s   S scan  Enter open  P ports", host_.empty() ? "-" : host_.c_str());
    lv_label_set_text(tgt, t);

    auto* grid = lv_obj_create(body_);
    lv_obj_remove_style_all(grid);
    lv_obj_set_width(grid, view::kScreenWidth - 10);
    lv_obj_set_height(grid, view::kContentHeight - 56);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(grid, 3, 0);
    lv_obj_set_style_pad_column(grid, 3, 0);
    lv_obj_set_scroll_dir(grid, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(grid, LV_SCROLLBAR_MODE_OFF);

    const int total = static_cast<int>(ports_.size()) + (port_edit_ ? 1 : 0);  // +1 = "+" tile
    for (int i = 0; i < total; ++i) {
        const bool plus = i >= static_cast<int>(ports_.size());
        auto* key = lv_obj_create(grid);
        lv_obj_remove_style_all(key);
        lv_obj_set_size(key, 48, 30);
        lv_obj_set_style_radius(key, 4, 0);
        lv_obj_set_style_bg_opa(key, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(key, tok.surface, 0);
        lv_obj_set_style_border_width(key, 1, 0);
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
            lv_label_set_text(nm, "add");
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

void NetAnalyzerScreen::restyle_ports() {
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
        lv_obj_set_style_border_width(key, sel ? 2 : 1, 0);
        auto* num = lv_obj_get_child(key, 0);
        auto* nm = lv_obj_get_child(key, 1);
        if (num) lv_obj_set_style_text_color(num, numc, 0);
        if (nm) lv_obj_set_style_text_color(nm, namec, 0);
    }
    if (port_sel_ >= 0 && port_sel_ < static_cast<int>(port_cells_.size()))
        lv_obj_scroll_to_view(port_cells_[static_cast<size_t>(port_sel_)], LV_ANIM_OFF);
}

void NetAnalyzerScreen::port_edit_selected() {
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
    const lv_font_t* f = font_ ? font_ : &lv_font_montserrat_14;
    auto* h = lv_label_create(body_);
    lv_obj_set_style_text_font(h, small_font_ ? small_font_ : f, 0);
    lv_obj_set_style_text_color(h, tok.ink_dim, 0);
    lv_obj_set_width(h, view::kScreenWidth - 16);
    lv_label_set_text(h, "Port:  <number> <name>   (Enter ok, Esc cancel)");
    input_ = lv_label_create(body_);
    lv_obj_set_style_text_font(input_, f, 0);
    lv_obj_set_style_text_color(input_, tok.accent, 0);
    lv_obj_set_width(input_, view::kScreenWidth - 16);
    lv_label_set_text(input_, (edit_buf_ + "_").c_str());
}

void NetAnalyzerScreen::build_net() {
    char t[80];
    std::snprintf(t, sizeof(t), "Target %s   e edit  S run  Enter open", host_.empty() ? "-" : host_.c_str());
    res_sel_ = 0;
    make_result_list(t);
    flush_probe();
}

lv_obj_t* NetAnalyzerScreen::make_result_list(const char* header) {
    lv_obj_clean(body_);
    res_rows_.clear();
    res_last_.clear();
    const auto tok = tokens();
    const lv_font_t* f = small_font_ ? small_font_ : &lv_font_montserrat_12;
    auto* hdr = lv_label_create(body_);
    lv_obj_set_style_text_font(hdr, f, 0);
    lv_obj_set_style_text_color(hdr, tok.accent, 0);
    lv_label_set_long_mode(hdr, LV_LABEL_LONG_DOT);
    lv_obj_set_width(hdr, view::kScreenWidth - 16);
    lv_label_set_text(hdr, header);

    res_list_ = lv_obj_create(body_);
    lv_obj_remove_style_all(res_list_);
    lv_obj_set_width(res_list_, view::kScreenWidth - 8);
    lv_obj_set_height(res_list_, view::kContentHeight - 54);
    lv_obj_set_flex_flow(res_list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(res_list_, 2, 0);
    lv_obj_set_scroll_dir(res_list_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(res_list_, LV_SCROLLBAR_MODE_ACTIVE);
    return res_list_;
}

void NetAnalyzerScreen::set_result_rows(const std::vector<std::string>& rows, const char* icon) {
    if (!res_list_ || !lv_obj_is_valid(res_list_)) return;
    const auto tok = tokens();
    const lv_font_t* f = small_font_ ? small_font_ : &lv_font_montserrat_12;
    if (rows != res_last_) {  // only rebuild when the content actually changes
        lv_obj_clean(res_list_);
        res_rows_.clear();
        for (const auto& r : rows)
            res_rows_.push_back(view::make_list_row(res_list_, r.c_str(), icon, f, icon_font_, tok));
        res_last_ = rows;
    }
    if (res_sel_ >= static_cast<int>(res_rows_.size())) res_sel_ = static_cast<int>(res_rows_.size()) - 1;
    if (res_sel_ < 0) res_sel_ = 0;
    for (size_t i = 0; i < res_rows_.size(); ++i)
        view::apply_row_state(res_rows_[i], static_cast<int>(i) == res_sel_, tok);
    if (!res_rows_.empty() && res_sel_ < static_cast<int>(res_rows_.size()))
        lv_obj_scroll_to_view(res_rows_[static_cast<size_t>(res_sel_)], LV_ANIM_OFF);
}

void NetAnalyzerScreen::move_result_sel(int delta) {
    const int n = static_cast<int>(res_rows_.size());
    if (n <= 0) return;
    res_sel_ = std::max(0, std::min(n - 1, res_sel_ + delta));
    const auto tok = tokens();
    for (int i = 0; i < n; ++i) view::apply_row_state(res_rows_[static_cast<size_t>(i)], i == res_sel_, tok);
    lv_obj_scroll_to_view(res_rows_[static_cast<size_t>(res_sel_)], LV_ANIM_OFF);
}

void NetAnalyzerScreen::build_dhcp() {
    res_sel_ = 0;
    make_result_list(platform::net_helpers_ready() ? "DHCP discover   S scan  Enter open"
                                                   : "DHCP discover   K to enable (needs root)");
    flush_probe();
}

void NetAnalyzerScreen::build_arp() {
    res_sel_ = 0;
    char h[80];
    if (!platform::net_helpers_ready())
        std::snprintf(h, sizeof(h), "ARP sweep   K to enable (needs root)");
    else if (!stat_.ipv4.empty())
        std::snprintf(h, sizeof(h), "ARP %s/24   S scan  Enter open", stat_.ipv4.c_str());
    else
        std::snprintf(h, sizeof(h), "ARP sweep   (no IP on wired port)");
    make_result_list(h);
    flush_probe();
}

void NetAnalyzerScreen::build_vlan() {
    res_sel_ = 0;
    std::string h;
    if (!platform::net_helpers_ready())
        h = "VLAN trunk   K to enable (needs root)";
    else if (joined_vlan_ >= 0)
        h = "Joined V" + std::to_string(joined_vlan_) + "  " + joined_ip_ + "   X = leave";
    else
        h = "VLAN trunk   Up/Dn pick  Enter join";
    make_result_list(h.c_str());
    flush_probe();
}

void NetAnalyzerScreen::start_vlan_watch() {
    if (!platform::net_helpers_ready() || vlan_worker_.joinable()) return;
    vlan_cancel_ = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        // Keep any previously seen VLANs (persist across tab switches).
        if (vlan_map_.empty()) vlan_status_ = "listening on trunk...";
    }
    const std::string iface = base_iface_;
    vlan_worker_ = std::thread([this, iface]() {
        platform::run_netdiag(
            {"vlan-watch", iface},
            [this](const std::string& line) {
                if (line.rfind("ERR", 0) == 0) {
                    std::lock_guard<std::mutex> lock(mu_);
                    vlan_status_ = line;
                    return;
                }
                if (line.rfind("VLAN|", 0) != 0) return;
                int id = -1, frames = 0, hosts = 0;
                char subnet[32] = {0};
                std::sscanf(line.c_str(), "VLAN|id=%d|frames=%d|hosts=%d|subnet=%31s", &id, &frames,
                            &hosts, subnet);
                if (id < 0) return;
                char row[64];
                std::snprintf(row, sizeof(row), "f%d h%d %s", frames, hosts,
                              subnet[0] ? subnet : "?");
                std::lock_guard<std::mutex> lock(mu_);
                vlan_map_[id] = row;
                vlan_status_.clear();
            },
            &vlan_cancel_);
    });
}

void NetAnalyzerScreen::stop_vlan_watch() {
    vlan_cancel_ = true;
    if (vlan_worker_.joinable()) vlan_worker_.join();
}

void NetAnalyzerScreen::do_vlan_join() {
    // Pick the selected VLAN id from the sorted map.
    int id = -1;
    {
        std::lock_guard<std::mutex> lock(mu_);
        int i = 0;
        for (const auto& kv : vlan_map_) {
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
                if (line.rfind("JOINED|", 0) == 0) {
                    std::string sub, ipp;
                    const auto ps = line.find("|sub=");
                    const auto pi = line.find("|ip=");
                    const auto pe = line.find("|server=");
                    if (ps != std::string::npos && pi != std::string::npos)
                        sub = line.substr(ps + 5, pi - (ps + 5));
                    if (pi != std::string::npos)
                        ipp = line.substr(pi + 4, pe == std::string::npos ? std::string::npos : pe - (pi + 4));
                    std::lock_guard<std::mutex> lock(mu_);
                    joined_vlan_ = id;
                    joined_sub_ = sub;
                    joined_ip_ = ipp;
                } else if (line.rfind("ERR", 0) == 0) {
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

void NetAnalyzerScreen::do_vlan_leave() {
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

void NetAnalyzerScreen::append_log_row(const std::string& note) {
    const std::string path = tools::data_dir("net-analyzer") + "/netlog.csv";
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
    if (stat_.carrier) std::snprintf(link, sizeof(link), "%dMb/%s", stat_.speed_mbps, stat_.duplex.c_str());
    else std::snprintf(link, sizeof(link), "down");
    out << ts << "," << q(nb.sw) << "," << q(nb.port) << "," << (nb.nvlan >= 0 ? std::to_string(nb.nvlan) : "")
        << "," << (nb.vvlan >= 0 ? std::to_string(nb.vvlan) : "") << "," << q(nb.mgmt) << "," << q(nb.poe)
        << "," << link << "," << q(stat_.ipv4) << "," << q(stat_.gateway) << "," << stat_.flaps << ","
        << q(nb.eap) << "," << q(note) << "\n";
}

void NetAnalyzerScreen::build_log() {
    lv_obj_clean(body_);
    const auto tok = tokens();
    const lv_font_t* f = small_font_ ? small_font_ : &lv_font_montserrat_12;
    auto* hdr = lv_label_create(body_);
    lv_obj_set_style_text_font(hdr, f, 0);
    lv_obj_set_style_text_color(hdr, tok.accent, 0);
    lv_obj_set_width(hdr, view::kScreenWidth - 16);
    lv_label_set_text(hdr, "Port log   E = add note");

    // Tail of the CSV (last few rows).
    std::vector<std::string> lines;
    {
        std::ifstream in(tools::data_dir("net-analyzer") + "/netlog.csv");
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
    if (body.empty()) body = "No rows yet. A row is logged when a switch+port\nis seen (STAT tab). E adds a labelled note.";
    auto* b = lv_label_create(body_);
    lv_obj_set_style_text_font(b, f, 0);
    lv_obj_set_style_text_color(b, tok.ink, 0);
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(b, view::kScreenWidth - 16);
    lv_label_set_text(b, body.c_str());
}

// ---- host editing -----------------------------------------------------------

void NetAnalyzerScreen::begin_edit() {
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
    const lv_font_t* f = font_ ? font_ : &lv_font_montserrat_14;
    auto* h = lv_label_create(body_);
    lv_obj_set_style_text_font(h, small_font_ ? small_font_ : f, 0);
    lv_obj_set_style_text_color(h, tok.ink_dim, 0);
    lv_obj_set_width(h, view::kScreenWidth - 16);
    lv_label_set_text(h, note_mode_ ? "Log note (<=40 chars)   (Enter ok, Esc cancel)"
                                    : "Target host / IP   (Enter ok, Esc cancel)");
    if (note_mode_) edit_buf_.clear();
    // Plain label editor (the textarea widget does not lay out in this flex body).
    input_ = lv_label_create(body_);
    lv_obj_set_style_text_font(input_, f, 0);
    lv_obj_set_style_text_color(input_, tok.accent, 0);
    lv_label_set_long_mode(input_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(input_, view::kScreenWidth - 16);
    lv_label_set_text(input_, (edit_buf_ + "_").c_str());
}

void NetAnalyzerScreen::commit_edit() {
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

void NetAnalyzerScreen::cancel_edit() {
    editing_ = false;
    note_mode_ = false;
    port_field_edit_ = false;
    input_ = nullptr;
    platform::set_text_entry(false);
    rebuild_body();
}

const char* NetAnalyzerScreen::typing_hint() const {
    return editing_ ? "Type host - Enter ok - Esc cancel" : nullptr;
}

// ---- probe worker -----------------------------------------------------------

void NetAnalyzerScreen::start_probe() {
    if ((tab_ == Ping || tab_ == Port || tab_ == Net) && host_.empty()) {
        begin_edit();
        return;
    }
    if ((tab_ == Dhcp || tab_ == Arp) && !platform::net_helpers_ready()) {
        view_model().open_tool(model::ToolId::NetAnalyzer, "ask_caps");
        return;
    }
    stop_probe();
    cancel_ = false;
    running_ = true;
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
        auto push = [this, tab, scan_idx](const std::string& r) {
            std::lock_guard<std::mutex> lock(mu_);
            auto& sv = scans_[static_cast<size_t>(tab)];
            if (scan_idx >= 0 && scan_idx < static_cast<int>(sv.size())) sv[static_cast<size_t>(scan_idx)].push_back(r);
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
                std::string line = "DNS: " + ans[0].text;
                for (size_t k = 1; k < ans.size() && k < 3; ++k) line += ", " + ans[k].text;
                push(line);
            } else {
                push("DNS: " + (err.empty() ? std::string("no answer") : err));
            }
            const auto http = platform::http_request(
                "GET", "http://connectivitycheck.gstatic.com/generate_204", {}, 5, 4096);
            if (!http.error.empty()) push("Internet: blocked (" + http.error + ")");
            else if (http.status == 204) push("Internet: online");
            else {
                const auto loc = http.headers.find("Location:");
                std::string inet = "Internet: captive portal";
                if (loc != std::string::npos) {
                    const auto eol = http.headers.find('\n', loc);
                    inet += " -> " + http.headers.substr(loc + 9, eol - loc - 9);
                }
                push(inet);
            }
            platform::run_traceroute(host, iface, 20,
                                     [&push](const platform::TraceHop& h) {
                                         char line[80];
                                         if (h.timeout) std::snprintf(line, sizeof(line), "hop %d  *", h.ttl);
                                         else std::snprintf(line, sizeof(line), "hop %d  %s  %.0fms", h.ttl, h.ip.c_str(), h.rtt_ms);
                                         push(line);
                                     },
                                     &cancel_);
        } else if (tab == Dhcp) {
            const bool ok = platform::run_netdiag(
                {"dhcp", iface},
                [&push](const std::string& line) {
                    if (line.rfind("OFFER|", 0) == 0) push(line.substr(6));
                    else if (line.rfind("ROGUE|", 0) == 0) push("! ROGUE: multiple DHCP servers");
                    else if (line.rfind("ERR", 0) == 0) push(line);
                },
                &cancel_);
            if (!ok) push("helper unavailable");
        } else if (tab == Arp) {
            const bool ok = platform::run_netdiag(
                {"arp", iface, cidr},
                [&push](const std::string& line) {
                    if (line.rfind("ERR", 0) == 0) { push(line); return; }
                    if (line.rfind("ARP|", 0) != 0) return;
                    std::string ip, mac;
                    const auto p1 = line.find("ip=");
                    const auto p2 = line.find("|mac=");
                    if (p1 != std::string::npos && p2 != std::string::npos) {
                        ip = line.substr(p1 + 3, p2 - (p1 + 3));
                        mac = line.substr(p2 + 5);
                    }
                    std::string vendor;
                    if (tools::oui::ensure_loaded()) vendor = tools::oui::lookup(mac).vendor;
                    char row[96];
                    std::snprintf(row, sizeof(row), "%-15s %s%s%s", ip.c_str(), mac.c_str(),
                                  vendor.empty() ? "" : "  ", vendor.c_str());
                    push(row);
                },
                &cancel_);
            if (!ok) push("helper unavailable");
        }
        running_ = false;
    });
}

void NetAnalyzerScreen::begin_scan_session() { start_probe(); }

void NetAnalyzerScreen::add_scan_row(int tab, const std::string& row) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!scans_[static_cast<size_t>(tab)].empty())
        scans_[static_cast<size_t>(tab)].back().push_back(row);
}

void NetAnalyzerScreen::stop_probe() {
    cancel_ = true;
    if (worker_.joinable()) worker_.join();
    running_ = false;
}

void NetAnalyzerScreen::flush_probe() {
    if (editing_ || detail_mode_ || save_prompt_) return;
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
            const int x = 1 + i * bw;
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
            char s[96];
            std::snprintf(s, sizeof(s), "recv %d  loss %d%%  avg %.0f min %.0f max %.0f", recv,
                          tot ? lost * 100 / tot : 0, recv ? sum / recv : 0.f,
                          recv ? mn : 0.f, recv ? mx : 0.f);
            lv_label_set_text(ping_stats_, s);
        }
    } else if (tab_ == Port) {
        if (!port_cells_.empty()) restyle_ports();
    } else if (tab_ == Net || tab_ == Dhcp || tab_ == Arp) {
        const char* icon = view::ICON_CH_ETH;
        const int tab = tab_;
        std::vector<std::string> rows;
        if (view_idx_[static_cast<size_t>(tab)] == -1) {
            // Session list.
            std::lock_guard<std::mutex> lock(mu_);
            const auto& sv = scans_[static_cast<size_t>(tab)];
            for (size_t i = 0; i < sv.size(); ++i) {
                char r[48];
                std::snprintf(r, sizeof(r), "Scan %d   (%d)", static_cast<int>(i + 1),
                              static_cast<int>(sv[i].size()));
                rows.push_back(r);
            }
            if (rows.empty()) rows.push_back("No scans yet - press S to scan");
        } else {
            std::lock_guard<std::mutex> lock(mu_);
            const auto& sv = scans_[static_cast<size_t>(tab)];
            const int vi = view_idx_[static_cast<size_t>(tab)];
            if (vi >= 0 && vi < static_cast<int>(sv.size())) rows = sv[static_cast<size_t>(vi)];
            if (rows.empty()) rows.push_back(running_ ? "scanning..." : "no results");
        }
        set_result_rows(rows, icon);
    } else if (tab_ == Vlan) {
        std::vector<std::string> rows;
        {
            std::lock_guard<std::mutex> lock(mu_);
            for (const auto& kv : vlan_map_) {
                char line[80];
                std::snprintf(line, sizeof(line), "VLAN %d   %s", kv.first, kv.second.c_str());
                rows.push_back(line);
            }
            if (rows.empty()) rows.push_back(vlan_status_.empty() ? "no tagged VLANs seen" : vlan_status_);
        }
        set_result_rows(rows, view::ICON_CH_LORA);
    }
}

void NetAnalyzerScreen::activate_result() {
    const int tab = tab_;
    if (!(tab == Arp || tab == Dhcp || tab == Net)) return;
    if (view_idx_[static_cast<size_t>(tab)] == -1) {
        // Open the selected scan session.
        if (res_sel_ < static_cast<int>(scans_[static_cast<size_t>(tab)].size())) {
            view_idx_[static_cast<size_t>(tab)] = res_sel_;
            res_sel_ = 0;
            rebuild_body();
        }
    } else {
        // Open the selected result item's detail.
        std::string text;
        {
            std::lock_guard<std::mutex> lock(mu_);
            const auto& sv = scans_[static_cast<size_t>(tab)];
            const int vi = view_idx_[static_cast<size_t>(tab)];
            if (vi >= 0 && vi < static_cast<int>(sv.size()) &&
                res_sel_ < static_cast<int>(sv[static_cast<size_t>(vi)].size()))
                text = sv[static_cast<size_t>(vi)][static_cast<size_t>(res_sel_)];
        }
        if (!text.empty()) show_item_detail(text);
    }
}

void NetAnalyzerScreen::show_item_detail(const std::string& text) {
    detail_mode_ = true;
    lv_obj_clean(body_);
    res_list_ = nullptr;
    res_rows_.clear();
    const auto tok = tokens();
    auto* hdr = lv_label_create(body_);
    lv_obj_set_style_text_font(hdr, small_font_ ? small_font_ : &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(hdr, tok.accent, 0);
    lv_label_set_text(hdr, "Detail   (Esc back)");
    auto* l = lv_label_create(body_);
    lv_obj_set_style_text_font(l, font_ ? font_ : &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, tok.ink, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, view::kScreenWidth - 16);
    // Expand pipe/space-packed rows onto their own lines for readability.
    std::string pretty = text;
    for (char& c : pretty)
        if (c == '|') c = '\n';
    lv_label_set_text(l, pretty.c_str());
}

void NetAnalyzerScreen::exit_detail_or_up() {
    if (detail_mode_) {
        detail_mode_ = false;
        rebuild_body();
        return;
    }
    if ((tab_ == Arp || tab_ == Dhcp || tab_ == Net) && view_idx_[static_cast<size_t>(tab_)] != -1) {
        view_idx_[static_cast<size_t>(tab_)] = -1;  // back to the session list
        res_sel_ = 0;
        rebuild_body();
        return;
    }
    prompt_save_on_exit();
}

void NetAnalyzerScreen::prompt_save_on_exit() {
    bool any = false;
    for (const auto& v : scans_)
        if (!v.empty()) any = true;
    if (!any) {
        view_model().go_back();
        return;
    }
    save_prompt_ = true;
    stop_probe();
    lv_obj_clean(body_);
    res_list_ = nullptr;
    res_rows_.clear();
    const auto tok = tokens();
    auto* l = lv_label_create(body_);
    lv_obj_set_style_text_font(l, font_ ? font_ : &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, tok.ink, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, view::kScreenWidth - 16);
    lv_label_set_text(l, "Save scan results?\n\nEnter = save    Esc = discard");
    view::set_status_pill(chip_, "save?", view::StatusPillKind::Busy, tok);
}

void NetAnalyzerScreen::save_sessions() {
    std::ofstream out(tools::data_dir("net-analyzer") + "/netscans.txt", std::ios::app);
    if (!out) return;
    std::time_t t = std::time(nullptr);
    char ts[32];
    std::tm tm{};
#if !defined(_WIN32)
    localtime_r(&t, &tm);
#endif
    std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M", &tm);
    static const char* kName[kTabCount] = {"STAT", "DHCP", "VLAN", "PING", "NET", "ARP", "PORT", "LOG"};
    for (size_t tab = 0; tab < scans_.size(); ++tab) {
        for (size_t i = 0; i < scans_[tab].size(); ++i) {
            out << "# " << ts << "  " << kName[tab] << " scan " << (i + 1) << "\n";
            for (const auto& row : scans_[tab][i]) out << row << "\n";
        }
    }
}

// ---- keys -------------------------------------------------------------------

bool NetAnalyzerScreen::handle_key(uint32_t key) {
    // Save-on-exit prompt takes priority.
    if (save_prompt_) {
        if (key == LV_KEY_ENTER) {
            save_sessions();
            view_model().go_back();
            return true;
        }
        if (key == LV_KEY_ESC) {
            view_model().go_back();
            return true;
        }
        return true;
    }
    // Item-detail overlay: Esc backs out.
    if (detail_mode_) {
        if (key == LV_KEY_ESC) exit_detail_or_up();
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
        return true;  // swallow everything else while editing ports
    }

    if (key == LV_KEY_ESC) {
        exit_detail_or_up();
        return true;
    }
    if (key == LV_KEY_LEFT) {
        set_tab(tab_ - 1);
        return true;
    }
    if (key == LV_KEY_RIGHT) {
        set_tab(tab_ + 1);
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
        if ((tab_ == Dhcp || tab_ == Arp) && !platform::net_helpers_ready())
            view_model().open_tool(model::ToolId::NetAnalyzer, "ask_caps");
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
            char d[80];
            std::snprintf(d, sizeof(d), "port %d  %s|%s", ports_[static_cast<size_t>(port_sel_)].first,
                          ports_[static_cast<size_t>(port_sel_)].second.c_str(),
                          st == 1 ? "OPEN" : (st == 2 ? "closed" : "not scanned"));
            show_item_detail(d);
            return true;
        }
    }
    if (tab_ == Vlan) {
        if (key == LV_KEY_UP) { move_result_sel(-1); return true; }
        if (key == LV_KEY_DOWN) { move_result_sel(1); return true; }
        if (key == LV_KEY_ENTER) {
            if (!platform::net_helpers_ready())
                view_model().open_tool(model::ToolId::NetAnalyzer, "ask_caps");
            else if (joined_vlan_ < 0)
                do_vlan_join();
            return true;
        }
        if (key == 'x' || key == 'X') {
            do_vlan_leave();
            return true;
        }
        if ((key == 'k' || key == 'K') && !platform::net_helpers_ready()) {
            view_model().open_tool(model::ToolId::NetAnalyzer, "ask_caps");
            return true;
        }
        return KvxScreen::handle_key(key);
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
        view_model().open_tool(model::ToolId::NetAnalyzer, "ask_caps");
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> NetAnalyzerScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_ARROW_LEFT, [this]() { set_tab(tab_ - 1); }},
        {view::ICON_CHECK,  // scan (S) / open-item context
         [this]() {
             if (tab_ == Arp || tab_ == Dhcp || tab_ == Net) {
                 if (view_idx_[static_cast<size_t>(tab_)] == -1) start_probe();  // session list -> scan
                 else activate_result();                                        // open item
                 update_chip();
             } else if (tab_ == Ping || tab_ == Port) {
                 start_probe();
                 update_chip();
             } else if (tab_ == Stat) {
                 refresh_stat();
             }
         }},
        {view::ICON_ARROW_RIGHT, [this]() { set_tab(tab_ + 1); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen

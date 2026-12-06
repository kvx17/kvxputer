#pragma once

#include "base_viewmodel.h"
#include "eth_stat.h"
#include "kvx_style.h"
#include "neighbor.h"
#include "tool_registry.h"

#include "lvgl.h"

#include <array>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace app {
class AssetManager;
}

namespace screen {

// Shared Network Analyzer tab bodies (STAT/DHCP/VLAN/PING/NET/ARP/PORT/LOG).
// Hosted by NetAnalyzerScreen (wired) and WifiAnalyzerScreen (associated STA).
class NetInstrument {
public:
    enum class Link { Wired, WifiSta };
    enum Tab { Stat = 0, Dhcp, Vlan, Ping, Net, Arp, Port, Log };
    static constexpr int kTabCount = 8;
    static const char* const kTabNames[kTabCount];

    enum class ExitDest { Back, Home };

    // One wardrive-style result row (ARP/DHCP/NET/VLAN item rows).
    struct ResultRow {
        std::string c0, c1, c2, c3;  // table columns
        std::string kind;            // arp | dhcp | net | vlan | msg
        std::string ip;              // for Ports jump (ARP)
        std::string mac;
        int confidence{-1};          // OUI confidence %, or -1 if N/A
        std::vector<std::pair<std::string, std::string>> fields;

        bool operator==(const ResultRow& o) const {
            return c0 == o.c0 && c1 == o.c1 && c2 == o.c2 && c3 == o.c3 && kind == o.kind &&
                   ip == o.ip && mac == o.mac && confidence == o.confidence && fields == o.fields;
        }
        bool operator!=(const ResultRow& o) const { return !(*this == o); }
    };

    struct Config {
        Link link{Link::Wired};
        model::ToolId caps_tool{model::ToolId::NetAnalyzer};
        std::string data_slug{"net-analyzer"};
    };

    NetInstrument(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, Config cfg,
                  std::function<void(int delta)> move_strip,
                  std::function<void(Tab tab)> select_tab = {},
                  std::function<void(bool busy)> on_scan_busy = {},
                  std::function<void()> on_network_actions = {});
    ~NetInstrument();

    NetInstrument(const NetInstrument&) = delete;
    NetInstrument& operator=(const NetInstrument&) = delete;

    void attach(lv_obj_t* body, lv_obj_t* chip, const lv_font_t* font, const lv_font_t* small_font,
                const lv_font_t* icon_font);

    void start();
    void set_tab(Tab tab);
    Tab tab() const { return tab_; }
    void stop_active();
    void set_host(std::string host) { host_ = std::move(host); }
    const std::string& host() const { return host_; }

    bool handle_key(uint32_t key);
    const char* typing_hint() const;
    bool save_prompt_active() const { return save_prompt_; }
    bool detail_mode() const { return detail_mode_; }
    bool has_scans() const;
    bool running() const { return running_; }
    // True when a result table is showing and columns overflow (5/7 pan columns).
    bool table_can_hscroll() const;
    bool hscroll_table(int dir);  // dir < 0 left, > 0 right; returns true if moved

    void handle_back();
    void nav_check();
    // 8 / Home: prompt to save scans, then go_back or go_home.
    void request_exit(ExitDest dest);

private:
    static void timer_cb(lv_timer_t* t);
    void on_timer();
    void rebuild_body();
    void build_stat();
    void build_ping();
    void build_port();
    void build_net();
    void build_dhcp();
    void build_arp();
    void build_vlan();
    void build_log();

    // Wardrive-style result table (default for ARP/DHCP/NET/VLAN).
    // Column widths are doubled vs the old 320px layout; c0 is frozen, c1–c3 pan with 5/7.
    void make_result_table(const char* header, const char* h0, const char* h1, const char* h2,
                           const char* h3, int w0 = 176, int w1 = 192, int w2 = 140, int w3 = 80);
    void set_table_rows(const std::vector<ResultRow>& rows);
    void move_result_sel(int delta);
    lv_obj_t* make_table_row(lv_obj_t* parent, bool header);
    void apply_hscroll();
    void scroll_detail(int dy);
    void build_needs_assoc(const char* feature);
    void open_network_actions();

    void add_scan_row(int tab, ResultRow row);
    void begin_scan_session();
    void activate_result();
    void show_item_detail(const ResultRow& row);
    void show_text_detail(const std::string& text);
    void exit_detail_or_up();
    void prompt_save_on_exit(ExitDest dest);
    void finish_exit();
    void save_sessions();
    void append_log_row(const std::string& note);
    void build_placeholder(const char* text);
    void start_vlan_watch();
    void stop_vlan_watch();
    void do_vlan_join();
    void do_vlan_leave();
    void refresh_stat();
    void update_chip();
    void resolve_iface();
    bool iface_ready() const;
    void ask_caps();
    void open_ports_for_detail();
    static int oui_confidence(int bit_length, bool found);

    void begin_edit();
    void commit_edit();
    void cancel_edit();

    void start_probe();
    void stop_probe();
    void flush_probe();

    void load_ports();
    void save_ports();
    void restyle_ports();
    void port_edit_selected();

    view::KvxTokens tokens() const;

    viewmodel::BaseViewModel& view_model_;
    app::AssetManager& assets_;
    Config cfg_;
    std::function<void(int delta)> move_strip_;
    std::function<void(Tab)> select_tab_;
    std::function<void(bool busy)> on_scan_busy_;
    std::function<void()> on_network_actions_;

    Tab tab_{Stat};
    std::string iface_;
    long flap_base_{0};
    bool flap_set_{false};
    std::string last_resolved_iface_;
    platform::EthStat stat_;
    platform::NeighborListener neighbor_;
    platform::NeighborInfo cached_neighbor_;  // last good switch card; kept until tool exit
    std::string host_;
    std::string edit_buf_;
    bool editing_{false};
    bool note_mode_{false};
    bool port_field_edit_{false};
    std::string last_logged_key_;
    int tick_{0};

    lv_obj_t* chip_{nullptr};
    lv_obj_t* body_{nullptr};
    lv_obj_t* input_{nullptr};

    lv_obj_t* ping_canvas_{nullptr};
    lv_draw_buf_t* ping_draw_{nullptr};
    int ping_stride_{0}, ping_w_{0}, ping_h_{0};
    lv_obj_t* ping_stats_{nullptr};

    std::vector<std::pair<int, std::string>> ports_;
    std::vector<int> port_state_vec_;
    std::vector<lv_obj_t*> port_cells_;
    bool port_edit_{false};
    int port_sel_{0};

    lv_obj_t* res_list_{nullptr};
    lv_obj_t* res_header_{nullptr};
    lv_obj_t* res_title_{nullptr};
    int table_w0_{176}, table_w1_{192}, table_w2_{140}, table_w3_{80};
    int h_scroll_{0};
    int h_scroll_max_{0};
    std::vector<lv_obj_t*> res_rows_;
    std::vector<lv_obj_t*> res_h_inners_;  // scrollable c1–c3 hosts (header + rows)
    std::vector<ResultRow> res_last_;
    int res_sel_{0};
    const lv_font_t* icon_font_{nullptr};

    std::array<std::vector<std::vector<ResultRow>>, kTabCount> scans_;
    std::array<int, kTabCount> view_idx_{};
    bool detail_mode_{false};
    bool save_prompt_{false};
    ExitDest exit_dest_{ExitDest::Back};
    ResultRow detail_row_;
    lv_obj_t* detail_list_{nullptr};
    lv_obj_t* detail_actions_{nullptr};

    struct VlanInfo {
        long frames{0};
        int hosts{0};
        std::string subnet;
    };
    std::map<int, VlanInfo> vlan_info_;

    std::thread worker_;
    std::mutex mu_;
    bool cancel_{false};
    bool running_{false};
    std::vector<float> ping_rtts_;
    int ping_recv_{0}, ping_lost_{0};
    float ping_sum_{0.f}, ping_min_{0.f}, ping_max_{0.f};

    std::thread vlan_worker_;
    bool vlan_cancel_{false};
    std::string vlan_status_;
    std::string base_iface_;
    int joined_vlan_{-1};
    std::string joined_sub_, joined_ip_;

    const lv_font_t* font_{nullptr};
    const lv_font_t* small_font_{nullptr};
    lv_timer_t* timer_{nullptr};
};

} // namespace screen

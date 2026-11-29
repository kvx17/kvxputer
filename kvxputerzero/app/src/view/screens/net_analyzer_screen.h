#pragma once

#include "eth_stat.h"
#include "kvx_screen.h"
#include "neighbor.h"

#include <array>
#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace screen {

// kvxnetwork analyzer: a wired-Ethernet diagnostic instrument ported from
// landevil. Eight tabs (STAT/DHCP/VLAN/PING/NET/ARP/PORT/LOG) selected by a
// bottom tab strip (Left/Right), under the Ethernet channel.
//
// Phase 1: scaffold + STAT (non-privileged sysfs/ip) + LOG CSV location. The
// other tabs are placeholders until their phases land.
class NetAnalyzerScreen final : public KvxScreen {
public:
    NetAnalyzerScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~NetAnalyzerScreen() override;

protected:
    void build() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum Tab { Stat = 0, Dhcp, Vlan, Ping, Net, Arp, Port, Log };
    static constexpr int kTabCount = 8;

    static constexpr int kPortCount = 28;

    static void timer_cb(lv_timer_t* t);
    void on_timer();
    void set_tab(int tab);
    void rebuild_body();
    void build_stat();
    void build_ping();
    void build_port();
    void build_net();
    void build_dhcp();
    void build_arp();
    void build_vlan();
    void build_log();
    // Reusable scrollable/selectable result list (ARP/DHCP/NET/VLAN).
    lv_obj_t* make_result_list(const char* header);
    void set_result_rows(const std::vector<std::string>& rows, const char* icon);
    void move_result_sel(int delta);

    // Scan sessions (ARP/DHCP/NET): each S scan is an independent, persistent
    // "Scan N" with its own rows; the tab shows the session list, Enter opens one.
    void add_scan_row(int tab, const std::string& row);
    void begin_scan_session();
    void activate_result();   // Enter: open session / open item
    void show_item_detail(const std::string& text);
    void exit_detail_or_up(); // Esc inside a result tab
    void prompt_save_on_exit();
    void save_sessions();
    void append_log_row(const std::string& note);
    void build_placeholder(const char* text);
    void start_vlan_watch();
    void stop_vlan_watch();
    void do_vlan_join();
    void do_vlan_leave();
    void refresh_stat();
    void update_chip();

    // Target host editing (PING/PORT/NET).
    void begin_edit();
    void commit_edit();
    void cancel_edit();
    const char* typing_hint() const override;

    // Probe worker (per active tab).
    void start_probe();
    void stop_probe();
    void flush_probe();

    // PORT: editable, keyboard-styled port set (persisted).
    void load_ports();
    void save_ports();
    void restyle_ports();
    void port_edit_selected();

    int tab_{Stat};
    std::string iface_;
    long flap_base_{0};
    platform::EthStat stat_;
    platform::NeighborListener neighbor_;  // STAT passive LLDP/CDP/EAPOL
    std::string host_;        // target for PING/PORT/NET
    std::string edit_buf_;    // in-progress host (or LOG note / port) while editing
    bool editing_{false};
    bool note_mode_{false};   // edit buffer is a LOG note, not a host
    bool port_field_edit_{false};  // edit buffer is a "num name" port entry
    std::string last_logged_key_;  // "switch|port" already auto-logged
    int tick_{0};

    lv_obj_t* chip_{nullptr};
    lv_obj_t* body_{nullptr};
    lv_obj_t* input_{nullptr};  // host editor (shown while editing)
    std::array<lv_obj_t*, kTabCount> tab_cells_{};
    lv_obj_t* tab_underline_{nullptr};

    // PING graph.
    lv_obj_t* ping_canvas_{nullptr};
    lv_draw_buf_t* ping_draw_{nullptr};
    int ping_stride_{0}, ping_w_{0}, ping_h_{0};
    lv_obj_t* ping_stats_{nullptr};

    // PORT: keyboard-styled, editable, persisted port set.
    std::vector<std::pair<int, std::string>> ports_;  // {number, name}
    std::vector<int> port_state_vec_;                 // 0 pending, 1 open, 2 closed (parallel)
    std::vector<lv_obj_t*> port_cells_;               // one tile per port (+ a trailing '+')
    bool port_edit_{false};
    int port_sel_{0};

    // Shared scrollable result list (ARP/DHCP/NET/VLAN).
    lv_obj_t* res_list_{nullptr};
    std::vector<lv_obj_t*> res_rows_;
    std::vector<std::string> res_last_;  // last rendered rows (rebuild on change)
    int res_sel_{0};
    const lv_font_t* icon_font_{nullptr};

    // Per-tab scan sessions (persist until the tool exits).
    std::array<std::vector<std::vector<std::string>>, kTabCount> scans_;
    std::array<int, kTabCount> view_idx_{};  // -1 = session list, else open scan (set in ctor)
    int cur_scan_tab_{-1}, cur_scan_idx_{-1};  // where the running worker appends
    bool detail_mode_{false};
    bool save_prompt_{false};

    // Shared probe state (guarded by mu_).
    std::thread worker_;
    std::mutex mu_;
    bool cancel_{false};  // plain flag: passed to run_ping/run_traceroute as const bool*
    bool running_{false};
    std::vector<float> ping_rtts_;  // rtt ms, <0 = lost
    int ping_recv_{0}, ping_lost_{0};
    float ping_sum_{0.f}, ping_min_{0.f}, ping_max_{0.f};

    // VLAN watch (persistent stream on its own worker) + join/leave state.
    std::thread vlan_worker_;
    bool vlan_cancel_{false};
    std::map<int, std::string> vlan_map_;  // id -> "fN hM subnet"
    std::string vlan_status_;
    std::string base_iface_;               // physical iface; iface_ switches to the sub when joined
    int joined_vlan_{-1};
    std::string joined_sub_, joined_ip_;

    const lv_font_t* font_{nullptr};
    const lv_font_t* small_font_{nullptr};
    lv_timer_t* timer_{nullptr};
};

} // namespace screen

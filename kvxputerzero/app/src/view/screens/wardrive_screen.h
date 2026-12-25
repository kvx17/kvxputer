#pragma once

#include "kvx_screen.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace screen {

// One captured network (or BLE device) shown as a table row.
struct WardriveRow {
    std::string key;
    std::string name;
    std::string mac;         // BSSID / BLE address
    std::string vendor;      // OUI / classifier vendor
    std::string confidence;  // e.g. "72%"
    std::string channel;
    std::string band; // "2.4", "5", "6" — empty hides nothing by itself
    std::string rssi;
    std::string mark;        // device tag (AIRTAG, ROUTER, …) — Device column
    std::string radio;       // "wifi" / "ble" / "" — Method column icon
    std::vector<std::pair<std::string, std::string>> details;
};

// Live wardrive table. The worker keeps scanning; Enter or a row click expands that network.
// Columns size to full cell text (no wrap/ellipsize); Left/Right scroll like library sheets.
class WardriveScreen final : public KvxScreen {
public:
    using RowsFn = std::function<void(std::vector<WardriveRow>)>;
    using StatusFn = std::function<void(const std::string&)>;
    using WorkerFn = std::function<void(std::atomic<bool>& cancel, const RowsFn& set_rows, const StatusFn& set_status)>;
    // Optional letter-key handler. Return true if consumed. Called for printable keys.
    using KeyFn = std::function<bool(uint32_t key)>;
    // Called after the worker joins on leave/home (session summary, etc.).
    using DoneFn = std::function<void()>;

    WardriveScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, std::string title,
                   std::string name_column, WorkerFn worker, KeyFn on_key = {}, DoneFn on_done = {});
    ~WardriveScreen() override;

    void flush_pending();

    // When set, leaving the scan offers to save the captured rows as a CSV under
    // ~/kvxputer/<slug>/scans/. Empty (default) keeps the old straight-to-exit.
    void set_save_slug(std::string slug) { save_slug_ = std::move(slug); }
    // The worker writes its own capture: on exit ask Save / Discard / Keep scanning, and
    // call on_discard (before on_done) when the user discards it.
    void set_discard_prompt(std::function<void()> on_discard) { on_discard_ = std::move(on_discard); }

    // When set, selecting a row (Enter / click) opens the shared context menu built
    // from these actions instead of expanding to the detail panel.
    using RowMenuFn = std::function<std::vector<view::widgets::ContextAction>(const WardriveRow&)>;
    void set_row_menu(RowMenuFn fn) { row_menu_ = std::move(fn); }
    // Hide the channel ("CH") column for scans where it is meaningless (BLE-only).
    void set_show_channel(bool show);
    // Show the band column ("GHz": 2.4 / 5 / 6). Off unless the scan fills row.band.
    void set_show_band(bool show);
    // Hide the RSSI ("dBm") column when signal strength has no meaning.
    void set_show_rssi(bool show);
    // Optional header words for the CH / dBm / Device columns (empty keeps defaults).
    void set_column_headers(std::string channel_header, std::string rssi_header, std::string mark_header);
    // Tab opens this menu when set (Reconnect GPS / satellites). Empty keeps the
    // hold-Tab blank-display behavior.
    using TabMenuFn = std::function<std::vector<view::widgets::ContextAction>()>;
    void set_tab_menu(TabMenuFn fn) { tab_menu_ = std::move(fn); }
    // Expand the current selection to the read-only detail panel.
    void show_details();
    // Dim the display after a short delay (same as the old Tab hold behavior).
    void request_display_blank() { arm_display_blank(); }
    // Full-screen-ish 2-column stats overlay (GPS satellites, etc.). Esc/Enter closes.
    void show_stats_grid(std::string title, std::vector<std::pair<std::string, std::string>> fields);
    void hide_stats_grid();
    bool stats_grid_open() const { return stats_open_; }

protected:
    void build() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class ColId {
        Method,
        Name,
        Mac,
        Rssi,
        Device,
        Channel,
        Band,
        Confidence,
        Vendor,
        Pmf,
        Extra,
    };

    struct ColDef {
        ColId id{ColId::Extra};
        std::string header;
        std::string extra_key; // only for ColId::Extra
    };

    static void on_cell_clicked(lv_event_t* event);
    void refresh_table();
    // Large profile: live detail pane under the table for the selected row.
    void refresh_preview();
    int table_height() const;
    void rebuild_columns();
    void rebuild_col_widths();
    void ensure_col_visible();
    void move_selection(int delta);
    void move_column(int delta);
    void expand_selected();
    void collapse();
    void rebuild_detail();
    void activate_row();
    void leave();
    void go_home();
    void request_exit(bool home);
    void do_exit(bool home);
    void save_csv();
    void stop_worker();
    void rebuild_table_chrome();
    void arm_display_blank();
    void cancel_display_blank();
    void blank_display();
    void wake_display();
    void ensure_stats_overlay();
    static void stats_backdrop_clicked(lv_event_t* event);
    int measure_text_px(const std::string& text) const;
    int col_count() const { return static_cast<int>(col_defs_.size()); }
    int col_width(int col) const;
    std::string cell_text(int col, const WardriveRow* row) const; // row=null → header
    lv_color_t cell_color(int col, const WardriveRow* row, lv_color_t ink) const;
    static void blank_timer_cb(lv_timer_t* timer);
    static bool on_early_key(uint32_t key, const char* key_name, bool long_pressed, void* user_data);
    static void on_key_up(uint32_t key, const char* key_name, void* user_data);

    std::string title_;
    std::string name_column_;
    WorkerFn worker_;
    KeyFn on_key_;
    DoneFn on_done_;
    bool done_fired_{false};

    lv_obj_t* gps_label_{nullptr};    // colored fix / no-fix chip
    lv_obj_t* status_label_{nullptr}; // remaining status text
    lv_obj_t* grid_{nullptr};
    void apply_status_line(const std::string& status);
    lv_obj_t* empty_label_{nullptr};
    lv_obj_t* detail_{nullptr};
    lv_obj_t* preview_{nullptr};
    std::vector<std::string> detail_labels_;
    std::vector<lv_obj_t*> detail_values_;
    lv_timer_t* poll_timer_{nullptr};
    const lv_font_t* font_{nullptr};
    const lv_font_t* icon_font_{nullptr};
    std::string save_slug_;
    std::function<void()> on_discard_;
    RowMenuFn row_menu_;
    TabMenuFn tab_menu_;
    bool show_channel_{true};
    bool show_band_{false};
    bool show_rssi_{true};
    std::string channel_header_;  // empty → "CH"
    std::string rssi_header_;     // empty → "dBm"
    std::string mark_header_;     // empty → "Device"

    std::vector<ColDef> col_defs_;
    std::vector<int> col_widths_;
    int view_col_{0};
    int cursor_col_{0};

    std::atomic<bool> cancel_{false};
    std::thread worker_thread_;
    std::mutex mu_;
    std::string status_;
    std::vector<WardriveRow> pending_rows_;
    bool rows_dirty_{false};
    bool worker_done_{false};

    std::vector<WardriveRow> rows_;
    int selected_{0};
    bool selection_pinned_{false};
    std::string selected_key_;
    bool expanded_{false};
    std::string expanded_key_;

    lv_obj_t* blank_cover_{nullptr};
    lv_timer_t* blank_timer_{nullptr};
    bool display_off_{false};
    int32_t saved_brightness_{70};
    bool saved_brightness_valid_{false};
    uint32_t swallow_long_{0};

    lv_obj_t* stats_backdrop_{nullptr};
    lv_obj_t* stats_panel_{nullptr};
    lv_obj_t* stats_title_{nullptr};
    lv_obj_t* stats_grid_{nullptr};
    bool stats_open_{false};
};

} // namespace screen

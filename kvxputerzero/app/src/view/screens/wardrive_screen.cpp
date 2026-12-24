#include "wardrive_screen.h"

#include "asset_manager.h"
#include "backlight.h"
#include "i18n.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "menu_icons.h"
#include "theme.h"
#include "ui_const.h"
#include "user_paths.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace screen {
namespace {

void poll_cb(lv_timer_t* t) {
    auto* self = static_cast<WardriveScreen*>(lv_timer_get_user_data(t));
    if (self) self->flush_pending();
}

// Large profile: a slightly smaller table font and tighter rows fit about half again as many
// columns and rows; the space below the table becomes a live detail pane.
constexpr int kRowH = ui::kLarge ? 28 : ui::px(16);
constexpr int kTableFont = ui::kLarge ? 10 : 12;
constexpr int kPreviewH = ui::kLarge ? 196 : 0;
constexpr int kHeaderY = ui::px(18);  // detail panel under title bar
constexpr int kStatusY = ui::px(18);  // status line tight under title
constexpr int kListTop = ui::px(30);  // table flush under status (no wasted gap)

std::string lower_copy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool is_reserved_detail_key(const std::string& key) {
    const std::string k = lower_copy(key);
    return k == "ssid" || k == "name" || k == "mac" || k == "bssid" || k == "address" || k == "channel" ||
           k == "ch" || k == "ghz" || k == "rssi" || k == "dbm" || k == "device" || k == "type" || k == "vendor" ||
           k == "confidence" || k == "radio" || k == "method" || k == "pmf";
}

// Colour for a device-type / security badge, so the unified list reads at a
// glance. Returns false for marks with no special colour (use the row's ink).
bool badge_color(const std::string& m, lv_color_t& out) {
    const uint32_t rgb = view::device_mark_color(m.c_str());
    if (!rgb) return false;
    out = lv_color_hex(rgb);
    return true;
}

// Smooth RSSI gradient: red (far/weak, ~-90) -> yellow -> green (near/strong, ~-50),
// so the colour tracks proximity to the device.
bool rssi_color(const std::string& s, lv_color_t& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    long v = std::strtol(s.c_str(), &end, 10);
    if (end == s.c_str()) return false;  // not numeric (e.g. "-")
    if (v < -90) v = -90;
    if (v > -50) v = -50;
    const double t = (v + 90) / 40.0;  // 0 = weak, 1 = strong
    auto lerp = [](int a, int b, double f) { return static_cast<int>(a + (b - a) * f + 0.5); };
    int r, g, b;
    if (t < 0.5) {  // red -> yellow
        const double f = t / 0.5;
        r = lerp(0xFF, 0xF4, f);
        g = lerp(0x5A, 0xD0, f);
        b = lerp(0x5A, 0x3F, f);
    } else {  // yellow -> green
        const double f = (t - 0.5) / 0.5;
        r = lerp(0xF4, 0x3D, f);
        g = lerp(0xD0, 0xDC, f);
        b = lerp(0x3F, 0x84, f);
    }
    out = lv_color_make(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b));
    return true;
}

// Colour a Wi-Fi channel by band (2.4 / 5 / 6 GHz). BLE rows ("-") get no colour.
bool channel_color(const std::string& s, lv_color_t& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const long ch = std::strtol(s.c_str(), &end, 10);
    if (end == s.c_str() || ch <= 0) return false;
    if (ch <= 14) out = lv_color_hex(0xF0B429);        // 2.4 GHz — amber
    else if (ch <= 177) out = lv_color_hex(0x5AC8FA);  // 5 GHz — cyan
    else out = lv_color_hex(0xB388FF);                 // 6 GHz — violet
    return true;
}

} // namespace

WardriveScreen::WardriveScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, std::string title,
                               std::string name_column, WorkerFn worker, KeyFn on_key, DoneFn on_done)
    : KvxScreen(view_model, assets),
      title_(std::move(title)),
      name_column_(std::move(name_column)),
      worker_(std::move(worker)),
      on_key_(std::move(on_key)),
      on_done_(std::move(on_done)) {
    init();
}

WardriveScreen::~WardriveScreen() {
    cancel_display_blank();
    wake_display();
    platform::clear_early_key_listener(on_early_key, this);
    platform::clear_screen_key_release_listener(on_key_up, this);
    if (poll_timer_) {
        lv_timer_delete(poll_timer_);
        poll_timer_ = nullptr;
    }
    stop_worker();
}

void WardriveScreen::set_show_channel(bool show) {
    if (show_channel_ == show) return;
    show_channel_ = show;
    if (grid_) rebuild_table_chrome();
}

void WardriveScreen::set_show_band(bool show) {
    if (show_band_ == show) return;
    show_band_ = show;
    if (grid_) rebuild_table_chrome();
}

void WardriveScreen::set_show_rssi(bool show) {
    if (show_rssi_ == show) return;
    show_rssi_ = show;
    if (grid_) rebuild_table_chrome();
}

void WardriveScreen::set_column_headers(std::string channel_header, std::string rssi_header,
                                        std::string mark_header) {
    channel_header_ = std::move(channel_header);
    rssi_header_ = std::move(rssi_header);
    mark_header_ = std::move(mark_header);
    if (grid_) rebuild_table_chrome();
}

void WardriveScreen::rebuild_table_chrome() {
    rebuild_columns();
    rebuild_col_widths();
    ensure_col_visible();
    refresh_table();
}

int WardriveScreen::measure_text_px(const std::string& text) const {
    const lv_font_t* font = font_ ? font_ : KVX_FONT(12);
    // Method column uses the icon font when present.
    lv_point_t size{};
    lv_text_get_size(&size, text.c_str(), font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return static_cast<int>(size.x);
}

int WardriveScreen::col_width(int col) const {
    if (col >= 0 && col < static_cast<int>(col_widths_.size())) return col_widths_[static_cast<size_t>(col)];
    return ui::px(24);
}

void WardriveScreen::rebuild_columns() {
    col_defs_.clear();
    col_defs_.push_back({ColId::Method, view::ICON_MAGNIFYING_GLASS, {}});
    col_defs_.push_back({ColId::Name, name_column_.empty() ? "SSID" : name_column_, {}});
    col_defs_.push_back({ColId::Mac, "MAC", {}});
    if (show_rssi_) {
        col_defs_.push_back({ColId::Rssi, rssi_header_.empty() ? "dBm" : rssi_header_, {}});
    }
    bool show_pmf = false;
    for (const auto& r : rows_) {
        for (const auto& kv : r.details) {
            if (kv.first == "PMF") {
                show_pmf = true;
                break;
            }
        }
        if (show_pmf) break;
    }
    if (show_pmf) col_defs_.push_back({ColId::Pmf, "PMF", {}});
    col_defs_.push_back({ColId::Device, mark_header_.empty() ? N_("Device") : mark_header_, {}});
    if (show_channel_) {
        col_defs_.push_back({ColId::Channel, channel_header_.empty() ? N_("CH") : channel_header_, {}});
    }
    if (show_band_) col_defs_.push_back({ColId::Band, "GHz", {}});
    col_defs_.push_back({ColId::Confidence, N_("Vendor"), {}});
    col_defs_.push_back({ColId::Vendor, N_("Vendor name"), {}});

    // Extra capture fields (first-seen order), excluding ones already shown.
    std::unordered_set<std::string> seen;
    for (const auto& r : rows_) {
        for (const auto& kv : r.details) {
            if (kv.first.empty() || is_reserved_detail_key(kv.first)) continue;
            if (!seen.insert(kv.first).second) continue;
            col_defs_.push_back({ColId::Extra, kv.first, kv.first});
        }
    }
    if (cursor_col_ >= col_count()) cursor_col_ = std::max(0, col_count() - 1);
    if (view_col_ >= col_count()) view_col_ = 0;
}

void WardriveScreen::rebuild_col_widths() {
    const int n = col_count();
    col_widths_.assign(static_cast<size_t>(n), ui::px(24));
    auto grow = [&](int col, const std::string& text, bool icon_col, int extra) {
        if (col < 0 || col >= n) return;
        int need = ui::px(24);
        if (icon_col) {
            const lv_font_t* font = icon_font_ ? icon_font_ : font_;
            lv_point_t size{};
            lv_text_get_size(&size, text.c_str(), font ? font : KVX_FONT(12), 0, 0, LV_COORD_MAX,
                             LV_TEXT_FLAG_NONE);
            need = std::max(ui::px(18), static_cast<int>(size.x) + ui::px(8));
        } else {
            need = std::max(ui::px(24), measure_text_px(text) + ui::px(8) + extra);
        }
        if (need > col_widths_[static_cast<size_t>(col)]) col_widths_[static_cast<size_t>(col)] = need;
    };
    for (int c = 0; c < n; ++c) {
        grow(c, cell_text(c, nullptr), col_defs_[static_cast<size_t>(c)].id == ColId::Method, 0);
    }
    for (const auto& row : rows_) {
        for (int c = 0; c < n; ++c) {
            const bool device = col_defs_[static_cast<size_t>(c)].id == ColId::Device;
            const int extra =
                device && view::device_mark_icon(row.mark.c_str(), row.vendor.c_str()) ? ui::px(14) : 0;
            grow(c, cell_text(c, &row), col_defs_[static_cast<size_t>(c)].id == ColId::Method, extra);
        }
    }
}

void WardriveScreen::ensure_col_visible() {
    const int n = col_count();
    if (n <= 0) {
        view_col_ = 0;
        cursor_col_ = 0;
        return;
    }
    if (cursor_col_ < 0) cursor_col_ = 0;
    if (cursor_col_ >= n) cursor_col_ = n - 1;
    if (cursor_col_ < view_col_) view_col_ = cursor_col_;
    while (view_col_ < cursor_col_) {
        int span = 0;
        for (int c = view_col_; c <= cursor_col_; ++c) span += col_width(c);
        if (span <= view::kScreenWidth) break;
        ++view_col_;
    }
    if (view_col_ < 0) view_col_ = 0;
}

std::string WardriveScreen::cell_text(int col, const WardriveRow* row) const {
    if (col < 0 || col >= col_count()) return {};
    const ColDef& def = col_defs_[static_cast<size_t>(col)];
    if (!row) return view::detail_label(def.header);
    switch (def.id) {
    case ColId::Method:
        if (row->radio == "wifi") return view::ICON_CH_WIFI;
        if (row->radio == "ble") return view::ICON_CH_BLE;
        return {};
    case ColId::Name: return row->name == "(hidden)" ? tr("(hidden)") : row->name; // i18n-ignore: stored value
    case ColId::Mac: return row->mac;
    case ColId::Rssi: return row->rssi;
    case ColId::Pmf:
        for (const auto& kv : row->details) {
            if (kv.first == "PMF") return view::detail_value(kv.first, kv.second);
        }
        return {};
    case ColId::Device: return row->mark;
    case ColId::Channel: return row->channel;
    case ColId::Band: return row->band;
    case ColId::Confidence: return row->confidence;
    case ColId::Vendor: return row->vendor;
    case ColId::Extra:
        for (const auto& kv : row->details) {
            if (kv.first == def.extra_key) return view::detail_value(kv.first, kv.second);
        }
        return {};
    }
    return {};
}

lv_color_t WardriveScreen::cell_color(int col, const WardriveRow* row, lv_color_t ink) const {
    if (!row || col < 0 || col >= col_count()) return ink;
    const ColDef& def = col_defs_[static_cast<size_t>(col)];
    lv_color_t c;
    switch (def.id) {
    case ColId::Method:
        if (row->radio == "wifi") return lv_color_hex(0x34A853);
        if (row->radio == "ble") return lv_color_hex(0x1E6FFF);
        return ink;
    case ColId::Device:
        return badge_color(row->mark, c) ? c : ink;
    case ColId::Channel:
        return channel_color(row->channel, c) ? c : ink;
    case ColId::Rssi:
        return rssi_color(row->rssi, c) ? c : ink;
    case ColId::Pmf:
        for (const auto& kv : row->details) {
            if (kv.first == "PMF" && kv.second == "none") return lv_color_hex(0xFF1744);
        }
        return ink;
    case ColId::Extra:
        if (def.extra_key == "PMF") {
            for (const auto& kv : row->details) {
                if (kv.first == "PMF" && kv.second == "none") return lv_color_hex(0xFF1744);
            }
        }
        return ink;
    default:
        return ink;
    }
}

void WardriveScreen::build() {
    make_header(content(), title_.c_str());
    const auto tok = tokens();
    font_ = assets().load_standard_font(kTableFont);
    if (!font_) font_ = KVX_FONT(12);
    icon_font_ = assets().load_font("Phosphor-Fill.ttf", kTableFont);

    gps_label_ = lv_label_create(content());
    lv_label_set_text(gps_label_, "");
    lv_obj_set_style_text_font(gps_label_, font_, 0);
    lv_obj_set_style_text_color(gps_label_, tok.ink_dim, 0);
    lv_label_set_long_mode(gps_label_, LV_LABEL_LONG_CLIP);
    lv_obj_align(gps_label_, LV_ALIGN_TOP_LEFT, ui::px(4), kStatusY);

    status_label_ = lv_label_create(content());
    view::set_label_text(status_label_, tr("starting..."));
    lv_obj_set_style_text_color(status_label_, tok.ink_dim, 0);
    lv_obj_set_style_text_font(status_label_, font_, 0);
    lv_label_set_long_mode(status_label_, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(status_label_, view::kScreenWidth - ui::px(8));
    lv_obj_align(status_label_, LV_ALIGN_TOP_LEFT, ui::px(4), kStatusY);

    grid_ = lv_obj_create(content());
    lv_obj_remove_style_all(grid_);
    lv_obj_set_size(grid_, view::kScreenWidth, table_height());
    lv_obj_align(grid_, LV_ALIGN_TOP_LEFT, 0, kListTop);
    lv_obj_clear_flag(grid_, LV_OBJ_FLAG_SCROLLABLE);
    // The last column may poke a few px past the edge; never let that make the page scroll
    // sideways, so horizontal swipes / wheel reach the table (Left/Right = column scroll).
    if (ui::kLarge)
        for (lv_obj_t* o = content(); o; o = lv_obj_get_parent(o)) lv_obj_set_scroll_dir(o, LV_DIR_VER);

    empty_label_ = lv_label_create(content());
    view::set_label_text(empty_label_, tr("Scanning…"));
    lv_obj_set_style_text_font(empty_label_, font_, 0);
    lv_obj_set_style_text_color(empty_label_, tok.ink_dim, 0);
    lv_obj_align(empty_label_, LV_ALIGN_TOP_LEFT, ui::px(8), kListTop + kRowH + ui::px(6));

    detail_ = view::make_panel(content(), kHeaderY, tok);
    lv_obj_set_style_base_dir(detail_, view::language_dir(), 0);
    lv_obj_set_style_pad_top(detail_, ui::px(2), 0);
    lv_obj_set_style_pad_bottom(detail_, ui::px(2), 0);
    lv_obj_set_style_pad_row(detail_, ui::px(1), 0);
    lv_obj_add_flag(detail_, LV_OBJ_FLAG_HIDDEN);

    if constexpr (kPreviewH > 0) {
        preview_ = lv_obj_create(content());
        lv_obj_remove_style_all(preview_);
        lv_obj_set_size(preview_, view::kScreenWidth, kPreviewH);
        lv_obj_align(preview_, LV_ALIGN_BOTTOM_LEFT, 0, 0);
        lv_obj_set_style_bg_color(preview_, tok.surface, 0);
        lv_obj_set_style_bg_opa(preview_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_side(preview_, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_width(preview_, ui::px(1), 0);
        lv_obj_set_style_border_color(preview_, tok.accent, 0);
        lv_obj_set_style_pad_hor(preview_, ui::px(4), 0);
        lv_obj_set_style_pad_ver(preview_, ui::px(3), 0);
        lv_obj_set_style_pad_row(preview_, ui::px(1), 0);
        lv_obj_set_style_pad_column(preview_, ui::px(6), 0);
        lv_obj_set_flex_flow(preview_, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_clear_flag(preview_, LV_OBJ_FLAG_SCROLLABLE);
    }

    blank_cover_ = lv_obj_create(root());
    lv_obj_remove_style_all(blank_cover_);
    lv_obj_set_size(blank_cover_, view::kScreenWidth, view::kScreenHeight);
    lv_obj_set_pos(blank_cover_, 0, 0);
    lv_obj_set_style_bg_color(blank_cover_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(blank_cover_, LV_OPA_COVER, 0);
    lv_obj_add_flag(blank_cover_, LV_OBJ_FLAG_HIDDEN);
    auto* blank_label = lv_label_create(blank_cover_);
    view::set_label_text(blank_label, tr("Display off    any key"));
    lv_obj_set_style_text_font(blank_label, font_, 0);
    lv_obj_set_style_text_color(blank_label, tok.ink_dim, 0);
    lv_obj_align(blank_label, LV_ALIGN_CENTER, 0, 0);

    rebuild_columns();
    rebuild_col_widths();
    refresh_table();
    poll_timer_ = lv_timer_create(poll_cb, 100, this);
    platform::set_early_key_listener(on_early_key, this);
    platform::set_screen_key_release_listener(on_key_up, this);

    cancel_ = false;
    worker_done_ = false;
    worker_thread_ = std::thread([this]() {
        auto set_rows = [this](std::vector<WardriveRow> rows) {
            std::lock_guard<std::mutex> lock(mu_);
            pending_rows_ = std::move(rows);
            rows_dirty_ = true;
        };
        auto set_status = [this](const std::string& s) {
            std::lock_guard<std::mutex> lock(mu_);
            status_ = s;
        };
        if (worker_) worker_(cancel_, set_rows, set_status);
        std::lock_guard<std::mutex> lock(mu_);
        worker_done_ = true;
        if (status_.empty() || status_ == "starting...") status_ = cancel_ ? N_("cancelled") : N_("done");
    });
}

void WardriveScreen::on_cell_clicked(lv_event_t* event) {
    auto* self = static_cast<WardriveScreen*>(lv_event_get_user_data(event));
    auto* box = static_cast<lv_obj_t*>(lv_event_get_current_target(event));
    if (!self || !box || self->expanded_) return;
    const auto packed = reinterpret_cast<intptr_t>(lv_obj_get_user_data(box));
    const int row = static_cast<int>(packed >> 16);
    const int col = static_cast<int>(packed & 0xffff);
    if (row <= 0) {
        // Header click: jump horizontal focus to that column.
        if (col >= 0 && col < self->col_count()) {
            self->cursor_col_ = col;
            self->ensure_col_visible();
            self->refresh_table();
        }
        return;
    }
    const int index = row - 1;
    if (index < 0 || index >= static_cast<int>(self->rows_.size())) return;
    self->selection_pinned_ = true;
    self->selected_ = index;
    self->selected_key_ = self->rows_[static_cast<size_t>(index)].key;
    if (col >= 0 && col < self->col_count()) self->cursor_col_ = col;
    self->activate_row();
}

void WardriveScreen::refresh_table() {
    if (!grid_ || expanded_) return;
    const int count = static_cast<int>(rows_.size());
    if (count == 0) selected_ = 0;
    else if (selected_ < 0) selected_ = 0;
    else if (selected_ >= count) selected_ = count - 1;

    rebuild_columns();
    rebuild_col_widths();
    ensure_col_visible();

    const auto tok = tokens();
    lv_obj_clean(grid_);

    const int grid_h = table_height();
    const int vis_rows = std::max(1, (grid_h - kRowH) / kRowH);
    int start = 0;
    if (count > 0) {
        start = selected_ - vis_rows / 2;
        if (start < 0) start = 0;
        if (start > count - vis_rows) start = std::max(0, count - vis_rows);
    }

    auto add_cell = [&](lv_obj_t* parent, int col, int data_row, int x, int w, bool header) {
        const bool selected =
            !header && data_row == selected_ && col == cursor_col_;
        const bool row_sel = !header && data_row == selected_;
        auto* box = lv_obj_create(parent);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, w, kRowH);
        lv_obj_set_pos(box, x, 0);
        lv_obj_set_style_bg_opa(box, (selected || (row_sel && col == cursor_col_)) ? LV_OPA_COVER
                                  : (row_sel ? LV_OPA_40 : LV_OPA_TRANSP),
                               0);
        lv_obj_set_style_bg_color(box, tok.surface_sel, 0);
        lv_obj_set_style_border_side(box, LV_BORDER_SIDE_FULL, 0);
        lv_obj_set_style_border_width(box, selected ? ui::px(1) : 0, 0);
        lv_obj_set_style_border_color(box, tok.accent, 0);
        lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
        const int paint_row = header ? 0 : (data_row + 1);
        const auto packed = (static_cast<intptr_t>(paint_row) << 16) | (col & 0xffff);
        lv_obj_set_user_data(box, reinterpret_cast<void*>(packed));
        lv_obj_add_event_cb(box, on_cell_clicked, LV_EVENT_CLICKED, this);

        const WardriveRow* row = header ? nullptr : &rows_[static_cast<size_t>(data_row)];
        const std::string text = cell_text(col, row);
        const bool device_col = !header && col_defs_[static_cast<size_t>(col)].id == ColId::Device;
        const char* mark_icon =
            device_col && row ? view::device_mark_icon(row->mark.c_str(), row->vendor.c_str()) : nullptr;
        const lv_color_t ink = header ? tok.ink_dim : (row_sel ? tok.ink : tok.ink_dim);
        const lv_color_t color = header ? tok.ink_dim : cell_color(col, row, ink);
        int text_x = ui::px(2);
        int text_w = std::max(1, w - ui::px(4));
        if (mark_icon && icon_font_) {
            auto* glyph = lv_label_create(box);
            lv_label_set_text(glyph, mark_icon);
            lv_obj_set_style_text_font(glyph, icon_font_, 0);
            lv_obj_set_style_text_color(glyph, color, 0);
            lv_obj_align(glyph, LV_ALIGN_LEFT_MID, ui::px(1), 0);
            text_x = ui::px(16);
            text_w = std::max(1, w - ui::px(18));
        }
        auto* label = lv_label_create(box);
        view::set_label_text(label, text.c_str());
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(label, text_w);
        const bool icon_col = col_defs_[static_cast<size_t>(col)].id == ColId::Method;
        lv_obj_set_style_text_font(label, icon_col && icon_font_ ? icon_font_ : font_, 0);
        lv_obj_set_style_text_color(label, color, 0);
        lv_obj_align(label, LV_ALIGN_LEFT_MID, text_x, 0);
    };

    auto paint_line = [&](lv_obj_t* line, int data_row, bool header) {
        if (ui::kLarge) lv_obj_remove_flag(line, LV_OBJ_FLAG_SCROLLABLE); // the edge cell overflows; swipes scroll columns
        int x = 0;
        for (int col = view_col_; col < col_count(); ++col) {
            const int w = col_width(col);
            if (x >= view::kScreenWidth) break;
            add_cell(line, col, data_row, x, w, header);
            x += w;
        }
    };

    auto* head = lv_obj_create(grid_);
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, view::kScreenWidth, kRowH);
    lv_obj_set_pos(head, 0, 0);
    lv_obj_set_style_border_side(head, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(head, ui::px(1), 0);
    lv_obj_set_style_border_color(head, tok.rule, 0);
    lv_obj_set_style_border_opa(head, LV_OPA_COVER, 0);
    paint_line(head, 0, true);

    for (int r = 0; r < vis_rows; ++r) {
        const int index = start + r;
        if (index >= count) break;
        auto* line = lv_obj_create(grid_);
        lv_obj_remove_style_all(line);
        lv_obj_set_size(line, view::kScreenWidth, kRowH);
        lv_obj_set_pos(line, 0, kRowH + r * kRowH);
        if (index == selected_) {
            lv_obj_set_style_border_side(line, LV_BORDER_SIDE_BOTTOM, 0);
            lv_obj_set_style_border_width(line, ui::px(1), 0);
            lv_obj_set_style_border_color(line, tok.accent, 0);
            lv_obj_set_style_border_opa(line, LV_OPA_COVER, 0);
        }
        paint_line(line, index, false);
    }

    if (empty_label_) {
        if (count == 0) lv_obj_clear_flag(empty_label_, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(empty_label_, LV_OBJ_FLAG_HIDDEN);
    }
    refresh_preview();
}

int WardriveScreen::table_height() const {
    return view::kContentHeight - kListTop - kPreviewH;
}

void WardriveScreen::refresh_preview() {
    if (!preview_) return;
    lv_obj_clean(preview_);
    if (expanded_) {
        lv_obj_add_flag(preview_, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_clear_flag(preview_, LV_OBJ_FLAG_HIDDEN);
    const auto tok = tokens();
    // Two key/value pairs per line: 4 labels and 3 column gaps inside the padded pane.
    const int half = (view::kScreenWidth - ui::px(8) - 3 * ui::px(6)) / 2;

    auto add_label = [&](const std::string& text, lv_color_t color, int width) {
        auto* label = lv_label_create(preview_);
        view::set_label_text(label, text.c_str());
        lv_obj_set_style_text_font(label, font_, 0);
        lv_obj_set_style_text_color(label, color, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_size(label, width, lv_font_get_line_height(font_)); // one line, ellipsized
        return label;
    };

    if (rows_.empty() || selected_ < 0 || selected_ >= static_cast<int>(rows_.size())) {
        add_label(tr("Select a row to see its details here."), tok.ink_dim, LV_PCT(100));
        return;
    }
    const WardriveRow& row = rows_[static_cast<size_t>(selected_)];

    // Header line: name, address and signal of the selected row.
    std::string head = row.name.empty() ? std::string("—") : row.name;
    if (!row.mac.empty()) head += "   " + row.mac;
    if (!row.rssi.empty()) head += "   " + row.rssi + " dBm";
    add_label(head, tok.accent, LV_PCT(100));

    // Key/value pairs in two columns: the row's own fields first, then its details.
    std::vector<std::pair<std::string, std::string>> fields;
    if (!row.vendor.empty()) fields.emplace_back(tr("Vendor"), row.vendor);
    if (!row.mark.empty()) fields.emplace_back(tr("Device"), row.mark);
    if (!row.channel.empty()) fields.emplace_back(tr("Channel"), row.channel);
    if (!row.band.empty()) fields.emplace_back("GHz", row.band);
    std::unordered_set<std::string> seen;
    for (const auto& f : fields) seen.insert(lower_copy(f.first));
    // Already in the header line.
    for (const char* k : {"ssid", "mac", "bssid", "rssi", "name", "address"}) seen.insert(k);
    for (const auto& kv : row.details) {
        if (kv.first.empty()) continue;
        std::string label = view::detail_label(kv.first);
        const std::string key = lower_copy(kv.first);
        const std::string shown = lower_copy(label);
        if (seen.count(key) || seen.count(shown)) continue;
        seen.insert(key);
        seen.insert(shown);
        fields.emplace_back(std::move(label), view::detail_value(kv.first, kv.second));
    }
    const int line_h = lv_font_get_line_height(font_) + ui::px(1);
    const int max_lines = std::max(1, (kPreviewH - ui::px(6)) / line_h - 1);
    const int max_fields = max_lines * 2;
    const int key_w = half * 2 / 5;
    int shown = 0;
    for (const auto& kv : fields) {
        if (shown >= max_fields) break;
        auto* cell = lv_obj_create(preview_);
        lv_obj_remove_style_all(cell);
        lv_obj_set_size(cell, half, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_ROW);
        lv_obj_clear_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
        auto* key = lv_label_create(cell);
        view::set_label_text(key, kv.first.c_str());
        lv_obj_set_style_text_font(key, font_, 0);
        lv_obj_set_style_text_color(key, tok.ink_dim, 0);
        lv_label_set_long_mode(key, LV_LABEL_LONG_DOT);
        lv_obj_set_size(key, key_w, line_h - ui::px(1));
        auto* val = lv_label_create(cell);
        view::set_label_text(val, kv.second.c_str());
        lv_obj_set_style_text_font(val, font_, 0);
        lv_obj_set_style_text_color(val, kv.first == "PMF" && kv.second == "none" ? lv_color_hex(0xFF1744) : tok.ink, 0);
        lv_label_set_long_mode(val, LV_LABEL_LONG_DOT);
        lv_obj_set_size(val, half - key_w, line_h - ui::px(1));
        ++shown;
    }
}

void WardriveScreen::move_selection(int delta) {
    if (expanded_) {
        if (detail_) lv_obj_scroll_by(detail_, 0, delta > 0 ? -ui::px(14) : ui::px(14), LV_ANIM_OFF);
        return;
    }
    if (rows_.empty()) return;
    selection_pinned_ = true;
    const int count = static_cast<int>(rows_.size());
    selected_ = (selected_ + delta + count) % count;
    selected_key_ = rows_[static_cast<size_t>(selected_)].key;
    refresh_table();
}

void WardriveScreen::move_column(int delta) {
    if (expanded_ || col_count() <= 0) return;
    if (ui::kLarge) {
        // Large UI: Left/Right (keys, wheel, sideways swipe) scroll the table itself a column
        // at a time; the cursor column rides along. No wrap-around.
        const int n = col_count();
        int last = n - 1; // first column of the right-most full view
        for (int span = col_width(last); last > 0 && span + col_width(last - 1) <= view::kScreenWidth;)
            span += col_width(--last);
        view_col_ = std::clamp(view_col_ + delta, 0, last);
        cursor_col_ = std::clamp(cursor_col_ + delta, view_col_, n - 1);
        ensure_col_visible();
        refresh_table();
        return;
    }
    cursor_col_ = (cursor_col_ + delta + col_count()) % col_count();
    ensure_col_visible();
    refresh_table();
}

void WardriveScreen::rebuild_detail() {
    if (!detail_) return;
    lv_obj_clean(detail_);
    detail_labels_.clear();
    detail_values_.clear();
    const auto tok = tokens();
    const WardriveRow* row = nullptr;
    for (const auto& candidate : rows_) {
        if (candidate.key == expanded_key_) {
            row = &candidate;
            break;
        }
    }
    if (!row || row->details.empty()) {
        auto* made = view::make_kv_row(detail_, "—", tr("network left range"), font_, tok);
        detail_labels_.push_back("—");
        detail_values_.push_back(lv_obj_get_child(made, 1));
        return;
    }
    int label_w = ui::px(64);
    for (const auto& field : row->details) {
        label_w = std::clamp(view::widest_word(view::detail_label(field.first), font_), label_w, ui::px(116));
    }
    for (const auto& field : row->details) {
        auto* made = view::make_kv_row(detail_, view::detail_label(field.first),
                                       view::detail_value(field.first, field.second).c_str(), font_, tok);
        lv_obj_set_width(lv_obj_get_child(made, 0), label_w);
        lv_obj_t* val = lv_obj_get_child(made, 1);
        if (val && field.first == "PMF" && field.second == "none")
            lv_obj_set_style_text_color(val, lv_color_hex(0xFF1744), 0);
        detail_labels_.push_back(field.first);
        detail_values_.push_back(val);
    }
}

void WardriveScreen::activate_row() {
    if (rows_.empty() || selected_ < 0 || selected_ >= static_cast<int>(rows_.size())) return;
    if (row_menu_) {
        const WardriveRow& row = rows_[static_cast<size_t>(selected_)];
        auto acts = row_menu_(row);
        if (!acts.empty()) {
            open_context_menu(row.name, std::move(acts));
            return;
        }
    }
    expand_selected();
}

void WardriveScreen::show_details() {
    expand_selected();
}

void WardriveScreen::expand_selected() {
    if (rows_.empty() || selected_ < 0 || selected_ >= static_cast<int>(rows_.size())) return;
    expanded_ = true;
    expanded_key_ = rows_[static_cast<size_t>(selected_)].key;
    if (grid_) lv_obj_add_flag(grid_, LV_OBJ_FLAG_HIDDEN);
    if (empty_label_) lv_obj_add_flag(empty_label_, LV_OBJ_FLAG_HIDDEN);
    if (detail_) lv_obj_clear_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    rebuild_detail();
    refresh_preview();
}

void WardriveScreen::collapse() {
    expanded_ = false;
    if (detail_) lv_obj_add_flag(detail_, LV_OBJ_FLAG_HIDDEN);
    if (grid_) lv_obj_clear_flag(grid_, LV_OBJ_FLAG_HIDDEN);
    refresh_table();
}

void WardriveScreen::flush_pending() {
    std::vector<WardriveRow> incoming;
    std::string status;
    bool dirty = false;
    bool done = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        status = status_;
        dirty = rows_dirty_;
        if (dirty) {
            incoming = std::move(pending_rows_);
            rows_dirty_ = false;
        }
        done = worker_done_;
    }
    if (!status.empty()) apply_status_line(status);
    if (dirty) {
        rows_ = std::move(incoming);
        if (!selection_pinned_) {
            selected_ = 0;
            selected_key_ = rows_.empty() ? std::string() : rows_.front().key;
        } else if (!selected_key_.empty()) {
            selected_ = 0;
            for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
                if (rows_[static_cast<size_t>(i)].key == selected_key_) {
                    selected_ = i;
                    break;
                }
            }
            if (!rows_.empty()) selected_key_ = rows_[static_cast<size_t>(selected_)].key;
        }
        if (!expanded_) refresh_table();
        else {
            const WardriveRow* row = nullptr;
            for (const auto& candidate : rows_) {
                if (candidate.key == expanded_key_) {
                    row = &candidate;
                    break;
                }
            }
            bool same = row && row->details.size() == detail_labels_.size();
            if (same) {
                for (size_t i = 0; i < detail_labels_.size(); ++i) {
                    if (detail_labels_[i] != row->details[i].first) {
                        same = false;
                        break;
                    }
                }
            }
            if (!same) rebuild_detail();
            else {
                const auto tok = tokens();
                for (size_t i = 0; i < detail_values_.size() && row && i < row->details.size(); ++i) {
                    if (!detail_values_[i]) continue;
                    view::set_label_text(detail_values_[i],
                                         view::detail_value(row->details[i].first, row->details[i].second).c_str());
                    if (row->details[i].first == "PMF") {
                        const bool vuln = row->details[i].second == "none";
                        lv_obj_set_style_text_color(detail_values_[i], vuln ? lv_color_hex(0xFF1744) : tok.ink, 0);
                    }
                }
            }
        }
    }
    if (done && poll_timer_) {
        lv_timer_delete(poll_timer_);
        poll_timer_ = nullptr;
        if (worker_thread_.joinable()) worker_thread_.join();
    }
}

void WardriveScreen::stop_worker() {
    cancel_ = true;
    if (worker_thread_.joinable()) worker_thread_.join();
}

void WardriveScreen::arm_display_blank() {
    if (display_off_ || blank_timer_) return;
    blank_timer_ = lv_timer_create(blank_timer_cb, 3000, this);
    if (blank_timer_) lv_timer_set_repeat_count(blank_timer_, 1);
}

void WardriveScreen::cancel_display_blank() {
    if (!blank_timer_) return;
    lv_timer_delete(blank_timer_);
    blank_timer_ = nullptr;
}

void WardriveScreen::blank_timer_cb(lv_timer_t* timer) {
    auto* self = static_cast<WardriveScreen*>(lv_timer_get_user_data(timer));
    if (!self) return;
    // LVGL deletes a one-shot timer after this callback returns.
    self->blank_timer_ = nullptr;
    self->blank_display();
}

void WardriveScreen::blank_display() {
    if (display_off_) return;
    int32_t current = 0;
    if (platform::read_brightness_percent(current) && current > 0) {
        saved_brightness_ = current;
        saved_brightness_valid_ = true;
    }
    platform::write_brightness_percent(0);
    display_off_ = true;
    if (blank_cover_) {
        lv_obj_remove_flag(blank_cover_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(blank_cover_);
    }
}

void WardriveScreen::wake_display() {
    if (!display_off_) return;
    display_off_ = false;
    if (saved_brightness_valid_) platform::write_brightness_percent(saved_brightness_);
    else platform::write_brightness_percent(70);
    if (blank_cover_) lv_obj_add_flag(blank_cover_, LV_OBJ_FLAG_HIDDEN);
}

void WardriveScreen::apply_status_line(const std::string& status) {
    if (!status_label_) return;
    const auto tok = tokens();
    // GPS chip is the leading token: "fix" / "weak" / "no fix" / "no GPS".
    std::string gps;
    std::string rest = status;
    auto take = [&](const char* prefix) {
        const size_t n = std::strlen(prefix);
        if (status.size() >= n && status.compare(0, n, prefix) == 0 &&
            (status.size() == n || status[n] == ' ')) {
            gps = prefix;
            rest = status.size() > n ? status.substr(n) : std::string();
            while (!rest.empty() && rest.front() == ' ') rest.erase(rest.begin());
            return true;
        }
        return false;
    };
    lv_color_t gps_color = tok.ink_dim;
    if (take(N_("no fix")) || take(N_("no GPS"))) {
        gps_color = lv_color_hex(0xFF3B30); // red
    } else if (take(N_("fix"))) {
        gps_color = lv_color_hex(0x34A853); // green
    } else if (take(N_("weak"))) {
        gps_color = lv_color_hex(0xF0B429); // amber
    }

    // Arabic starts at the right edge; a fixed width would cut the start of a long line, not its end.
    const bool rtl = i18n::is_rtl();
    auto place = [&](lv_obj_t* label, int x) {
        lv_obj_align(label, rtl ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, rtl ? -x : x, kStatusY);
    };
    auto place_status = [&](int x) {
        lv_obj_set_width(status_label_, rtl ? LV_SIZE_CONTENT : std::max(ui::px(40), view::kScreenWidth - x - ui::px(4)));
        place(status_label_, x);
    };
    if (gps_label_) {
        if (gps.empty()) {
            lv_label_set_text(gps_label_, "");
            lv_obj_add_flag(gps_label_, LV_OBJ_FLAG_HIDDEN);
            place_status(4);
            view::set_label_text(status_label_, tr(rest.c_str()));
        } else {
            lv_obj_clear_flag(gps_label_, LV_OBJ_FLAG_HIDDEN);
            view::set_label_text(gps_label_, tr(gps.c_str()));
            lv_obj_set_style_text_color(gps_label_, gps_color, 0);
            place(gps_label_, 4);
            lv_obj_update_layout(gps_label_);
            const lv_coord_t gps_w = lv_obj_get_width(gps_label_);
            const int rest_x = ui::px(4) + static_cast<int>(gps_w) + ui::px(6);
            place_status(rest_x);
            view::set_label_text(status_label_, tr(rest.c_str()));
        }
    } else {
        view::set_label_text(status_label_, tr(status.c_str()));
    }
    lv_obj_set_style_text_color(status_label_, tok.ink_dim, 0);
}

void WardriveScreen::ensure_stats_overlay() {
    if (stats_backdrop_ || !root()) return;
    const auto tok = tokens();

    stats_backdrop_ = lv_obj_create(root());
    lv_obj_remove_style_all(stats_backdrop_);
    lv_obj_set_size(stats_backdrop_, view::kScreenWidth, view::kScreenHeight);
    lv_obj_set_pos(stats_backdrop_, 0, 0);
    lv_obj_set_style_bg_color(stats_backdrop_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(stats_backdrop_, LV_OPA_60, 0);
    lv_obj_add_flag(stats_backdrop_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(stats_backdrop_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(stats_backdrop_, stats_backdrop_clicked, LV_EVENT_CLICKED, this);
    lv_obj_add_flag(stats_backdrop_, LV_OBJ_FLAG_HIDDEN);

    constexpr int kPanelW = view::kScreenWidth - ui::px(8);
    constexpr int kPanelH = view::kScreenHeight - ui::px(8);
    stats_panel_ = lv_obj_create(stats_backdrop_);
    lv_obj_remove_style_all(stats_panel_);
    lv_obj_set_style_base_dir(stats_panel_, view::language_dir(), 0);
    lv_obj_set_size(stats_panel_, kPanelW, kPanelH);
    lv_obj_center(stats_panel_);
    lv_obj_set_style_radius(stats_panel_, ui::px(6), 0);
    lv_obj_set_style_bg_color(stats_panel_, tok.surface, 0);
    lv_obj_set_style_bg_opa(stats_panel_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(stats_panel_, ui::px(1), 0);
    lv_obj_set_style_border_color(stats_panel_, tok.accent, 0);
    lv_obj_set_style_pad_all(stats_panel_, ui::px(6), 0);
    lv_obj_clear_flag(stats_panel_, LV_OBJ_FLAG_SCROLLABLE);

    stats_title_ = lv_label_create(stats_panel_);
    lv_obj_set_style_text_font(stats_title_, font_ ? font_ : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(stats_title_, tok.ink_dim, 0);
    lv_label_set_long_mode(stats_title_, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(stats_title_, kPanelW - ui::px(12));
    lv_obj_align(stats_title_, LV_ALIGN_TOP_LEFT, 0, 0);

    stats_grid_ = lv_obj_create(stats_panel_);
    lv_obj_remove_style_all(stats_grid_);
    lv_obj_set_size(stats_grid_, kPanelW - ui::px(12), kPanelH - ui::px(28));
    lv_obj_align(stats_grid_, LV_ALIGN_TOP_LEFT, 0, ui::px(18));
    lv_obj_set_flex_flow(stats_grid_, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(stats_grid_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(stats_grid_, ui::px(2), 0);
    lv_obj_set_style_pad_column(stats_grid_, ui::px(4), 0);
    lv_obj_clear_flag(stats_grid_, LV_OBJ_FLAG_SCROLLABLE);
}

void WardriveScreen::stats_backdrop_clicked(lv_event_t* event) {
    auto* self = static_cast<WardriveScreen*>(lv_event_get_user_data(event));
    if (!self || !self->stats_open_) return;
    if (lv_event_get_target(event) != self->stats_backdrop_) return;
    self->hide_stats_grid();
}

void WardriveScreen::show_stats_grid(std::string title,
                                     std::vector<std::pair<std::string, std::string>> fields) {
    ensure_stats_overlay();
    if (!stats_backdrop_ || !stats_grid_ || !stats_title_) return;
    const auto tok = tokens();
    lv_obj_set_style_bg_color(stats_panel_, tok.surface, 0);
    lv_obj_set_style_border_color(stats_panel_, tok.accent, 0);
    lv_obj_set_style_text_color(stats_title_, tok.ink_dim, 0);
    view::set_label_text(stats_title_, title.empty() ? tr("Stats") : title.c_str());
    lv_obj_clean(stats_grid_);
    // One full-width row per field. The old two-line cells were shrunk to ~14px,
    // which clipped the value and also disabled scrolling.
    lv_obj_set_flex_flow(stats_grid_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(stats_grid_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_flag(stats_grid_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(stats_grid_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(stats_grid_, LV_SCROLLBAR_MODE_AUTO);

    auto* body_font = font_ ? font_ : KVX_FONT(12);
    const int line_h = std::max(12, static_cast<int>(lv_font_get_line_height(body_font)));
    constexpr int kRowW = view::kScreenWidth - ui::px(8) - ui::px(12);
    constexpr int kKeyW = ui::px(108);
    for (const auto& f : fields) {
        auto* row = lv_obj_create(stats_grid_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, kRowW, line_h);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        auto* key = lv_label_create(row);
        view::set_label_text(key, view::detail_label(f.first));
        lv_obj_set_style_text_font(key, body_font, 0);
        lv_obj_set_style_text_color(key, tok.ink_dim, 0);
        lv_label_set_long_mode(key, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(key, kKeyW);
        lv_obj_align(key, LV_ALIGN_LEFT_MID, 0, 0);

        auto* val = lv_label_create(row);
        view::set_label_text(val, f.second.empty() ? "—" : f.second.c_str());
        lv_obj_set_style_text_font(val, body_font, 0);
        lv_obj_set_style_text_color(val, tok.ink, 0);
        lv_label_set_long_mode(val, LV_LABEL_LONG_DOT);
        lv_obj_set_width(val, kRowW - kKeyW - ui::px(6));
        lv_obj_align(val, LV_ALIGN_RIGHT_MID, 0, 0);
    }
    lv_obj_scroll_to_y(stats_grid_, 0, LV_ANIM_OFF);

    stats_open_ = true;
    lv_obj_clear_flag(stats_backdrop_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(stats_backdrop_);
}

void WardriveScreen::hide_stats_grid() {
    stats_open_ = false;
    if (stats_backdrop_) lv_obj_add_flag(stats_backdrop_, LV_OBJ_FLAG_HIDDEN);
}

bool WardriveScreen::on_early_key(uint32_t key, const char*, bool long_pressed, void* user_data) {
    auto* self = static_cast<WardriveScreen*>(user_data);
    if (!self) return false;
    if (self->display_off_) {
        if (!long_pressed) {
            self->wake_display();
            // The key that woke the screen must not also leave or toggle a control.
            self->swallow_long_ = key;
        }
        return true;
    }
    if (long_pressed && key == self->swallow_long_) {
        self->swallow_long_ = 0;
        return true;
    }
    if (!long_pressed) self->swallow_long_ = 0;
    return false;
}

void WardriveScreen::on_key_up(uint32_t key, const char*, void* user_data) {
    auto* self = static_cast<WardriveScreen*>(user_data);
    if (!self) return;
    if (key == platform::kKeyTab) self->cancel_display_blank();
}

void WardriveScreen::leave() {
    request_exit(false);
}

void WardriveScreen::go_home() {
    request_exit(true);
}

void WardriveScreen::request_exit(bool home) {
    // Offer to keep the captured rows before leaving (when a save slug is set).
    if (!save_slug_.empty() && !rows_.empty()) {
        std::vector<view::widgets::ContextAction> acts;
        // i18n: max 168 px at 14
        acts.push_back({tr("Save to CSV & exit"), view::ICON_CHECK,
                        [this, home]() {
                            save_csv();
                            do_exit(home);
                        }});
        // i18n: max 150 px at 14
        acts.push_back({tr("Discard & exit"), view::ICON_MINUS, [this, home]() { do_exit(home); }, true});
        // i18n: max 168 px at 14
        acts.push_back({tr("Keep scanning"), view::ICON_ARROW_BACK, []() {}});
        open_context_menu(tr("Save scan results?"), std::move(acts));
        return;
    }
    if (on_discard_) {
        std::vector<view::widgets::ContextAction> acts;
        acts.push_back({tr("Save capture & exit"), view::ICON_CHECK, [this, home]() { do_exit(home); }});
        acts.push_back({tr("Discard & exit"), view::ICON_MINUS,
                        [this, home]() {
                            on_discard_();
                            do_exit(home);
                        },
                        true});
        acts.push_back({tr("Keep scanning"), view::ICON_ARROW_BACK, []() {}});
        open_context_menu(tr("Save wardrive capture?"), std::move(acts));
        return;
    }
    do_exit(home);
}

void WardriveScreen::do_exit(bool home) {
    hide_stats_grid();
    cancel_display_blank();
    wake_display();
    stop_worker();
    if (on_done_ && !done_fired_) {
        done_fired_ = true;
        on_done_();
        return;
    }
    if (home) view_model().go_home();
    else view_model().go_back();
}

void WardriveScreen::save_csv() {
    if (rows_.empty() || save_slug_.empty()) return;

    // Header = union of all detail keys, in first-seen order (falling back to the
    // table columns when a row carries no detail fields).
    std::vector<std::string> keys;
    auto add_key = [&](const std::string& k) {
        if (std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
    };
    for (const auto& r : rows_)
        for (const auto& kv : r.details) add_key(kv.first);
    const bool use_base = keys.empty();
    if (use_base) keys = {"Name", "MAC", "Vendor", "Confidence", "Type", "Radio", "Channel", "RSSI"}; // i18n-ignore: CSV header

    auto esc = [](const std::string& v) {
        if (v.find_first_of(",\"\n\r") == std::string::npos) return v; // i18n-ignore: CSV header
        std::string out = "\"";
        for (char c : v) {
            if (c == '"') out += "\"\"";
            else out += c;
        }
        out += "\"";
        return out;
    };

    const std::string dir = tools::data_dir(save_slug_.c_str()) + "/scans";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    char stamp[32];
    std::snprintf(stamp, sizeof(stamp), "%04d%02d%02d_%02d%02d%02d", tm.tm_year + 1900, tm.tm_mon + 1,
                  tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    const std::string path = dir + "/" + save_slug_ + "_" + stamp + ".csv";

    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        apply_status_line("save failed"); // i18n-ignore: error
        return;
    }
    for (size_t i = 0; i < keys.size(); ++i) out << (i ? "," : "") << esc(keys[i]);
    out << "\n";
    for (const auto& r : rows_) {
        for (size_t i = 0; i < keys.size(); ++i) {
            if (i) out << ",";
            std::string val;
            if (use_base) {
                const std::string& k = keys[i];
                if (k == "Name") val = r.name; // i18n-ignore: CSV header
                else if (k == "MAC") val = r.mac; // i18n-ignore: CSV header
                else if (k == "Vendor") val = r.vendor; // i18n-ignore: CSV header
                else if (k == "Confidence") val = r.confidence; // i18n-ignore: CSV header
                else if (k == "Type") val = r.mark; // i18n-ignore: CSV header
                else if (k == "Radio") val = r.radio; // i18n-ignore: CSV header
                else if (k == "Channel") val = r.channel; // i18n-ignore: CSV header
                else if (k == "RSSI") val = r.rssi; // i18n-ignore: CSV header
            } else {
                for (const auto& kv : r.details) {
                    if (kv.first == keys[i]) {
                        val = kv.second;
                        break;
                    }
                }
            }
            out << esc(val);
        }
        out << "\n";
    }
    out.flush();
    apply_status_line(sfmt(tr("Saved %s"), path.c_str()));
}

bool WardriveScreen::handle_key(uint32_t key) {
    if (stats_open_) {
        if (key == LV_KEY_ESC || key == LV_KEY_ENTER || key == '\n' || key == ' ' || key == '4' ||
            key == '6') {
            hide_stats_grid();
            return true;
        }
        if (key == '8') {
            go_home();
            return true;
        }
        // 5/7 are the action-bar up/down keys. They never reach the bar while this
        // overlay is up, because the key is consumed here.
        if (stats_grid_ && (key == LV_KEY_DOWN || key == '7' || key == LV_KEY_NEXT)) {
            lv_obj_scroll_by(stats_grid_, 0, -ui::px(24), LV_ANIM_OFF);
            return true;
        }
        if (stats_grid_ && (key == LV_KEY_UP || key == '5' || key == LV_KEY_PREV)) {
            lv_obj_scroll_by(stats_grid_, 0, ui::px(24), LV_ANIM_OFF);
            return true;
        }
        return true; // swallow while overlay is up
    }
    if (key == platform::kKeyTab) {
        if (tab_menu_) {
            auto acts = tab_menu_();
            if (!acts.empty()) {
                open_context_menu(tr("Options"), std::move(acts));
                return true;
            }
        }
        arm_display_blank();
        return true;
    }
    if (key == LV_KEY_ESC) {
        if (expanded_) {
            collapse();
            return true;
        }
        leave();
        return true;
    }
    if (key == LV_KEY_DOWN) {
        move_selection(1);
        return true;
    }
    if (key == LV_KEY_UP) {
        move_selection(-1);
        return true;
    }
    if (key == LV_KEY_LEFT) {
        move_column(-1);
        return true;
    }
    if (key == LV_KEY_RIGHT) {
        move_column(1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n') {
        if (expanded_) collapse();
        else activate_row();
        return true;
    }
    if (on_key_ && on_key_(key)) return true;
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> WardriveScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK,
         [this]() {
             if (expanded_) collapse();
             else leave();
         }},
        {view::ICON_CARET_UP, [this]() { move_selection(-1); }},
        {view::ICON_MENU_ABOUT,
         [this]() {
             if (expanded_) collapse();
             else activate_row();
         }},
        {view::ICON_CARET_DOWN, [this]() { move_selection(1); }},
        {view::ICON_HOUSE, [this]() { go_home(); }},
    }};
}

} // namespace screen

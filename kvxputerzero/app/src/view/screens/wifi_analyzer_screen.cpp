#include "wifi_analyzer_screen.h"

#include "asset_manager.h"
#include "elevate.h"
#include "i18n.h"
#include "instrument.h"
#include "linux_input.h"
#include "menu_icons.h"
#include "theme.h"
#include "tool_registry.h"
#include "ui_const.h"
#include "wifi_scan.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <tuple>
#include <vector>

namespace screen {
namespace {

// Same EVA-01 RGB565 palette as Adv channel_analyzer.cpp
constexpr uint16_t kPalette565[] = {
    0x9818, // purple
    0x07E0, // green
    0xFD20, // orange
    0xF800, // red
    0xFFE0, // yellow
    0x780F, // deep violet
};

uint16_t pack565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

uint16_t rgb_to_565(uint32_t rgb) {
    return pack565(static_cast<uint8_t>((rgb >> 16) & 0xff), static_cast<uint8_t>((rgb >> 8) & 0xff),
                   static_cast<uint8_t>(rgb & 0xff));
}

void put_px(uint8_t* data, int stride, int w, int h, int x, int y, uint16_t c) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    auto* row = reinterpret_cast<uint16_t*>(data + y * stride);
    row[x] = c;
}

void fill_rect(uint8_t* data, int stride, int w, int h, int x0, int y0, int x1, int y1, uint16_t c) {
    if (x0 > x1) std::swap(x0, x1);
    if (y0 > y1) std::swap(y0, y1);
    x0 = std::max(0, x0);
    y0 = std::max(0, y0);
    x1 = std::min(w - 1, x1);
    y1 = std::min(h - 1, y1);
    for (int y = y0; y <= y1; ++y) {
        auto* row = reinterpret_cast<uint16_t*>(data + y * stride);
        for (int x = x0; x <= x1; ++x) row[x] = c;
    }
}

void hline(uint8_t* data, int stride, int w, int h, int x0, int y, int x1, uint16_t c) {
    if (y < 0 || y >= h) return;
    if (x0 > x1) std::swap(x0, x1);
    x0 = std::max(0, x0);
    x1 = std::min(w - 1, x1);
    auto* row = reinterpret_cast<uint16_t*>(data + y * stride);
    for (int x = x0; x <= x1; ++x) row[x] = c;
}

void vline(uint8_t* data, int stride, int w, int h, int x, int y0, int y1, uint16_t c) {
    if (x < 0 || x >= w) return;
    if (y0 > y1) std::swap(y0, y1);
    for (int y = y0; y <= y1; ++y) put_px(data, stride, w, h, x, y, c);
}

void draw_rect(uint8_t* data, int stride, int w, int h, int x0, int y0, int x1, int y1, uint16_t c) {
    hline(data, stride, w, h, x0, y0, x1, c);
    hline(data, stride, w, h, x0, y1, x1, c);
    vline(data, stride, w, h, x0, y0, y1, c);
    vline(data, stride, w, h, x1, y0, y1, c);
}

// 3x5 digit glyphs (MSB left). Space for '1'–'9' and two-digit 10/11.
constexpr uint8_t kDigit[10][5] = {
    {0x7, 0x5, 0x5, 0x5, 0x7}, // 0
    {0x2, 0x6, 0x2, 0x2, 0x7}, // 1
    {0x7, 0x1, 0x7, 0x4, 0x7}, // 2
    {0x7, 0x1, 0x7, 0x1, 0x7}, // 3
    {0x5, 0x5, 0x7, 0x1, 0x1}, // 4
    {0x7, 0x4, 0x7, 0x1, 0x7}, // 5
    {0x7, 0x4, 0x7, 0x5, 0x7}, // 6
    {0x7, 0x1, 0x1, 0x1, 0x1}, // 7
    {0x7, 0x5, 0x7, 0x5, 0x7}, // 8
    {0x7, 0x5, 0x7, 0x1, 0x7}, // 9
};

// 3x5 digits; each dot is a scale x scale block in the large UI profile.
void draw_digit(uint8_t* data, int stride, int w, int h, int x, int y, int d, uint16_t c) {
    if (d < 0 || d > 9) return;
    constexpr int dot = ui::kUi.scale;
    for (int row = 0; row < 5; ++row) {
        const uint8_t bits = kDigit[d][row];
        for (int col = 0; col < 3; ++col) {
            if (!(bits & (1 << (2 - col)))) continue;
            for (int sy = 0; sy < dot; ++sy) {
                for (int sx = 0; sx < dot; ++sx) put_px(data, stride, w, h, x + col * dot + sx, y + row * dot + sy, c);
            }
        }
    }
}

void draw_ch_label(uint8_t* data, int stride, int w, int h, int x, int y, uint8_t ch, uint16_t c) {
    if (ch >= 100) {
        draw_digit(data, stride, w, h, x, y, ch / 100, c);
        draw_digit(data, stride, w, h, x + ui::px(4), y, (ch / 10) % 10, c);
        draw_digit(data, stride, w, h, x + ui::px(8), y, ch % 10, c);
    } else if (ch >= 10) {
        draw_digit(data, stride, w, h, x + ui::px(2), y, ch / 10, c);
        draw_digit(data, stride, w, h, x + ui::px(6), y, ch % 10, c);
    } else {
        draw_digit(data, stride, w, h, x + ui::px(4), y, ch, c);
    }
}

} // namespace

WifiAnalyzerScreen::WifiAnalyzerScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    platform::wifi_analyzer_reset(state_);
    NetInstrument::Config cfg;
    cfg.link = NetInstrument::Link::WifiSta;
    cfg.caps_tool = model::ToolId::WifiAnalyzer;
    cfg.data_slug = "wifi-analyzer";
    inst_ = std::make_unique<NetInstrument>(
        view_model, assets, std::move(cfg), [this](int delta) { move_strip(delta); },
        [this](NetInstrument::Tab tab) { set_strip(kStripProbe0 + static_cast<int>(tab)); },
        [this](bool busy) { set_scan_busy(busy); },
        [this]() { open_network_actions_menu(); });
    init();
}

WifiAnalyzerScreen::~WifiAnalyzerScreen() {
    hide_scan_modal();
    stop_worker();
    inst_.reset();
    strip_.reset();
    if (scan_anim_timer_) {
        lv_timer_delete(scan_anim_timer_);
        scan_anim_timer_ = nullptr;
    }
    if (timer_) {
        lv_timer_delete(timer_);
        timer_ = nullptr;
    }
    if (canvas_ && lv_obj_is_valid(canvas_)) {
        lv_obj_delete(canvas_);
        canvas_ = nullptr;
    }
    if (list_cont_ && lv_obj_is_valid(list_cont_)) {
        lv_obj_delete(list_cont_);
        list_cont_ = nullptr;
    }
    if (draw_) {
        lv_draw_buf_destroy(draw_);
        draw_ = nullptr;
    }
}

void WifiAnalyzerScreen::build() {
    auto* root = content();
    const auto tok = tokens();
    // Adv title is "WiFi Analyz" — keep that chrome (the large panel has room for the full name).
    make_header(root, ui::kLarge ? tr("WiFi Analyzer") : tr("WiFi Analyz"));

    auto* font = assets().load_standard_font(10);
    const lv_font_t* small = assets().load_standard_font(11);
    const lv_font_t* font13 = assets().load_standard_font(13);
    const lv_font_t* icon = assets().load_font("Phosphor-Fill.ttf", 14);

    if constexpr (ui::kLarge) {
        chart_font_ = assets().load_standard_font(10);
        chart_font_small_ = assets().load_standard_font(9, app::StandardFontWeight::Regular);
        const std::string iface = platform::load_monitor_iface();
        const bool onboard = iface.empty() || platform::monitor_iface_is_onboard(iface);
        phy_channels_ = platform::wifi_phy_channels(onboard ? "" : iface);
    }

    // Plot fills the content area under the header, above the footer and tab strip.
    constexpr int kHeaderH = ui::px(18);
    constexpr int kFooterH = ui::px(12);
    constexpr int kStripH = view::widgets::TabStrip::kStripH;
    plot_w_ = ui::kUi.screen_width;
    plot_h_ = view::kContentHeight - kHeaderH - kFooterH - kStripH;
    draw_ = lv_draw_buf_create(plot_w_, plot_h_, LV_COLOR_FORMAT_RGB565, 0);
    if (draw_ && draw_->data) {
        stride_ = static_cast<int>(draw_->header.stride);
        canvas_ = lv_canvas_create(root);
        lv_canvas_set_draw_buf(canvas_, draw_);
        lv_obj_set_size(canvas_, plot_w_, plot_h_);
        lv_obj_set_pos(canvas_, 0, kHeaderH);
        lv_obj_remove_flag(canvas_, LV_OBJ_FLAG_SCROLLABLE);
        if (ui::kLarge) {
            lv_obj_add_flag(canvas_, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_flag(canvas_, LV_OBJ_FLAG_USER_1); // owns its drags + wheel
            lv_obj_add_event_cb(canvas_, on_canvas_pointer, LV_EVENT_PRESSED, this);
            lv_obj_add_event_cb(canvas_, on_canvas_pointer, LV_EVENT_PRESSING, this);
            lv_obj_add_event_cb(canvas_, on_canvas_pointer, LV_EVENT_ROTARY, this);
        }
    }

    // Tiny status tucked into the header area (right side) — Adv had no second status line.
    status_lbl_ = lv_label_create(root);
    view::set_label_text(status_lbl_, trc("state", "scan"));
    lv_obj_set_style_text_font(status_lbl_, font ? font : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(status_lbl_, tok.ink_dim, 0);
    lv_obj_set_pos(status_lbl_, ui::px(200), ui::px(2));
    lv_obj_set_width(status_lbl_, ui::px(116));
    lv_label_set_long_mode(status_lbl_, LV_LABEL_LONG_CLIP);

    footer_lbl_ = lv_label_create(root);
    lv_label_set_text(footer_lbl_, "");
    lv_obj_set_style_text_font(footer_lbl_, font ? font : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(footer_lbl_, tok.ink, 0);
    lv_obj_set_pos(footer_lbl_, ui::px(8), view::kContentHeight - kStripH - kFooterH);
    lv_obj_set_width(footer_lbl_, ui::px(304));
    lv_label_set_long_mode(footer_lbl_, LV_LABEL_LONG_CLIP);

    list_cont_ = lv_obj_create(root);
    lv_obj_set_pos(list_cont_, 0, kHeaderH);
    lv_obj_set_size(list_cont_, ui::kUi.screen_width, plot_h_);
    lv_obj_set_style_bg_opa(list_cont_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(list_cont_, tok.bg, 0);
    lv_obj_set_style_border_width(list_cont_, 0, 0);
    lv_obj_set_style_pad_all(list_cont_, ui::px(2), 0);
    lv_obj_add_flag(list_cont_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(list_cont_, LV_OBJ_FLAG_SCROLLABLE);

    chip_ = view::widgets::make_status_chip(root, "", view::StatusPillKind::Idle, small, tok);
    lv_obj_add_flag(chip_, LV_OBJ_FLAG_HIDDEN);

    probe_body_ = lv_obj_create(root);
    lv_obj_remove_style_all(probe_body_);
    lv_obj_set_pos(probe_body_, ui::px(4), ui::px(20));
    lv_obj_set_size(probe_body_, view::kScreenWidth - ui::px(8), view::kContentHeight - ui::px(38));
    lv_obj_set_flex_flow(probe_body_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(probe_body_, ui::px(2), 0);
    lv_obj_set_scroll_dir(probe_body_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(probe_body_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(probe_body_, LV_OBJ_FLAG_HIDDEN);

    std::vector<const char*> labels = {"CH", "AP", "STAT", "DHCP", "VLAN", "PING", "NET", "ARP", "PORT", "LOG"}; // i18n-ignore: name
    strip_ = std::make_unique<view::widgets::TabStrip>(root, labels, small, tok,
                                                       view::kContentHeight - kStripH);

    inst_->attach(probe_body_, chip_, font13, small, icon);
    // Instrument timer starts when a probe tab is first shown; attach without start().

    build_scan_modal();

    want_freq_ = state_.nav_freq;
    want_dwell_ = state_.dwell_ms;
    want_lock_freq_ = state_.lock_freq;
    user_lock_freq_ = state_.lock_freq;
    strip_idx_ = kStripCh;
    show_ch_ui();
    sync_strip();
    draw_bars();
    update_footer();
    start_worker();
    timer_ = lv_timer_create(timer_cb, 80, this);
    show_scan_modal(tr("Scanning…"));
    initial_scan_pending_ = true;
}

void WifiAnalyzerScreen::timer_cb(lv_timer_t* t) {
    auto* self = static_cast<WifiAnalyzerScreen*>(lv_timer_get_user_data(t));
    if (self) self->on_timer();
}

void WifiAnalyzerScreen::on_timer() {
    if (!data_ready_.exchange(false)) return;
    if (initial_scan_pending_) {
        platform::WifiAnalyzerState st;
        {
            std::lock_guard<std::mutex> lock(data_mu_);
            st = state_;
        }
        int used = 0;
        for (int i = 0; i < platform::WifiAnalyzerState::kApMax; ++i)
            if (st.aps[i].used) ++used;
        if (used > 0 || session_ok_) {
            initial_scan_pending_ = false;
            hide_scan_modal();
        }
    }
    if (strip_idx_ == kStripCh) {
        draw_bars();
        update_footer();
    } else if (strip_idx_ == kStripAp) {
        refresh_list_ui();
        update_footer();  // header tag only; the AP footer is set by refresh_list_ui
    }
}

void WifiAnalyzerScreen::show_ch_ui() {
    mode_ = Mode::Bars;
    if (canvas_) lv_obj_remove_flag(canvas_, LV_OBJ_FLAG_HIDDEN);
    if (list_cont_) lv_obj_add_flag(list_cont_, LV_OBJ_FLAG_HIDDEN);
    if (probe_body_) lv_obj_add_flag(probe_body_, LV_OBJ_FLAG_HIDDEN);
    if (chip_) lv_obj_add_flag(chip_, LV_OBJ_FLAG_HIDDEN);
    if (footer_lbl_) lv_obj_remove_flag(footer_lbl_, LV_OBJ_FLAG_HIDDEN);
    if (status_lbl_) lv_obj_remove_flag(status_lbl_, LV_OBJ_FLAG_HIDDEN);
}

void WifiAnalyzerScreen::show_ap_ui() {
    if (canvas_) lv_obj_add_flag(canvas_, LV_OBJ_FLAG_HIDDEN);
    if (list_cont_) lv_obj_remove_flag(list_cont_, LV_OBJ_FLAG_HIDDEN);
    if (probe_body_) lv_obj_add_flag(probe_body_, LV_OBJ_FLAG_HIDDEN);
    if (chip_) lv_obj_add_flag(chip_, LV_OBJ_FLAG_HIDDEN);
    if (footer_lbl_) lv_obj_remove_flag(footer_lbl_, LV_OBJ_FLAG_HIDDEN);
    if (status_lbl_) lv_obj_remove_flag(status_lbl_, LV_OBJ_FLAG_HIDDEN);
}

void WifiAnalyzerScreen::show_probe_ui() {
    if (canvas_) lv_obj_add_flag(canvas_, LV_OBJ_FLAG_HIDDEN);
    if (list_cont_) lv_obj_add_flag(list_cont_, LV_OBJ_FLAG_HIDDEN);
    if (probe_body_) lv_obj_remove_flag(probe_body_, LV_OBJ_FLAG_HIDDEN);
    if (chip_) lv_obj_remove_flag(chip_, LV_OBJ_FLAG_HIDDEN);
    if (footer_lbl_) lv_obj_add_flag(footer_lbl_, LV_OBJ_FLAG_HIDDEN);
    if (status_lbl_) lv_obj_add_flag(status_lbl_, LV_OBJ_FLAG_HIDDEN);
}

void WifiAnalyzerScreen::sync_strip() {
    if (strip_) strip_->set_active(strip_idx_, tokens());
}

void WifiAnalyzerScreen::move_strip(int delta) {
    set_strip(strip_idx_ + delta);
}

void WifiAnalyzerScreen::set_strip(int index) {
    int next = index % kStripCount;
    if (next < 0) next += kStripCount;
    const int prev = strip_idx_;
    if (prev >= kStripProbe0 && next < kStripProbe0 && inst_) inst_->stop_active();
    strip_idx_ = next;

    if (strip_idx_ == kStripCh) {
        show_ch_ui();
        draw_bars();
        update_footer();
    } else if (strip_idx_ == kStripAp) {
        if (mode_ != Mode::Detail) mode_ = Mode::ApList;
        show_ap_ui();
        refresh_list_ui();
        update_footer();
    } else {
        show_probe_ui();
        if (inst_) {
            inst_->set_tab(probe_tab());
            inst_->start();  // idempotent timer create
        }
    }
    sync_strip();
    sync_focus_lock();
}

void WifiAnalyzerScreen::start_worker() {
    stop_worker();
    cancel_ = false;
    running_ = true;
    worker_ = std::thread([this]() {
        std::string err;
        const std::string saved = platform::load_monitor_iface();
        // Without the helper's network capabilities, stay on nmcli so every
        // channel still comes from the scan instead of a stuck monitor radio.
        const bool want_monitor = platform::net_helpers_ready() &&
                                  !platform::monitor_iface_is_onboard(saved) &&
                                  platform::monitor_iface_valid(saved, err);

        platform::WifiMonitorSession session;
        bool use_monitor = false;
        if (want_monitor) {
            if (session.start(saved, err)) {
                use_monitor = true;
            } else {
                std::lock_guard<std::mutex> lock(data_mu_);
                error_msg_.clear();
                status_msg_ = "monitor fail → scan: " + err; // i18n-ignore: never shown
            }
        }

        {
            std::lock_guard<std::mutex> lock(data_mu_);
            session_ok_ = true;
            monitor_ = use_monitor;
            platform::wifi_analyzer_reset(state_);
            if (use_monitor) {
                std::string bin_err;
                (void)platform::wifi_analyzer_build_bins(state_, saved, bin_err);
                error_msg_.clear();
                status_msg_ = "monitor " + saved; // i18n-ignore: never shown
            } else if (status_msg_.empty()) { // i18n-ignore: never shown
                platform::wifi_analyzer_default_24_bins(state_);
                status_msg_ = "onboard scan"; // i18n-ignore: never shown
            }
            data_ready_ = true;
        }

        if (!use_monitor) {
            // Default path: repeated nmcli scans → channel bars + AP list.
            while (!cancel_) {
                {
                    std::lock_guard<std::mutex> lock(data_mu_);
                    if (status_msg_.find("APs") == std::string::npos) { // i18n-ignore: never shown
                        status_msg_ = "scanning all channels"; // i18n-ignore: never shown
                        data_ready_ = true;
                    }
                }
                std::string scan_err;
                bool cancelled = cancel_.load();
                auto aps = platform::wifi_scan(scan_err, &cancelled);
                if (cancel_ || cancelled) break;
                {
                    std::lock_guard<std::mutex> lock(data_mu_);
                    state_.dwell_ms = want_dwell_.load();
                    state_.lock_freq = want_lock_freq_.load();
                    state_.lock_ch = state_.lock_freq ? platform::wifi_freq_to_channel(state_.lock_freq) : 0;
                    if (!scan_err.empty() && aps.empty()) {
                        error_msg_ = scan_err;
                        status_msg_ = "onboard scan"; // i18n-ignore: never shown
                    } else {
                        error_msg_.clear();
                        platform::wifi_analyzer_apply_scan(state_, aps);
                        char buf[72];
                        std::snprintf(buf, sizeof(buf), "scan  %d APs  dwell=%ums  %s", state_.ap_count, // i18n-ignore: never shown
                                      static_cast<unsigned>(state_.dwell_ms),
                                      state_.lock_freq ? "lock" : "hop");
                        status_msg_ = buf; // i18n-ignore: never shown
                    }
                    data_ready_ = true;
                }
                const int pause = static_cast<int>(want_dwell_.load());
                for (int left = pause; left > 0 && !cancel_; left -= 50) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(std::min(left, 50)));
                }
            }
            running_ = false;
            return;
        }

        uint16_t radio_freq = 0;
        while (!cancel_) {
            platform::WifiAnalyzerState local;
            uint16_t dwell = 350;
            uint16_t lock_f = 0;
            {
                std::lock_guard<std::mutex> lock_g(data_mu_);
                local = state_;
                dwell = want_dwell_.load();
                lock_f = want_lock_freq_.load();
                local.lock_freq = lock_f;
                local.lock_ch = lock_f ? platform::wifi_freq_to_channel(lock_f) : 0;
                local.dwell_ms = dwell;
                if (lock_f) {
                    local.sweep_freq = lock_f;
                    local.sweep_ch = local.lock_ch;
                } else if (local.sweep_freq == 0 ||
                           platform::wifi_analyzer_bin_index(local, local.sweep_freq) < 0) {
                    if (local.bin_count > 0) {
                        local.sweep_idx = 0;
                        local.sweep_freq = local.bins[0].freq_mhz;
                        local.sweep_ch = local.bins[0].channel;
                    }
                }
            }

            bool tune_ok = true;
            if (local.sweep_freq != 0 && local.sweep_freq != radio_freq) {
                tune_ok = session.set_freq(local.sweep_freq);
                if (tune_ok) {
                    radio_freq = local.sweep_freq;
                    session.flush_frames(40);
                }
                // On hard fail still dwell on the last good freq so bars are not blank.
            }
            const uint16_t dwell_freq = radio_freq ? radio_freq : local.sweep_freq;
            const uint8_t dwell_ch = platform::wifi_freq_to_channel(dwell_freq);

            uint32_t bytes = 0;
            uint32_t pkts = 0;
            int8_t peak_rssi = -128;
            const auto t0 = std::chrono::steady_clock::now();
            while (!cancel_) {
                const auto now = std::chrono::steady_clock::now();
                const auto elapsed =
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - t0).count();
                if (elapsed >= dwell) break;

                std::vector<uint8_t> frame;
                std::string rderr;
                if (!session.read_frame(frame, 20, rderr)) {
                    if (!rderr.empty() &&
                        (rderr.find("helper") != std::string::npos || rderr.find("EOF") != std::string::npos)) { // i18n-ignore: helper output
                        std::lock_guard<std::mutex> lock_g(data_mu_);
                        error_msg_ = rderr;
                        data_ready_ = true;
                        cancel_ = true;
                        break;
                    }
                    continue;
                }
                size_t hdr = 0;
                int8_t rssi = -128;
                uint8_t ch = 0;
                uint16_t freq = 0;
                if (!platform::wifi_parse_radiotap(frame.data(), frame.size(), hdr, rssi, ch, freq)) {
                    // Still count airtime against the tuned channel when radiotap is odd.
                    bytes += static_cast<uint32_t>(frame.size());
                    pkts += 1;
                    continue;
                }
                if (hdr >= frame.size()) continue;
                const uint8_t* body = frame.data() + hdr;
                const size_t blen = frame.size() - hdr;
                if (!freq) freq = dwell_freq;
                if (!ch) ch = platform::wifi_freq_to_channel(freq);
                if (!ch) ch = dwell_ch ? dwell_ch : local.sweep_ch;

                std::lock_guard<std::mutex> lock_g(data_mu_);
                platform::wifi_analyzer_ingest_frame(state_, body, blen, rssi, ch, bytes, pkts, peak_rssi);
            }
            if (cancel_) break;

            const auto t1 = std::chrono::steady_clock::now();
            const uint32_t elapsed_ms = static_cast<uint32_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count());

            {
                std::lock_guard<std::mutex> lock_g(data_mu_);
                state_.dwell_ms = dwell;
                state_.lock_freq = lock_f;
                state_.lock_ch = lock_f ? platform::wifi_freq_to_channel(lock_f) : 0;
                // Paint the bin we actually listened on.
                state_.sweep_freq = dwell_freq ? dwell_freq : local.sweep_freq;
                state_.sweep_ch = dwell_ch ? dwell_ch : local.sweep_ch;
                platform::wifi_analyzer_finish_dwell(state_, bytes, pkts, peak_rssi, elapsed_ms);
                char buf[80];
                if (!tune_ok) {
                    std::snprintf(buf, sizeof(buf), "tune fail %u  pkts=%u", // i18n-ignore: never shown
                                  static_cast<unsigned>(local.sweep_freq),
                                  static_cast<unsigned>(pkts));
                } else {
                    std::snprintf(buf, sizeof(buf), "monitor %s  %uAPs  %s", saved.c_str(), // i18n-ignore: never shown
                                  static_cast<unsigned>(state_.ap_count),
                                  lock_f ? "lock" : "hop");
                }
                status_msg_ = buf; // i18n-ignore: never shown
                error_msg_.clear();
                data_ready_ = true;
            }
        }

        session.stop();
        running_ = false;
    });
}

namespace {

lv_color_t from565(uint16_t c) {
    return lv_color_make(static_cast<uint8_t>(((c >> 11) & 0x1F) << 3), static_cast<uint8_t>(((c >> 5) & 0x3F) << 2),
                         static_cast<uint8_t>((c & 0x1F) << 3));
}

lv_color_t rssi_ink(int rssi) {
    if (rssi >= -60) return lv_color_hex(0x7CFC6A);
    if (rssi >= -70) return lv_color_hex(0xF5D547);
    if (rssi >= -80) return lv_color_hex(0xFF9F43);
    return lv_color_hex(0xFF5A5A);
}

void fill(lv_layer_t* layer, int x0, int y0, int x1, int y1, lv_color_t color, lv_opa_t opa = LV_OPA_COVER) {
    if (x1 < x0 || y1 < y0) return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = color;
    d.bg_opa = opa;
    lv_area_t a{x0, y0, x1, y1};
    lv_draw_rect(layer, &d, &a);
}

void outline(lv_layer_t* layer, int x0, int y0, int x1, int y1, lv_color_t color, int width) {
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP;
    d.border_color = color;
    d.border_width = width;
    d.border_opa = LV_OPA_COVER;
    lv_area_t a{x0, y0, x1, y1};
    lv_draw_rect(layer, &d, &a);
}

// Shorten to fit max_w pixels, ending in "…".
std::string fit_text(const lv_font_t* font, std::string s, int max_w) {
    auto width = [&](const std::string& t) {
        lv_point_t p{};
        lv_text_get_size(&p, t.c_str(), font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        return static_cast<int>(p.x);
    };
    if (width(s) <= max_w) return s;
    while (!s.empty() && width(s + "…") > max_w) {
        s.pop_back();
        while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back(); // whole UTF-8 chars
    }
    return s + "…";
}

void text(lv_layer_t* layer, const lv_font_t* font, const std::string& str, int x0, int y0, int x1, lv_color_t color,
          lv_text_align_t align = LV_TEXT_ALIGN_LEFT) {
    if (!font || str.empty()) return;
    const std::string s = fit_text(font, str, x1 - x0); // never draw past x1
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = font;
    d.color = color;
    d.text = s.c_str();
    d.text_local = 1; // the layer renders after this string is gone
    d.align = align;
    d.flag = LV_TEXT_FLAG_EXPAND;
    lv_area_t a{x0, y0, x1, y0 + lv_font_get_line_height(font)};
    lv_draw_label(layer, &d, &a);
}

} // namespace

void WifiAnalyzerScreen::scroll_band_list(int canvas_y, int rows) {
    for (int b = 0; b < 2; ++b) {
        if (canvas_y < band_y_[b][0] - ui::px(20) || canvas_y >= band_y_[b][1]) continue; // title counts too
        const int max_off = std::max(0, ap_count_[b] - ap_rows_[b]);
        const int off = std::clamp(ap_off_[b] + rows, 0, max_off);
        if (off == ap_off_[b]) return;
        ap_off_[b] = off;
        draw_bars();
        return;
    }
}

void WifiAnalyzerScreen::on_canvas_pointer(lv_event_t* e) {
    auto* self = static_cast<WifiAnalyzerScreen*>(lv_event_get_user_data(e));
    lv_indev_t* indev = lv_indev_active();
    if (!indev) {
        for (lv_indev_t* i = lv_indev_get_next(nullptr); i; i = lv_indev_get_next(i))
            if (lv_indev_get_type(i) == LV_INDEV_TYPE_POINTER) indev = i;
    }
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    lv_area_t a;
    lv_obj_get_coords(self->canvas_, &a);
    const int cx = p.x - a.x1, cy = p.y - a.y1;
    const int row_h = lv_font_get_line_height(self->chart_font_small_) + ui::px(1);
    switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
        self->drag_acc_ = 0;
        break;
    case LV_EVENT_PRESSING: { // finger up scrolls the list down, one row per row height
        if (cx < self->list_x_) return;
        lv_point_t v;
        lv_indev_get_vect(indev, &v);
        self->drag_acc_ -= v.y;
        const int rows = self->drag_acc_ / row_h;
        if (rows != 0) {
            self->drag_acc_ -= rows * row_h;
            self->scroll_band_list(cy, rows);
        }
        break;
    }
    case LV_EVENT_ROTARY:
        self->scroll_band_list(cy, 3 * *static_cast<int32_t*>(lv_event_get_param(e)));
        break;
    default:
        break;
    }
}

void WifiAnalyzerScreen::draw_dual_bands() {
    platform::WifiAnalyzerState st;
    {
        std::lock_guard<std::mutex> lock(data_mu_);
        st = state_;
    }
    lv_canvas_fill_bg(canvas_, lv_color_hex(view_model().bg_color()), LV_OPA_COVER);
    lv_layer_t layer;
    lv_canvas_init_layer(canvas_, &layer);
    const int half = plot_h_ / 2;
    draw_band(&layer, st, 2, 0, half - ui::px(1));
    fill(&layer, 0, half - ui::px(1), plot_w_ - 1, half, tokens().accent); // band separator
    draw_band(&layer, st, 5, half + ui::px(2), plot_h_ - half - ui::px(2));
    lv_canvas_finish_layer(canvas_, &layer);
    if (canvas_) {
        lv_obj_invalidate(canvas_);
        lv_obj_move_foreground(canvas_);
    }
}

void WifiAnalyzerScreen::draw_band(lv_layer_t* layer, const platform::WifiAnalyzerState& st, uint8_t band, int y0,
                                   int h) {
    const auto tok = tokens();
    const lv_color_t ink = tok.ink;
    const lv_color_t dim = tok.ink_dim;
    const lv_color_t sec = lv_color_hex(view_model().sec_color());
    const int pad = ui::px(4);
    const int title_h = lv_font_get_line_height(chart_font_) + ui::px(2);
    const int label_h = lv_font_get_line_height(chart_font_small_) + ui::px(1);
    const bool active = (st.view_band == 5 ? 5 : 2) == band;

    // Channels to chart: what the adapter may use here, else the bins the scan made.
    std::vector<platform::WifiPhyChannel> chans;
    for (const auto& c : phy_channels_) {
        if (c.band == band) chans.push_back(c);
    }
    if (chans.empty()) {
        for (int i = 0; i < st.bin_count; ++i) {
            if (st.bins[i].band != band) continue;
            chans.push_back({st.bins[i].freq_mhz, st.bins[i].channel, band, st.bins[i].dfs});
        }
    }

    // Networks in this band, strongest first.
    std::vector<const platform::WifiApEntry*> aps;
    for (int i = 0; i < platform::WifiAnalyzerState::kApMax; ++i) {
        const auto& ap = st.aps[i];
        if (!ap.used || ap.channel == 0) continue;
        if ((ap.channel > 14 ? 5 : 2) == band) aps.push_back(&ap);
    }
    std::sort(aps.begin(), aps.end(), [](const auto* a, const auto* b) { return a->rssi > b->rssi; });

    const std::string band_name = band == 5 ? "5 GHz" : "2.4 GHz";
    std::string title = band_name;
    if (!chans.empty()) title += sfmt(tr("  %d ch"), static_cast<int>(chans.size()));
    title += sfmt(tr("  %d networks"), static_cast<int>(aps.size()));
    if (!aps.empty()) title += sfmt(tr("  best %d dBm"), static_cast<int>(aps.front()->rssi));
    text(layer, chart_font_, title, pad, y0, plot_w_ - pad, active ? tok.accent : ink);
    if (active) fill(layer, 0, y0 + ui::px(2), ui::px(2), y0 + title_h - ui::px(2), tok.accent);

    if (chans.empty()) {
        const std::string msg = band == 5 ? tr("5 GHz unavailable on this adapter/region")
                                          : tr("2.4 GHz unavailable on this adapter/region");
        text(layer, chart_font_, msg, pad, y0 + h / 2 - title_h / 2, plot_w_ - pad, dim, LV_TEXT_ALIGN_CENTER);
        return;
    }

    // Left: bar chart. Right: strongest networks.
    const int chart_w = plot_w_ * 62 / 100;
    const int list_x = chart_w + ui::px(6);
    const int top = y0 + title_h + ui::px(2);
    const int base = y0 + h - label_h - ui::px(1);
    const int plot_h = std::max(ui::px(8), base - top);
    const int n = static_cast<int>(chans.size());
    const int slot = std::max(1, (chart_w - pad) / n);
    const int bar_w = std::max(ui::px(2), slot * 2 / 3);

    fill(layer, pad, base, pad + slot * n - 1, base, dim); // baseline
    // Thin out labels so they never collide (e.g. every 2nd or 4th 5 GHz channel).
    const int label_every = std::max(1, (ui::px(16) + slot - 1) / slot);
    for (int i = 0; i < n; ++i) {
        const auto& c = chans[static_cast<size_t>(i)];
        const int x = pad + i * slot;
        const int bx = x + (slot - bar_w) / 2;
        if (c.dfs) fill(layer, x, top, x + slot - 1, base - 1, dim, LV_OPA_10);
        const int bi = platform::wifi_analyzer_bin_index(st, c.mhz);
        const bool nav = c.mhz == st.nav_freq && active;
        if (bi >= 0) {
            const auto& bin = st.bins[bi];
            const int bh = plot_h * static_cast<int>(bin.load) / 100;
            if (bh > 0) fill(layer, bx, base - bh, bx + bar_w - 1, base - 1, from565(kPalette565[i % 6]));
            const int ph = plot_h * static_cast<int>(bin.peak) / 100;
            if (ph > 0) fill(layer, bx, base - ph, bx + bar_w - 1, base - ph, lv_color_white());
        }
        if (nav) outline(layer, bx - ui::px(1), top, bx + bar_w, base, sec, ui::px(1));
        if (i % label_every == 0 || nav) {
            text(layer, chart_font_small_, std::to_string(c.channel), x - slot, base + ui::px(1), x + 2 * slot - 1,
                 nav ? sec : dim, LV_TEXT_ALIGN_CENTER);
        }
    }

    // Strongest networks: channel, SSID, dBm.
    fill(layer, chart_w + ui::px(1), top, chart_w + ui::px(1), y0 + h - ui::px(2), tok.rule);
    const int row_h = lv_font_get_line_height(chart_font_small_) + ui::px(1);
    const int rows = std::max(0, (y0 + h - top) / row_h);
    const int ch_w = ui::px(18);
    const int db_w = ui::px(24);
    // Scroll window (large UI): touch drag / wheel move it, see on_canvas_pointer.
    const int bi_ = band == 5 ? 1 : 0;
    const int count = static_cast<int>(aps.size());
    list_x_ = list_x;
    ap_rows_[bi_] = rows;
    ap_count_[bi_] = count;
    band_y_[bi_][0] = top;
    band_y_[bi_][1] = y0 + h;
    ap_off_[bi_] = std::clamp(ap_off_[bi_], 0, std::max(0, count - rows));
    const int off = ap_off_[bi_];
    if (count > rows) { // where we are in the list, right-aligned on the title line
        const std::string pos = sfmt("%d-%d / %d", off + 1, std::min(count, off + rows), count); // i18n-ignore: no words
        text(layer, chart_font_small_, pos, list_x, y0 + ui::px(2), plot_w_ - pad, dim, LV_TEXT_ALIGN_RIGHT);
    }
    int y = top;
    for (int r = 0; r < rows && off + r < count; ++r) {
        const auto* ap = aps[static_cast<size_t>(off + r)];
        const std::string ssid = ap->ssid_len ? std::string(ap->ssid, ap->ssid_len) : tr("(hidden)");
        const bool on_nav = ap->channel == st.nav_ch && active;
        text(layer, chart_font_small_, std::to_string(ap->channel), list_x, y, list_x + ch_w, on_nav ? sec : dim);
        text(layer, chart_font_small_, ssid, list_x + ch_w, y, plot_w_ - pad - db_w - ui::px(2), on_nav ? sec : ink);
        text(layer, chart_font_small_, std::to_string(ap->rssi), plot_w_ - pad - db_w, y, plot_w_ - pad,
             rssi_ink(ap->rssi), LV_TEXT_ALIGN_RIGHT);
        y += row_h;
    }
    if (aps.empty()) text(layer, chart_font_small_, tr("no networks yet"), list_x, top, plot_w_ - pad, dim);
}

void WifiAnalyzerScreen::stop_worker() {
    cancel_ = true;
    monitor_ = false;
    if (worker_.joinable()) worker_.join();
    running_ = false;
}

void WifiAnalyzerScreen::draw_bars() {
    if (!draw_ || !draw_->data) return;
    if constexpr (ui::kLarge) {
        draw_dual_bands();
        return;
    }
    auto* data = static_cast<uint8_t*>(draw_->data);

    // Match Adv: theme bg / pri / sec (selection), EVA palette bars, white peak.
    const uint16_t bg = rgb_to_565(view_model().bg_color());
    const uint16_t pri = rgb_to_565(view_model().pri_color());
    const uint16_t sec = rgb_to_565(view_model().sec_color());
    const uint16_t white = pack565(255, 255, 255);

    fill_rect(data, stride_, plot_w_, plot_h_, 0, 0, plot_w_ - 1, plot_h_ - 1, bg);

    platform::WifiAnalyzerState st;
    {
        std::lock_guard<std::mutex> lock(data_mu_);
        st = state_;
    }

    // One band at a time — 2.4 or 5 GHz (B toggles).
    const uint8_t band = st.view_band == 5 ? 5 : 2;
    const int nch = std::max(1, platform::wifi_analyzer_bin_count_band(st, band));

    const int x0 = ui::px(8);
    const int top = ui::px(4);
    const int labelH = ui::px(8);
    const int baseline = plot_h_ - labelH - ui::px(2);
    const int plotH = std::max(8, baseline - top);
    const int plotW = plot_w_ - 2 * x0;
    const int slot = plotW / nch;
    const int barW = std::max(3, (slot * 2) / 3);
    const int barOff = (slot - barW) / 2;

    hline(data, stride_, plot_w_, plot_h_, x0, baseline, x0 + plotW - 1, pri);

    for (int i = 0; i < nch; ++i) {
        const int bi = platform::wifi_analyzer_nth_bin_band(st, band, i);
        if (bi < 0) continue;
        const auto& bin = st.bins[bi];
        const int cellX = x0 + i * slot;
        const int bx = cellX + barOff;
        const bool isNav = (bin.freq_mhz == st.nav_freq);
        const uint16_t col = kPalette565[i % 6];

        fill_rect(data, stride_, plot_w_, plot_h_, bx - 1, top, bx + barW, baseline, bg);

        const int bh = plotH * static_cast<int>(bin.load) / 100;
        if (bh > 0) {
            fill_rect(data, stride_, plot_w_, plot_h_, bx, baseline - bh, bx + barW - 1, baseline - 1, col);
        }
        if (isNav) {
            draw_rect(data, stride_, plot_w_, plot_h_, bx - 1, top, bx + barW, baseline, sec);
        }
        const int ph = plotH * static_cast<int>(bin.peak) / 100;
        if (ph > 0) {
            hline(data, stride_, plot_w_, plot_h_, bx, baseline - ph, bx + barW - 1, white);
        }

        const uint16_t label_col = isNav ? sec : pri;
        const int label_w = bin.channel >= 100 ? ui::px(11) : ui::px(7);
        draw_ch_label(data, stride_, plot_w_, plot_h_, bx + std::max(0, (barW - label_w) / 2),
                      baseline + ui::px(2), bin.channel, label_col);
    }

    if (canvas_) {
        lv_obj_invalidate(canvas_);
        lv_obj_move_foreground(canvas_);
    }
}

void WifiAnalyzerScreen::update_footer() {
    if (!footer_lbl_) return;
    platform::WifiAnalyzerState st;
    std::string mode;
    {
        std::lock_guard<std::mutex> lock(data_mu_);
        st = state_;
        mode = error_msg_.empty() ? status_msg_ : error_msg_; // i18n-ignore: never shown
    }
    // The header tag shows on the AP strip too, so keep it current there as well.
    if (status_lbl_ && !mode.empty()) {
        const char* tag = trc("state", "scan"); // the stored status_msg_ stays English: it is only searched here // i18n-ignore: never shown
        if (mode.find("monitor") != std::string::npos) tag = "mon"; // i18n-ignore: mode name
        else if (mode.find("tune fail") != std::string::npos) tag = "tune!"; // i18n-ignore: error
        else if (mode.find("fail") != std::string::npos) tag = "scan!"; // i18n-ignore: error
        view::set_label_text(status_lbl_, tag);
    }
    if (strip_idx_ != kStripCh) return;
    int load = 0, peak = 0, rssi = 0;
    const int bi = platform::wifi_analyzer_bin_index(st, st.nav_freq);
    if (bi >= 0) {
        load = st.bins[bi].load;
        peak = st.bins[bi].peak;
        rssi = st.bins[bi].rssi;
    }
    view::set_label_text(footer_lbl_, sfmt(tr("%s Ch%u %u%% pk%u%% %ddBm Up/Dn=band"), st.view_band == 5 ? "5G" : "2.4", // i18n-ignore: name
                                           static_cast<unsigned>(st.nav_ch), static_cast<unsigned>(load),
                                           static_cast<unsigned>(peak), rssi).c_str());
}

void WifiAnalyzerScreen::refresh_list_ui() {
    if (!list_cont_) return;
    lv_obj_clean(list_cont_);
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);
    const lv_font_t* icon_font = assets().load_font("Phosphor-Fill.ttf", 12);
    const lv_font_t* font10 = assets().load_standard_font(10);

    platform::WifiAnalyzerState st;
    {
        std::lock_guard<std::mutex> lock(data_mu_);
        st = state_;
    }

    if (mode_ == Mode::Detail && detail_ap_ >= 0 && detail_ap_ < platform::WifiAnalyzerState::kApMax &&
        st.aps[detail_ap_].used) {
        detail_scroll_ = nullptr;
        auto* hdr = lv_label_create(list_cont_);
        view::set_label_text(hdr, tr("AP detail   Up/Dn scroll  N=Actions"));
        lv_obj_set_style_text_font(hdr, font10 ? font10 : font, 0);
        lv_obj_set_style_text_color(hdr, tok.ink, 0);
        lv_obj_set_pos(hdr, ui::px(4), ui::px(2));
        lv_obj_set_width(hdr, (ui::kUi.screen_width - ui::px(8)));
        lv_label_set_long_mode(hdr, LV_LABEL_LONG_DOT);

        detail_scroll_ = lv_obj_create(list_cont_);
        lv_obj_remove_style_all(detail_scroll_);
        lv_obj_set_pos(detail_scroll_, 0, ui::px(16));
        lv_obj_set_size(detail_scroll_, ui::kUi.screen_width, plot_h_ - ui::px(32));
        lv_obj_set_flex_flow(detail_scroll_, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(detail_scroll_, ui::px(1), 0);
        lv_obj_set_style_pad_left(detail_scroll_, ui::px(4), 0);
        lv_obj_set_style_pad_right(detail_scroll_, ui::px(4), 0);
        lv_obj_set_scroll_dir(detail_scroll_, LV_DIR_VER);
        lv_obj_add_flag(detail_scroll_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scrollbar_mode(detail_scroll_, LV_SCROLLBAR_MODE_ACTIVE);
        lv_obj_set_style_base_dir(detail_scroll_, view::language_dir(), 0);

        const auto fields = platform::wifi_ap_detail_fields(st.aps[detail_ap_]);
        for (const auto& f : fields) {
            if (f.second.empty()) continue;
            auto* made = view::make_kv_row(detail_scroll_, view::detail_label(f.first),
                                           view::detail_value(f.first, f.second).c_str(), font10 ? font10 : font, tok);
            if (f.first == "PMF" && f.second == "none") {
                if (lv_obj_t* val = lv_obj_get_child(made, 1))
                    lv_obj_set_style_text_color(val, lv_color_hex(0xFF1744), 0);
            }
        }

        auto* acts = lv_label_create(list_cont_);
        view::set_label_text(acts, tr("N / Check  >  Network Actions"));
        lv_obj_set_style_text_font(acts, font10 ? font10 : font, 0);
        lv_obj_set_style_text_color(acts, tok.accent, 0);
        lv_obj_set_pos(acts, ui::px(4), plot_h_ - ui::px(14));
        lv_obj_set_width(acts, (ui::kUi.screen_width - ui::px(8)));
        if (footer_lbl_) view::set_label_text(footer_lbl_, tr("Esc=list"));
        return;
    }
    detail_scroll_ = nullptr;

    // Wardrive-style AP table (SSID / Band / CH / dBm / Sec / PMF), strongest first.
    list_rows_ = platform::wifi_ap_row_labels(st, list_filter_);
    const int count = static_cast<int>(list_rows_.size());
    if (count == 0) list_sel_ = 0;
    else if (list_sel_ >= count) list_sel_ = count - 1;
    if (list_sel_ < 0) list_sel_ = 0;

    auto make_col_row = [&](lv_obj_t* parent, bool header) {
        auto* row = lv_obj_create(parent);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, (ui::kUi.screen_width - ui::px(4)), ui::px(16));
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, ui::px(2), 0);
        lv_obj_set_style_pad_left(row, ui::px(4), 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        auto add = [&](int w, const lv_font_t* f) {
            auto* label = lv_label_create(row);
            lv_obj_set_width(label, w);
            lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_font(label, f, 0);
            // One line: without a height LONG_DOT wraps a long SSID over the next row.
            if (ui::kLarge && f) lv_obj_set_height(label, lv_font_get_line_height(f));
            lv_label_set_text(label, "");
            return label;
        };
        // Fixed columns; on the large profile the SSID takes whatever width is left.
        constexpr int kFixedW = ui::px(14) + ui::px(26) + ui::px(24) + ui::px(32) + ui::px(40) + ui::px(64);
        constexpr int kGaps = ui::px(4) + 7 * ui::px(2);
        const int name_w = ui::kLarge ? ui::kUi.screen_width - ui::px(4) - kFixedW - kGaps : 88;
        auto* radio = add(ui::px(14), icon_font ? icon_font : font);
        auto* name = add(name_w, font);
        auto* band = add(ui::px(26), font);
        auto* channel = add(ui::px(24), font);
        auto* rssi = add(ui::px(32), font);
        auto* mark = add(ui::px(40), font);
        auto* pmf = add(ui::px(64), font);
        if (header) {
            lv_label_set_text(radio, "");
            lv_label_set_text(name, "SSID");
            lv_label_set_text(band, "GHz");
            // i18n: max 24 px at 12
            view::set_label_text(channel, trc("column", "CH"));
            lv_label_set_text(rssi, "dBm");
            // i18n: max 40 px at 12
            view::set_label_text(mark, tr("Sec"));
            lv_label_set_text(pmf, "PMF");
            lv_obj_set_style_text_color(name, tok.ink_dim, 0);
            lv_obj_set_style_text_color(band, tok.ink_dim, 0);
            lv_obj_set_style_text_color(channel, tok.ink_dim, 0);
            lv_obj_set_style_text_color(rssi, tok.ink_dim, 0);
            lv_obj_set_style_text_color(mark, tok.ink_dim, 0);
            lv_obj_set_style_text_color(pmf, tok.ink_dim, 0);
            lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
            lv_obj_set_style_border_width(row, ui::px(1), 0);
            lv_obj_set_style_border_color(row, tok.rule, 0);
            lv_obj_set_style_border_opa(row, LV_OPA_COVER, 0);
        }
        return std::tuple{row, radio, name, band, channel, rssi, mark, pmf};
    };

    // Large UI: a channel list says which channel it is, in a banner above the columns.
    const int banner_h = (ui::kLarge && list_filter_) ? ui::px(20) : 0;
    if (banner_h) {
        const bool is5 = list_filter_ > 14;
        const int mhz = is5 ? 5000 + 5 * list_filter_ : (list_filter_ == 14 ? 2484 : 2407 + 5 * list_filter_);
        auto* banner = lv_label_create(list_cont_);
        view::set_label_text(banner, sfmt(tr("Channel %d  ·  %s GHz  ·  %d MHz  ·  %d networks"), list_filter_,
                                          is5 ? "5" : "2.4", mhz, count).c_str());
        lv_obj_set_style_text_font(banner, chart_font_ ? chart_font_ : font, 0);
        lv_obj_set_style_text_color(banner, is5 ? lv_color_hex(0x5AC8FA) : lv_color_hex(0xF0B429), 0);
        lv_obj_set_pos(banner, ui::px(4), 0);
    }
    auto* header_host = lv_obj_create(list_cont_);
    lv_obj_remove_style_all(header_host);
    lv_obj_set_size(header_host, ui::kUi.screen_width, ui::px(16));
    lv_obj_set_pos(header_host, 0, banner_h);
    make_col_row(header_host, true);

    if (count == 0) {
        auto* lbl = lv_label_create(list_cont_);
        view::set_label_text(lbl, tr("(no APs yet)"));
        lv_obj_set_style_text_font(lbl, font, 0);
        lv_obj_set_style_text_color(lbl, tok.ink_dim, 0);
        lv_obj_set_pos(lbl, ui::px(8), ui::px(22) + banner_h);
    } else {
        constexpr int kRowH = ui::px(16);
        const int kListTop = ui::px(16) + banner_h;
        const int body_h = plot_h_ - kListTop - ui::px(2);
        const int visible = std::max(1, body_h / kRowH);
        int start = list_sel_ - visible / 2;
        if (start < 0) start = 0;
        if (start > count - visible) start = std::max(0, count - visible);

        auto* list = lv_obj_create(list_cont_);
        lv_obj_remove_style_all(list);
        lv_obj_set_size(list, ui::kUi.screen_width, body_h);
        lv_obj_set_pos(list, 0, kListTop);
        lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(list, 0, 0);
        lv_obj_clear_flag(list, LV_OBJ_FLAG_SCROLLABLE);

        for (int i = 0; i < visible; ++i) {
            const int row = start + i;
            if (row >= count) break;
            const int ap_idx = platform::wifi_ap_index_at_row(st, list_filter_, row);
            if (ap_idx < 0 || ap_idx >= platform::WifiAnalyzerState::kApMax || !st.aps[ap_idx].used) continue;
            const auto& ap = st.aps[ap_idx];
            const bool selected = (row == list_sel_);
            const lv_color_t ink = selected ? tok.ink : tok.ink_dim;

            auto [r, radio, name, band, channel, rssi, mark, pmf] = make_col_row(list, false);
            const bool is5 = ap.channel >= 32;
            lv_label_set_text(radio, view::ICON_CH_WIFI);
            lv_obj_set_style_text_color(radio, is5 ? lv_color_hex(0x5AC8FA) : lv_color_hex(0xF0B429), 0);
            const char* ssid = ap.ssid_len == 0 ? tr("<hidden>") : ap.ssid;
            view::set_label_text(name, ssid);
            lv_obj_set_style_text_color(name, ink, 0);

            lv_label_set_text(band, is5 ? "5" : "2.4");
            lv_obj_set_style_text_color(band, is5 ? lv_color_hex(0x5AC8FA) : lv_color_hex(0xF0B429), 0);

            char chbuf[8];
            std::snprintf(chbuf, sizeof(chbuf), "%u", static_cast<unsigned>(ap.channel));
            lv_label_set_text(channel, chbuf);
            lv_obj_set_style_text_color(channel, is5 ? lv_color_hex(0x5AC8FA) : lv_color_hex(0xF0B429), 0);

            char rbuf[8];
            std::snprintf(rbuf, sizeof(rbuf), "%d", static_cast<int>(ap.rssi));
            lv_label_set_text(rssi, rbuf);
            // Rough proximity colour (same idea as Wardrive).
            long v = ap.rssi;
            if (v < -90) v = -90;
            if (v > -50) v = -50;
            const double t = (v + 90) / 40.0;
            auto lerp = [](int a, int b, double f) { return static_cast<int>(a + (b - a) * f + 0.5); };
            int rr, gg, bb;
            if (t < 0.5) {
                const double f = t / 0.5;
                rr = lerp(0xFF, 0xF4, f);
                gg = lerp(0x5A, 0xD0, f);
                bb = lerp(0x5A, 0x3F, f);
            } else {
                const double f = (t - 0.5) / 0.5;
                rr = lerp(0xF4, 0x3D, f);
                gg = lerp(0xD0, 0xDC, f);
                bb = lerp(0x3F, 0x84, f);
            }
            lv_obj_set_style_text_color(rssi, lv_color_make(static_cast<uint8_t>(rr), static_cast<uint8_t>(gg),
                                                           static_cast<uint8_t>(bb)),
                                       0);

            std::string auth = platform::wifi_ap_auth_label(ap);
            if (auth == "Open") auth = "OPN"; // i18n-ignore: stored value
            else if (auth.rfind("WEP", 0) == 0) auth = "WEP";
            lv_label_set_text(mark, auth.c_str());
            lv_color_t badge = ink;
            if (auth == "OPN") badge = lv_color_hex(0xFF1744); // i18n-ignore: stored value
            else if (auth == "WEP") badge = lv_color_hex(0xFFC400);
            lv_obj_set_style_text_color(mark, badge, 0);

            const char* pmf_txt = platform::wifi_pmf_label(ap.pmf);
            view::set_label_text(pmf, pmf_txt[0] ? tr(pmf_txt) : "—");
            lv_obj_set_style_text_color(pmf, ap.pmf == platform::WifiPmf::None ? lv_color_hex(0xFF1744) : ink, 0);

            lv_obj_set_style_bg_color(r, tok.surface_sel, 0);
            lv_obj_set_style_bg_opa(r, selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
            lv_obj_set_style_border_width(r, ui::px(1), 0);
            lv_obj_set_style_border_color(r, selected ? tok.accent : tok.rule, 0);
            lv_obj_set_style_border_opa(r, LV_OPA_COVER, 0);
            (void)r;
        }
    }
    if (footer_lbl_) {
        if (ui::kLarge && list_filter_ && monitor_)
            view::set_label_text(footer_lbl_, sfmt(tr("channel %d held  Enter detail  Esc channels"), list_filter_).c_str());
        else if (ui::kLarge && list_filter_)
            view::set_label_text(footer_lbl_, sfmt(tr("channel %d  Enter detail  Esc channels"), list_filter_).c_str());
        else
            view::set_label_text(footer_lbl_, list_filter_ ? tr("ch filter  Ent=detail Esc=CH")
                                                           : tr("all APs  Ent=detail Esc=CH"));
    }
}

void WifiAnalyzerScreen::open_ap_list(uint8_t filter_ch) {
    mode_ = Mode::ApList;
    list_filter_ = filter_ch;
    list_sel_ = 0;
    set_strip(kStripAp);
}

void WifiAnalyzerScreen::open_detail(int ap_idx) {
    if (ap_idx < 0) return;
    mode_ = Mode::Detail;
    detail_ap_ = ap_idx;
    if (strip_idx_ != kStripAp) set_strip(kStripAp);
    else {
        sync_focus_lock();
        show_ap_ui();
        refresh_list_ui();
    }
}

// Monitor mode: while one channel's list or one network is open, keep the radio on that channel
// so it is heard all the time instead of 0.4 s per ~10 s hop. Leaving goes back to the K lock or hopping.
void WifiAnalyzerScreen::sync_focus_lock() {
    if (!monitor_) return;
    std::lock_guard<std::mutex> lock(data_mu_);
    uint8_t ch = 0;
    if (strip_idx_ == kStripAp) {
        if (mode_ == Mode::Detail && detail_ap_ >= 0 && detail_ap_ < platform::WifiAnalyzerState::kApMax &&
            state_.aps[detail_ap_].used)
            ch = state_.aps[detail_ap_].channel;
        else if (mode_ == Mode::ApList)
            ch = list_filter_;
    }
    const uint16_t f = ch ? platform::wifi_channel_to_freq(ch) : user_lock_freq_;
    want_lock_freq_ = f;
    state_.lock_freq = f;
    state_.lock_ch = f ? platform::wifi_freq_to_channel(f) : 0;
    data_ready_ = true;
}

void WifiAnalyzerScreen::leave_mode() {
    if (mode_ == Mode::Detail) {
        mode_ = Mode::ApList;
        sync_focus_lock();
        refresh_list_ui();
        update_footer();
        return;
    }
    if (mode_ == Mode::ApList || strip_idx_ == kStripAp) {
        mode_ = Mode::Bars;
        set_strip(kStripCh);
        return;
    }
}

void WifiAnalyzerScreen::export_csv() {
    std::string path, err;
    platform::WifiAnalyzerState st;
    {
        std::lock_guard<std::mutex> lock(data_mu_);
        st = state_;
    }
    if (!platform::wifi_analyzer_export_csv(st, path, err)) {
        std::lock_guard<std::mutex> lock(data_mu_);
        error_msg_ = err;
    } else {
        std::lock_guard<std::mutex> lock(data_mu_);
        status_msg_ = "exported " + path; // i18n-ignore: never shown
        error_msg_.clear();
    }
    data_ready_ = true;
}

bool WifiAnalyzerScreen::handle_key(uint32_t key) {
    // Tab always opens the monitor-adapter menu (any strip).
    if (key == platform::kKeyTab || key == LV_KEY_NEXT) {
        open_analyzer_menu();
        return true;
    }

    // 5/7 only change tabs — never pan inside a section.
    if (key == '5') {
        move_strip(-1);
        return true;
    }
    if (key == '7') {
        move_strip(1);
        return true;
    }

    // Probe tabs: NetInstrument owns Esc / arrows / S / E / K / …
    // Return false for unhandled keys so 4/6/8 still reach the action bar.
    if (on_probe_tab() && inst_) {
        if (inst_->handle_key(key)) {
            sync_strip();
            return true;
        }
        return false;
    }

    // AP detail: scroll + network actions. Arrows stay in this tab.
    if (strip_idx_ == kStripAp && mode_ == Mode::Detail) {
        if (key == LV_KEY_ESC) {
            leave_mode();
            return true;
        }
        if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
            scroll_ap_detail(18);
            return true;
        }
        if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
            scroll_ap_detail(-18);
            return true;
        }
        if (key == LV_KEY_LEFT || key == LV_KEY_RIGHT || ui::cp_arrow(key, 'z') || ui::cp_arrow(key, 'c')) {
            return true;  // consume; do not leave the tab
        }
        if (key == 'n' || key == 'N' || key == LV_KEY_ENTER) {
            open_network_actions_menu();
            return true;
        }
        return true;
    }

    if (key == LV_KEY_ESC) {
        if (strip_idx_ == kStripAp && (mode_ == Mode::Detail || mode_ == Mode::ApList)) {
            leave_mode();
            return true;
        }
        if (strip_idx_ != kStripCh) {
            set_strip(kStripCh);
            return true;
        }
        stop_worker();
        return KvxScreen::handle_key(key);
    }

    if (strip_idx_ == kStripAp) {
        // Left/Right pan a wide list when it overflows; otherwise stay put.
        if (key == LV_KEY_LEFT || ui::cp_arrow(key, 'z')) {
            if (ap_h_scroll_max_ > 0) {
                ap_h_scroll_ = std::max(0, ap_h_scroll_ - 48);
                refresh_list_ui();
            }
            return true;
        }
        if (key == LV_KEY_RIGHT || ui::cp_arrow(key, 'c')) {
            if (ap_h_scroll_max_ > 0) {
                ap_h_scroll_ = std::min(ap_h_scroll_max_, ap_h_scroll_ + 48);
                refresh_list_ui();
            }
            return true;
        }
        if (mode_ == Mode::Detail) return true;
        if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
            list_sel_ = std::max(0, list_sel_ - 1);
            refresh_list_ui();
            return true;
        }
        if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
            list_sel_++;
            refresh_list_ui();
            return true;
        }
        if (key == LV_KEY_ENTER || key == ' ') {
            platform::WifiAnalyzerState st;
            {
                std::lock_guard<std::mutex> lock(data_mu_);
                st = state_;
            }
            const int idx = platform::wifi_ap_index_at_row(st, list_filter_, list_sel_);
            open_detail(idx);
            return true;
        }
        return true;
    }

    // CH (bars): Left/Right step within the band and stop at the ends.
    if (key == LV_KEY_LEFT || ui::cp_arrow(key, 'z')) {
        std::lock_guard<std::mutex> lock(data_mu_);
        const uint8_t band = state_.view_band == 5 ? 5 : 2;
        const int n = platform::wifi_analyzer_bin_count_band(state_, band);
        int nth = 0;
        for (int i = 0; i < n; ++i) {
            const int bi = platform::wifi_analyzer_nth_bin_band(state_, band, i);
            if (bi >= 0 && state_.bins[bi].freq_mhz == state_.nav_freq) {
                nth = i;
                break;
            }
        }
        if (nth > 0) {
            const int bi = platform::wifi_analyzer_nth_bin_band(state_, band, nth - 1);
            if (bi >= 0) {
                state_.nav_ch = state_.bins[bi].channel;
                state_.nav_freq = state_.bins[bi].freq_mhz;
                want_freq_ = state_.nav_freq;
                data_ready_ = true;
            }
        }
        return true;
    }
    if (key == LV_KEY_RIGHT || ui::cp_arrow(key, 'c')) {
        std::lock_guard<std::mutex> lock(data_mu_);
        const uint8_t band = state_.view_band == 5 ? 5 : 2;
        const int n = platform::wifi_analyzer_bin_count_band(state_, band);
        int nth = 0;
        for (int i = 0; i < n; ++i) {
            const int bi = platform::wifi_analyzer_nth_bin_band(state_, band, i);
            if (bi >= 0 && state_.bins[bi].freq_mhz == state_.nav_freq) {
                nth = i;
                break;
            }
        }
        if (nth < n - 1) {
            const int bi = platform::wifi_analyzer_nth_bin_band(state_, band, nth + 1);
            if (bi >= 0) {
                state_.nav_ch = state_.bins[bi].channel;
                state_.nav_freq = state_.bins[bi].freq_mhz;
                want_freq_ = state_.nav_freq;
                data_ready_ = true;
            }
        }
        return true;
    }
    // Up/Down (and B) switch 2.4 ↔ 5 GHz.
    if (key == LV_KEY_UP || key == LV_KEY_DOWN || ui::cp_arrow(key, 'f') || ui::cp_arrow(key, 'x') || key == 'b' || key == 'B') {
        std::lock_guard<std::mutex> lock(data_mu_);
        platform::wifi_analyzer_toggle_band(state_);
        want_freq_ = state_.nav_freq;
        data_ready_ = true;
        return true;
    }
    if (key == LV_KEY_ENTER || key == ' ') {
        uint8_t ch = 1;
        {
            std::lock_guard<std::mutex> lock(data_mu_);
            ch = state_.nav_ch;
        }
        open_ap_list(ch);
        return true;
    }
    if (key == 'l' || key == 'L') {
        open_ap_list(0);
        return true;
    }
    if (key == 'k' || key == 'K') {
        std::lock_guard<std::mutex> lock(data_mu_);
        platform::wifi_analyzer_toggle_lock(state_);
        want_lock_freq_ = state_.lock_freq;
        user_lock_freq_ = state_.lock_freq;
        data_ready_ = true;
        return true;
    }
    if (key == 'e' || key == 'E') {
        export_csv();
        return true;
    }
    return KvxScreen::handle_key(key);
}

const char* WifiAnalyzerScreen::typing_hint() const {
    return (on_probe_tab() && inst_) ? inst_->typing_hint() : nullptr;
}

std::array<view::widgets::ActionSlot, 5> WifiAnalyzerScreen::nav_actions() {
    // 4 back · 5 left tab · 6 ok · 7 right tab · 8 home (save prompt if scans)
    return {{
        {view::ICON_ARROW_BACK,
         [this]() {
             if (on_probe_tab() && inst_) {
                 inst_->handle_back();
                 sync_strip();
                 return;
             }
             if (strip_idx_ == kStripAp && mode_ != Mode::Bars) {
                 leave_mode();
                 return;
             }
             if (strip_idx_ != kStripCh) {
                 set_strip(kStripCh);
                 return;
             }
             if (inst_ && inst_->has_scans()) {
                 set_strip(kStripProbe0);
                 inst_->request_exit(NetInstrument::ExitDest::Back);
                 return;
             }
             stop_worker();
             view_model().go_back();
         }},
        {view::ICON_ARROW_LEFT, [this]() { move_strip(-1); }},
        {view::ICON_CHECK,
         [this]() {
             if (on_probe_tab() && inst_) {
                 inst_->nav_check();
                 sync_strip();
                 return;
             }
             if (strip_idx_ == kStripAp && mode_ == Mode::Detail) {
                 open_network_actions_menu();
                 return;
             }
             if (strip_idx_ == kStripCh) {
                 uint8_t ch = 1;
                 {
                     std::lock_guard<std::mutex> lock(data_mu_);
                     ch = state_.nav_ch;
                 }
                 open_ap_list(ch);
             } else if (strip_idx_ == kStripAp && mode_ == Mode::ApList) {
                 platform::WifiAnalyzerState st;
                 {
                     std::lock_guard<std::mutex> lock(data_mu_);
                     st = state_;
                 }
                 open_detail(platform::wifi_ap_index_at_row(st, list_filter_, list_sel_));
             }
         }},
        {view::ICON_ARROW_RIGHT, [this]() { move_strip(1); }},
        {view::ICON_HOUSE,
         [this]() {
             if (inst_ && inst_->has_scans()) {
                 if (!on_probe_tab()) set_strip(kStripProbe0);
                 inst_->request_exit(NetInstrument::ExitDest::Home);
                 return;
             }
             stop_worker();
             view_model().go_home();
         }},
    }};
}

void WifiAnalyzerScreen::build_scan_modal() {
    const auto tok = tokens();
    scan_modal_ = lv_obj_create(root());
    lv_obj_remove_style_all(scan_modal_);
    lv_obj_set_size(scan_modal_, ui::px(150), ui::px(72));
    lv_obj_center(scan_modal_);
    lv_obj_set_style_radius(scan_modal_, ui::px(10), 0);
    lv_obj_set_style_bg_color(scan_modal_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scan_modal_, LV_OPA_80, 0);
    lv_obj_set_style_border_color(scan_modal_, tok.accent, 0);
    lv_obj_set_style_border_width(scan_modal_, ui::px(1), 0);
    lv_obj_clear_flag(scan_modal_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(scan_modal_, LV_OBJ_FLAG_HIDDEN);

    auto* icon_font = assets().load_font("Phosphor-Fill.ttf", 22);
    scan_modal_icon_ = lv_label_create(scan_modal_);
    lv_label_set_text(scan_modal_icon_, view::ICON_CH_WIFI);
    if (icon_font) lv_obj_set_style_text_font(scan_modal_icon_, icon_font, 0);
    lv_obj_set_style_text_color(scan_modal_icon_, tok.accent, 0);
    lv_obj_align(scan_modal_icon_, LV_ALIGN_TOP_MID, 0, ui::px(8));

    auto* font = assets().load_standard_font(13);
    scan_modal_lbl_ = lv_label_create(scan_modal_);
    view::set_label_text(scan_modal_lbl_, tr("Scanning…"));
    if (font) lv_obj_set_style_text_font(scan_modal_lbl_, font, 0);
    lv_obj_set_style_text_color(scan_modal_lbl_, tok.ink, 0);
    lv_obj_align(scan_modal_lbl_, LV_ALIGN_BOTTOM_MID, 0, -ui::px(10));
}

void WifiAnalyzerScreen::scan_anim_cb(lv_timer_t* t) {
    auto* self = static_cast<WifiAnalyzerScreen*>(lv_timer_get_user_data(t));
    if (!self || !self->scan_modal_visible_) return;
    self->scan_anim_tick_ = (self->scan_anim_tick_ + 1) % 4;
    static const char* dots[] = {"", ".", "..", "..."};
    // i18n: max 130 px at 13
    if (self->scan_modal_lbl_)
        view::set_label_text(self->scan_modal_lbl_, (std::string(tr("Scanning")) + dots[self->scan_anim_tick_]).c_str());
    if (self->scan_modal_icon_) {
        // Subtle opacity pulse on the icon.
        const lv_opa_t opa = (self->scan_anim_tick_ % 2 == 0) ? LV_OPA_COVER : LV_OPA_70;
        lv_obj_set_style_text_opa(self->scan_modal_icon_, opa, 0);
    }
}

void WifiAnalyzerScreen::show_scan_modal(const char* text) {
    if (!scan_modal_) return;
    scan_modal_visible_ = true;
    scan_anim_tick_ = 0;
    if (scan_modal_lbl_) view::set_label_text(scan_modal_lbl_, text);
    lv_obj_clear_flag(scan_modal_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(scan_modal_);
    if (!scan_anim_timer_) {
        scan_anim_timer_ = lv_timer_create(scan_anim_cb, 280, this);
    } else {
        lv_timer_resume(scan_anim_timer_);
        lv_timer_reset(scan_anim_timer_);
    }
}

void WifiAnalyzerScreen::hide_scan_modal() {
    scan_modal_visible_ = false;
    if (scan_anim_timer_) lv_timer_pause(scan_anim_timer_);
    if (scan_modal_) lv_obj_add_flag(scan_modal_, LV_OBJ_FLAG_HIDDEN);
    if (scan_modal_icon_) lv_obj_set_style_text_opa(scan_modal_icon_, LV_OPA_COVER, 0);
}

void WifiAnalyzerScreen::set_scan_busy(bool busy) {
    if (busy) {
        initial_scan_pending_ = false;
        show_scan_modal(tr("Scanning…"));
    } else if (!initial_scan_pending_) {
        hide_scan_modal();
    }
}

void WifiAnalyzerScreen::scroll_ap_detail(int dy) {
    if (!detail_scroll_ || !lv_obj_is_valid(detail_scroll_)) return;
    lv_obj_scroll_by(detail_scroll_, 0, dy, LV_ANIM_OFF);
}

void WifiAnalyzerScreen::select_monitor_iface(const std::string& ifname) {
    platform::save_monitor_iface(ifname);
    {
        std::lock_guard<std::mutex> lock(data_mu_);
        status_msg_ = platform::monitor_iface_is_onboard(ifname) ? "onboard scan" // i18n-ignore: never shown
                                                                : ("monitor " + ifname); // i18n-ignore: never shown
        error_msg_.clear();
        data_ready_ = true;
    }
    start_worker();
    show_scan_modal(platform::monitor_iface_is_onboard(ifname) ? tr("Scanning…") : tr("Monitor…"));
    initial_scan_pending_ = true;
}

void WifiAnalyzerScreen::open_analyzer_menu() {
    std::vector<view::widgets::ContextAction> acts;
    const std::string saved = platform::load_monitor_iface();
    const bool onboard = platform::monitor_iface_is_onboard(saved);

    // i18n: max 158 px at 14
    acts.push_back({std::string(onboard ? "* " : "") + tr("Onboard Wi-Fi (nmcli)"),
                    view::ICON_WIFI_HIGH, [this]() { select_monitor_iface("onboard"); }});

    std::string err;
    const auto list = platform::list_monitor_ifaces(err);
    bool any_usb = false;
    for (const auto& row : list) {
        if (!row.selectable) continue;
        any_usb = true;
        std::string label = row.ifname;
        if (!row.usb_product.empty()) label += "  " + row.usb_product;
        else if (!row.driver.empty()) label += "  [" + row.driver + "]";
        if (!onboard && row.ifname == saved) label = "* " + label;
        const std::string ifname = row.ifname;
        acts.push_back({label, view::ICON_CH_USB,
                        [this, ifname]() { select_monitor_iface(ifname); }});
    }
    if (!any_usb) {
        // i18n: max 168 px at 14
        acts.push_back({err.empty() ? tr("No USB monitor stick found") : err, nullptr, []() {}, false,
                        false});
    }
    // i18n: max 168 px at 14
    acts.push_back({tr("Restart capture"), view::ICON_PLAY, [this]() {
                        start_worker();
                        show_scan_modal(tr("Restarting…"));
                        initial_scan_pending_ = true;
                    }});
    // i18n: max 168 px at 14
    acts.push_back({tr("Export CSV"), nullptr, [this]() { export_csv(); }});
    open_context_menu(tr("Monitor adapter"), std::move(acts));
}

void WifiAnalyzerScreen::open_network_actions_menu() {
    std::vector<view::widgets::ContextAction> acts;
    const platform::WifiLinkInfo link = platform::wifi_active_link();
    const bool associated = link.associated && !link.ssid.empty();

    // i18n: max 168 px at 14
    acts.push_back({tr("Connect…"), view::ICON_WIFI_HIGH,
                    [this]() { view_model().open_tool(model::ToolId::WifiConnect); }});
    // i18n: max 168 px at 14
    acts.push_back({tr("Disconnect"), view::ICON_WIFI_OFF,
                    [this]() {
                        if (!platform::wifi_active_link().associated) {
                            show_toast(tr("Not connected"));
                            return;
                        }
                        view_model().open_tool(model::ToolId::WifiDisconnect, "now");
                    },
                    false, associated});
    if (mode_ == Mode::Detail && detail_ap_ >= 0) {
        platform::WifiAnalyzerState st;
        {
            std::lock_guard<std::mutex> lock(data_mu_);
            st = state_;
        }
        if (detail_ap_ < platform::WifiAnalyzerState::kApMax && st.aps[detail_ap_].used &&
            st.aps[detail_ap_].ssid_len > 0) {
            const std::string ssid(st.aps[detail_ap_].ssid, st.aps[detail_ap_].ssid_len);
            const bool open_net =
                platform::wifi_ap_auth_label(st.aps[detail_ap_]) == "Open"; // i18n-ignore: stored value
            const bool known =
                !open_net && !platform::wifi_saved_connection_name(ssid).empty();
            acts.insert(acts.begin(),
                        {sfmt(tr("Connect to \"%s\""), ssid.c_str()), view::ICON_WIFI_HIGH,
                         [this, ssid, open_net, known]() {
                             view_model().open_tool(
                                 model::ToolId::WifiConnect,
                                 (open_net || known) ? ("open:" + ssid) : ("psk:" + ssid));
                         }});
            if (!open_net) {
                acts.insert(acts.begin() + 1,
                            {sfmt(tr("Enter password for \"%s\"…"), ssid.c_str()), view::ICON_MENU_PASSGEN,
                             [this, ssid]() {
                                 view_model().open_tool(model::ToolId::WifiConnect, "psk:" + ssid);
                             }});
            }
        }
    }
    open_context_menu(tr("Network Actions"), std::move(acts));
}

} // namespace screen

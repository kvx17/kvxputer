#include "map_screen.h"

#include "asset_manager.h"
#include "device_status.h"
#include "map_gateway.h"
#include "map_layer.h"
#include "map_limits.h"
#include "map_wardrive_layer.h"
#include "theme.h"
#include "ui_const.h"
#include "user_paths.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>

namespace screen {
namespace {

namespace fs = std::filesystem;
constexpr int kTile = 256;

uint16_t pack565(uint8_t r, uint8_t g, uint8_t b) { return tools::map_rgb565(r, g, b); }

void put_px(uint8_t* data, int stride, int w, int h, int x, int y, uint16_t c) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    reinterpret_cast<uint16_t*>(data + y * stride)[x] = c;
}

void line(uint8_t* data, int stride, int w, int h, int x0, int y0, int x1, int y1, uint16_t c) {
    int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        put_px(data, stride, w, h, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void disc(uint8_t* data, int stride, int w, int h, int cx, int cy, int r, uint16_t c) {
    for (int y = -r; y <= r; ++y)
        for (int x = -r; x <= r; ++x)
            if (x * x + y * y <= r * r) put_px(data, stride, w, h, cx + x, cy + y, c);
}

void ring(uint8_t* data, int stride, int w, int h, int cx, int cy, int r, uint16_t c) {
    constexpr float kPi = 3.14159265f;
    for (int a = 0; a < 360; a += 3)
        put_px(data, stride, w, h, cx + static_cast<int>(r * std::cos(a * kPi / 180.f)),
               cy + static_cast<int>(r * std::sin(a * kPi / 180.f)), c);
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string read_cfg(const std::string& name) {
    std::ifstream in(fs::path(tools::maps_config_dir()) / name);
    if (!in) return {};
    std::string s;
    std::getline(in, s);
    return trim(s);
}

void write_cfg(const std::string& name, const std::string& v) {
    std::ofstream out(fs::path(tools::maps_config_dir()) / name, std::ios::trunc);
    if (out) out << v << '\n';
}

const char* fix_mode_str(platform::GpsFixMode m) {
    switch (m) {
    case platform::GpsFixMode::Fix2D: return "2D";
    case platform::GpsFixMode::Fix3D: return "3D";
    default: return "none";
    }
}

} // namespace

MapScreen::MapScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    ensure_dirs();
    load_settings();
    resolver_.set_packs_dir(tools::maps_packs_dir());
    resolver_.set_online_cache_dir(tools::maps_online_cache_dir());
    resolver_.reload_packs();
    places_ = tools::map_places_load(tools::maps_places_path());
    pack_names_ = tools::map_pack_names_load(tools::maps_packs_dir());
    {
        const auto bundled_names = tools::map_pack_names_load(tools::maps_bundled_packs_dir());
        pack_names_.insert(pack_names_.end(), bundled_names.begin(), bundled_names.end());
    }
    tools::map_layer_set_provider(&tools::map_wardrive_layers_provider);
    refresh_layers();
    init();
}

MapScreen::~MapScreen() {
    fetch_stop_ = true;
    if (fetch_thr_.joinable()) fetch_thr_.join();
    if (pack_job_thr_.joinable()) pack_job_thr_.join();
    stop_gps();
    save_last_view();
    if (timer_) lv_timer_delete(timer_);
    if (overlay_ && lv_obj_is_valid(overlay_)) lv_obj_delete(overlay_);
    if (canvas_ && lv_obj_is_valid(canvas_)) lv_obj_delete(canvas_);
    if (draw_) lv_draw_buf_destroy(draw_);
}

void MapScreen::refresh_layers() {
    layers_ = tools::map_layers();
    for (auto& layer : layers_) {
        if (layer.id == "wardrive") layer.visible = wardrive_visible_;
    }
}

const tools::MapLayerPoint* MapScreen::selected_layer_point() const {
    if (selected_layer_ < 0 || selected_point_ < 0) return nullptr;
    if (selected_layer_ >= static_cast<int>(layers_.size())) return nullptr;
    const auto& layer = layers_[static_cast<size_t>(selected_layer_)];
    if (selected_point_ >= static_cast<int>(layer.points.size())) return nullptr;
    return &layer.points[static_cast<size_t>(selected_point_)];
}

bool MapScreen::select_nearest_layer_point() {
    constexpr int kMagnetPx = 28;
    const int cx = cw_ / 2, cy = ch_ / 2;
    double cpx = 0, cpy = 0;
    tools::lonlat_to_pixel(center_lon_, center_lat_, zoom_, cpx, cpy);
    const double origin_x = cpx - cw_ / 2.0;
    const double origin_y = cpy - ch_ / 2.0;
    int best_l = -1, best_p = -1;
    int best_d2 = kMagnetPx * kMagnetPx;
    for (size_t li = 0; li < layers_.size(); ++li) {
        if (!layers_[li].visible) continue;
        for (size_t pi = 0; pi < layers_[li].points.size(); ++pi) {
            const auto& pt = layers_[li].points[pi];
            double px = 0, py = 0;
            tools::lonlat_to_pixel(pt.lon, pt.lat, zoom_, px, py);
            const int sx = static_cast<int>(std::lround(px - origin_x));
            const int sy = static_cast<int>(std::lround(py - origin_y));
            const int dx = sx - cx, dy = sy - cy;
            const int d2 = dx * dx + dy * dy;
            if (d2 <= best_d2) {
                best_d2 = d2;
                best_l = static_cast<int>(li);
                best_p = static_cast<int>(pi);
            }
        }
    }
    selected_layer_ = best_l;
    selected_point_ = best_p;
    return best_l >= 0;
}

void MapScreen::start_pack_download(const std::string& url) {
    if (pack_job_thr_.joinable()) {
        show_toast("Pack job busy");
        return;
    }
    std::string name = "download.mbtiles";
    const auto slash = url.find_last_of('/');
    if (slash != std::string::npos && slash + 1 < url.size()) {
        name = url.substr(slash + 1);
        const auto q = name.find('?');
        if (q != std::string::npos) name = name.substr(0, q);
    }
    if (name.size() < 8 || name.find(".mbtiles") == std::string::npos) name += ".mbtiles";
    const std::string dest = (fs::path(tools::maps_packs_dir()) / name).string();
    pack_job_done_ = false;
    show_toast("Downloading pack…");
    pack_job_thr_ = std::thread([this, url, dest] {
        std::string err;
        const bool ok = platform::map_gateway().download_pack(url, dest, 0, err, nullptr);
        std::lock_guard<std::mutex> lock(pack_job_mu_);
        pack_job_ok_ = ok;
        pack_job_msg_ = ok ? "Pack downloaded" : (err.empty() ? "Download failed" : err);
        pack_job_done_ = true;
    });
}

void MapScreen::freeze_view_as_pack() {
    if (pack_job_thr_.joinable()) {
        show_toast("Pack job busy");
        return;
    }
    double cpx = 0, cpy = 0;
    tools::lonlat_to_pixel(center_lon_, center_lat_, zoom_, cpx, cpy);
    const double origin_x = cpx - cw_ / 2.0;
    const double origin_y = cpy - ch_ / 2.0;
    double lon0 = 0, lat0 = 0, lon1 = 0, lat1 = 0;
    tools::pixel_to_lonlat(origin_x, origin_y, zoom_, lon0, lat0);
    tools::pixel_to_lonlat(origin_x + cw_, origin_y + ch_, zoom_, lon1, lat1);
    const double west = std::min(lon0, lon1);
    const double east = std::max(lon0, lon1);
    const double south = std::min(lat0, lat1);
    const double north = std::max(lat0, lat1);
    const int max_z = std::clamp(zoom_, 0, 18);
    const int min_z = std::max(0, max_z - 4);
    char fname[64];
    std::snprintf(fname, sizeof(fname), "view_%lld.mbtiles", static_cast<long long>(std::time(nullptr)));
    const std::string dest = (fs::path(tools::maps_packs_dir()) / fname).string();
    pack_job_done_ = false;
    show_toast("Saving pack…");
    pack_job_thr_ = std::thread([this, dest, west, south, east, north, min_z, max_z] {
        std::string err;
        const bool ok = resolver_.write_pack_from_online_cache(dest, "View freeze", west, south, east,
                                                              north, min_z, max_z, err);
        std::lock_guard<std::mutex> lock(pack_job_mu_);
        pack_job_ok_ = ok;
        pack_job_msg_ = ok ? "Pack saved from cache" : (err.empty() ? "Freeze failed" : err);
        pack_job_done_ = true;
    });
}

void MapScreen::ensure_dirs() {
    (void)tools::maps_data_dir();
    (void)tools::maps_config_dir();
    (void)tools::maps_packs_dir();
    (void)tools::maps_online_cache_dir();
    (void)tools::maps_tracks_dir();
}

void MapScreen::load_settings() {
    const auto th = read_cfg("theme.txt");
    if (th == "day") theme_ = Theme::Day;
    else if (th == "contrast") theme_ = Theme::Contrast;
    else theme_ = Theme::Night;
    const auto u = read_cfg("units.txt");
    units_ = (u == "imperial") ? Units::Imperial : Units::Metric;
    const auto c = read_cfg("coord.txt");
    coord_fmt_ = (c == "dms") ? CoordFmt::Dms : CoordFmt::Decimal;
    const auto o = read_cfg("online.txt");
    if (o == "off") online_ = OnlineMode::Off;
    else if (o == "always") online_ = OnlineMode::Always;
    else online_ = OnlineMode::Wifi;
    const auto lv = read_cfg("last_view.txt");
    double lat = 0, lon = 0;
    int z = 12;
    if (std::sscanf(lv.c_str(), "%lf %lf %d", &lat, &lon, &z) == 3) {
        center_lat_ = lat;
        center_lon_ = lon;
        zoom_ = std::clamp(z, 0, 18);
    }
    const auto lf = read_cfg("last_fix.txt");
    {
        double a = 0, b = 0;
        long long t = 0;
        if (std::sscanf(lf.c_str(), "%lf %lf %lld", &a, &b, &t) >= 2) {
            last_fix_lat_ = a;
            last_fix_lon_ = b;
            last_fix_unix_ = t;
            have_last_fix_ = true;
        }
    }
}

void MapScreen::save_settings() {
    write_cfg("theme.txt", theme_ == Theme::Day ? "day" : theme_ == Theme::Contrast ? "contrast" : "night");
    write_cfg("units.txt", units_ == Units::Imperial ? "imperial" : "metric");
    write_cfg("coord.txt", coord_fmt_ == CoordFmt::Dms ? "dms" : "decimal");
    write_cfg("online.txt", online_ == OnlineMode::Off ? "off" : online_ == OnlineMode::Always ? "always" : "wifi");
}

void MapScreen::save_last_view() {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%.6f %.6f %d", center_lat_, center_lon_, zoom_);
    write_cfg("last_view.txt", buf);
    if (have_last_fix_) {
        std::snprintf(buf, sizeof(buf), "%.6f %.6f %lld", last_fix_lat_, last_fix_lon_,
                      static_cast<long long>(last_fix_unix_));
        write_cfg("last_fix.txt", buf);
    }
    save_settings();
}

void MapScreen::build() {
    auto* root = content();
    font_ = assets().load_standard_font(12);
    small_font_ = assets().load_standard_font(10);
    apply_theme_colors();

    cw_ = view::kScreenWidth;
    ch_ = view::kContentHeight;
    draw_ = lv_draw_buf_create(cw_, ch_, LV_COLOR_FORMAT_RGB565, 0);
    if (draw_ && draw_->data) {
        stride_ = static_cast<int>(draw_->header.stride);
        canvas_ = lv_canvas_create(root);
        lv_canvas_set_draw_buf(canvas_, draw_);
        lv_obj_set_pos(canvas_, 0, 0);
        lv_obj_remove_flag(canvas_, LV_OBJ_FLAG_SCROLLABLE);
    }

    status_lbl_ = lv_label_create(root);
    lv_obj_set_style_text_font(status_lbl_, small_font_ ? small_font_ : &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(status_lbl_, lv_color_hex(0xe6e6e6), 0);
    lv_obj_align(status_lbl_, LV_ALIGN_TOP_RIGHT, -4, 2);
    lv_label_set_text(status_lbl_, "");

    overlay_ = lv_obj_create(root);
    lv_obj_remove_style_all(overlay_);
    lv_obj_set_size(overlay_, cw_, ch_);
    lv_obj_set_pos(overlay_, 0, 0);
    lv_obj_add_flag(overlay_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(overlay_, lv_color_hex(0x101014), 0);
    lv_obj_set_style_bg_opa(overlay_, LV_OPA_COVER, 0);

    timer_ = lv_timer_create(timer_cb, 200, this);
    fetch_stop_ = false;
    fetch_thr_ = std::thread([this] { fetch_loop(); });

    if (!resolver_.has_packs()) {
        panel_ = Panel::Onboarding;
        stack_.clear();
    } else {
        panel_ = Panel::Map;
    }
    show_panel(panel_);
    need_redraw_ = true;
}

void MapScreen::on_shown() { start_gps(); }

void MapScreen::timer_cb(lv_timer_t* t) {
    auto* self = static_cast<MapScreen*>(lv_timer_get_user_data(t));
    if (self) self->on_timer();
}

void MapScreen::on_timer() {
    // GPS poll
    if (gps_ && gps_->running()) {
        const auto st = gps_->state();
        if (st.valid) {
            last_fix_lat_ = st.lat;
            last_fix_lon_ = st.lon;
            last_fix_unix_ = static_cast<int64_t>(std::time(nullptr));
            have_last_fix_ = true;
            if (follow_) {
                center_lat_ = st.lat;
                center_lon_ = st.lon;
                need_redraw_ = true;
            }
            if (tracking_ && (track_.empty() ||
                              tools::map_haversine_m(track_.back().lat, track_.back().lon, st.lat, st.lon) > 3.0)) {
                tools::MapTrackPoint pt;
                pt.lat = st.lat;
                pt.lon = st.lon;
                pt.alt_m = st.alt_m;
                pt.time = last_fix_unix_;
                track_.push_back(pt);
                need_redraw_ = true;
            }
        }
    }
    const auto bat = platform::read_device_status();
    low_battery_slow_ = bat.battery_present && bat.battery_percent >= 0 && bat.battery_percent <= 15;

    // Online mode → resolver
    bool allow = false;
    if (platform::map_limits::kOnlineMapAccess && online_ != OnlineMode::Off &&
        !platform::map_gateway().online_tiles_blocked()) {
        if (online_ == OnlineMode::Always) allow = true;
        else if (online_ == OnlineMode::Wifi && bat.wifi_connected) allow = true;
    }
    platform::map_gateway().set_user_online(allow);
    resolver_.set_online_fetch(allow);

    const uint32_t period = low_battery_slow_ ? 500 : 200;
    if (timer_) lv_timer_set_period(timer_, period);

    if (pack_job_done_) {
        std::string msg;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(pack_job_mu_);
            msg = pack_job_msg_;
            ok = pack_job_ok_;
            pack_job_done_ = false;
        }
        if (pack_job_thr_.joinable()) pack_job_thr_.join();
        if (ok) {
            resolver_.reload_packs();
            need_redraw_ = true;
            if (panel_ == Panel::Packs || panel_ == Panel::Onboarding) rebuild_panel_ui();
        }
        show_toast(msg);
    }

    if (panel_ == Panel::Map && need_redraw_) {
        draw_map();
        need_redraw_ = false;
    }
    if (panel_ == Panel::Map && allow) {
        const uint32_t idle = lv_tick_elaps(last_move_ms_);
        if (idle >= static_cast<uint32_t>(platform::map_limits::kOsmTileIdleDebounceMs))
            request_visible_tiles();
    }
    if (panel_ == Panel::Gps) rebuild_panel_ui();
}

void MapScreen::apply_theme_colors() {
    // Canvas themes are painted in draw_map; overlay uses dark card.
}

void MapScreen::start_gps() {
    if (gps_started_) return;
    gps_ = std::make_unique<platform::GpsSession>();
    std::string err;
    // Prefer existing GPS config files.
    const std::string src = trim([&] {
        std::ifstream in(fs::path(tools::config_dir()) / "gps" / "source.txt");
        std::string s;
        if (in) std::getline(in, s);
        return s;
    }());
    const std::string tty = trim([&] {
        std::ifstream in(fs::path(tools::config_dir()) / "gps" / "nmea_tty.txt");
        std::string s;
        if (in) std::getline(in, s);
        return s.empty() ? std::string("/dev/serial0") : s;
    }());
    int baud = 115200;
    {
        std::ifstream in(fs::path(tools::config_dir()) / "gps" / "baud.txt");
        std::string s;
        if (in && std::getline(in, s)) baud = std::atoi(s.c_str());
        if (baud <= 0) baud = 115200;
    }
    const auto hardware = platform::gps_hardware_from_string(trim([&] {
        std::ifstream in(fs::path(tools::config_dir()) / "gps" / "hardware.txt");
        std::string s;
        if (in) std::getline(in, s);
        return s.empty() ? std::string("unit_v11") : s;
    }()));
    const auto source = platform::gps_source_from_string(src.empty() ? "auto" : src);
    if (gps_->start(source, tty, baud, err, hardware)) gps_started_ = true;
}

void MapScreen::stop_gps() {
    if (gps_) {
        gps_->stop();
        gps_.reset();
    }
    gps_started_ = false;
}

void MapScreen::push_panel(Panel p) {
    if (panel_ != p) stack_.push_back(panel_);
    show_panel(p);
}

void MapScreen::pop_panel() {
    if (stack_.empty()) {
        save_last_view();
        view_model().go_back();
        return;
    }
    const Panel p = stack_.back();
    stack_.pop_back();
    show_panel(p);
}

void MapScreen::show_panel(Panel p) {
    panel_ = p;
    typing_ = (p == Panel::Goto || p == Panel::SavePlace ||
               (p == Panel::Places && !place_filter_.empty()) || p == Panel::Packs);
    if (p == Panel::Map) {
        if (overlay_) lv_obj_add_flag(overlay_, LV_OBJ_FLAG_HIDDEN);
        if (canvas_) lv_obj_clear_flag(canvas_, LV_OBJ_FLAG_HIDDEN);
        need_redraw_ = true;
    } else {
        if (canvas_) lv_obj_add_flag(canvas_, LV_OBJ_FLAG_HIDDEN);
        if (overlay_) lv_obj_clear_flag(overlay_, LV_OBJ_FLAG_HIDDEN);
        rebuild_panel_ui();
    }
    rebuild_action_bar();
}

std::string MapScreen::format_coords(double lat, double lon) const {
    return coord_fmt_ == CoordFmt::Dms ? tools::format_coord_dms(lat, lon)
                                       : tools::format_coord_decimal(lat, lon);
}

std::string MapScreen::format_distance(double m) const {
    char buf[48];
    if (units_ == Units::Imperial) {
        const double mi = m / 1609.344;
        if (mi < 0.1)
            std::snprintf(buf, sizeof(buf), "%.0f ft", m * 3.28084);
        else
            std::snprintf(buf, sizeof(buf), "%.2f mi", mi);
    } else {
        if (m < 1000)
            std::snprintf(buf, sizeof(buf), "%.0f m", m);
        else
            std::snprintf(buf, sizeof(buf), "%.2f km", m / 1000.0);
    }
    return buf;
}

void MapScreen::draw_map() {
    if (!draw_ || !draw_->data) return;
    auto* data = draw_->data;
    resolver_.clear_online_flag();

    uint8_t bg_r = 40, bg_g = 44, bg_b = 52;
    uint8_t fg_r = 230, fg_g = 230, fg_b = 230;
    uint8_t acc_r = 99, acc_g = 226, acc_b = 183;
    if (theme_ == Theme::Day) {
        bg_r = 220;
        bg_g = 224;
        bg_b = 230;
        fg_r = 20;
        fg_g = 24;
        fg_b = 28;
        acc_r = 24;
        acc_g = 160;
        acc_b = 88;
    } else if (theme_ == Theme::Contrast) {
        bg_r = 0;
        bg_g = 0;
        bg_b = 0;
        fg_r = 255;
        fg_g = 255;
        fg_b = 0;
        acc_r = 255;
        acc_g = 255;
        acc_b = 255;
    }
    const uint16_t bg = pack565(bg_r, bg_g, bg_b);
    const uint16_t fg = pack565(fg_r, fg_g, fg_b);
    const uint16_t acc = pack565(acc_r, acc_g, acc_b);

    double cpx = 0, cpy = 0;
    tools::lonlat_to_pixel(center_lon_, center_lat_, zoom_, cpx, cpy);
    const double origin_x = cpx - cw_ / 2.0;
    const double origin_y = cpy - ch_ / 2.0;

    const int z = zoom_;
    const int tx0 = static_cast<int>(std::floor(origin_x / kTile));
    const int ty0 = static_cast<int>(std::floor(origin_y / kTile));
    const int tx1 = static_cast<int>(std::floor((origin_x + cw_) / kTile));
    const int ty1 = static_cast<int>(std::floor((origin_y + ch_) / kTile));

    bool any_missing = false;
    for (int ty = ty0; ty <= ty1; ++ty) {
        for (int tx = tx0; tx <= tx1; ++tx) {
            tools::MapTileKey key{z, tx, ty};
            bool need = false;
            auto tile = resolver_.resolve(key, &need);
            if (need) any_missing = true;
            const int dx = static_cast<int>(std::floor(tx * kTile - origin_x));
            const int dy = static_cast<int>(std::floor(ty * kTile - origin_y));
            for (int py = 0; py < kTile; ++py) {
                const int sy = dy + py;
                if (sy < 0 || sy >= ch_) continue;
                for (int px = 0; px < kTile; ++px) {
                    const int sx = dx + px;
                    if (sx < 0 || sx >= cw_) continue;
                    const uint16_t c =
                        tile.rgb565.empty() ? bg : tile.rgb565[static_cast<size_t>(py * kTile + px)];
                    put_px(data, stride_, cw_, ch_, sx, sy, c);
                }
            }
        }
    }

    auto world_to_screen = [&](double lat, double lon, int& sx, int& sy) {
        double px = 0, py = 0;
        tools::lonlat_to_pixel(lon, lat, z, px, py);
        sx = static_cast<int>(std::lround(px - origin_x));
        sy = static_cast<int>(std::lround(py - origin_y));
    };

    // Track
    if (track_.size() >= 2) {
        for (size_t i = 1; i < track_.size(); ++i) {
            int x0, y0, x1, y1;
            world_to_screen(track_[i - 1].lat, track_[i - 1].lon, x0, y0);
            world_to_screen(track_[i].lat, track_[i].lon, x1, y1);
            line(data, stride_, cw_, ch_, x0, y0, x1, y1, pack565(255, 120, 40));
        }
    }

    // Navigate line
    if (navigate_place_ >= 0 && navigate_place_ < static_cast<int>(places_.size()) && have_last_fix_) {
        int x0, y0, x1, y1;
        world_to_screen(last_fix_lat_, last_fix_lon_, x0, y0);
        world_to_screen(places_[static_cast<size_t>(navigate_place_)].lat,
                        places_[static_cast<size_t>(navigate_place_)].lon, x1, y1);
        line(data, stride_, cw_, ch_, x0, y0, x1, y1, pack565(80, 160, 255));
    }

    // Measure
    if (measure_have_a_) {
        int x0, y0;
        world_to_screen(measure_alat_, measure_alon_, x0, y0);
        disc(data, stride_, cw_, ch_, x0, y0, 3, acc);
        if (measure_armed_ || (measure_blat_ != 0 || measure_blon_ != 0)) {
            int x1, y1;
            const double blat = measure_armed_ ? center_lat_ : measure_blat_;
            const double blon = measure_armed_ ? center_lon_ : measure_blon_;
            world_to_screen(blat, blon, x1, y1);
            line(data, stride_, cw_, ch_, x0, y0, x1, y1, fg);
            disc(data, stride_, cw_, ch_, x1, y1, 3, fg);
        }
    }

    // Places
    for (size_t i = 0; i < places_.size(); ++i) {
        int sx, sy;
        world_to_screen(places_[i].lat, places_[i].lon, sx, sy);
        disc(data, stride_, cw_, ch_, sx, sy, places_[i].pinned ? 4 : 3,
             pack565(255, 200, 40));
    }

    // Layers (magnet targets: ring + disc so crosshair can snap with Enter)
    for (size_t li = 0; li < layers_.size(); ++li) {
        const auto& layer = layers_[li];
        if (!layer.visible) continue;
        for (size_t pi = 0; pi < layer.points.size(); ++pi) {
            const auto& pt = layer.points[pi];
            int sx, sy;
            world_to_screen(pt.lat, pt.lon, sx, sy);
            const uint8_t r = static_cast<uint8_t>((pt.color_rgb >> 16) & 0xff);
            const uint8_t g = static_cast<uint8_t>((pt.color_rgb >> 8) & 0xff);
            const uint8_t b = static_cast<uint8_t>(pt.color_rgb & 0xff);
            const bool sel = selected_layer_ == static_cast<int>(li) &&
                             selected_point_ == static_cast<int>(pi);
            const uint16_t fill = pack565(r, g, b);
            ring(data, stride_, cw_, ch_, sx, sy, sel ? 8 : 5, sel ? pack565(255, 255, 255) : fill);
            disc(data, stride_, cw_, ch_, sx, sy, sel ? 4 : 3, fill);
            // Magnet "stem" toward bottom for grab affordance
            line(data, stride_, cw_, ch_, sx, sy + (sel ? 4 : 3), sx, sy + (sel ? 10 : 8), fill);
        }
    }

    // GPS marker
    if (have_last_fix_) {
        int sx, sy;
        world_to_screen(last_fix_lat_, last_fix_lon_, sx, sy);
        bool live = false;
        double hdop = -1, course = -1, speed = 0;
        if (gps_ && gps_->running()) {
            const auto st = gps_->state();
            live = st.valid && st.age_ms < 5000;
            hdop = st.hdop;
            course = st.course_deg;
            speed = st.speed_mps;
        }
        const uint16_t mc = live ? pack565(0, 220, 80) : pack565(140, 140, 140);
        if (hdop > 0) {
            const double mpp = tools::meters_per_pixel(last_fix_lat_, z);
            const int rad = std::clamp(static_cast<int>((hdop * 5.0) / mpp), 4, 40);
            ring(data, stride_, cw_, ch_, sx, sy, rad, pack565(0, 180, 100));
        }
        disc(data, stride_, cw_, ch_, sx, sy, 4, mc);
        if (live && speed >= 1.0 && course >= 0) {
            constexpr float kPi = 3.14159265f;
            const float rad = static_cast<float>(course) * kPi / 180.f;
            const int ax = sx + static_cast<int>(10 * std::sin(rad));
            const int ay = sy - static_cast<int>(10 * std::cos(rad));
            line(data, stride_, cw_, ch_, sx, sy, ax, ay, mc);
        }
    }

    // Crosshair — larger with outline for contrast on busy tiles
    const int cx = cw_ / 2, cy = ch_ / 2;
    constexpr int kCross = 12;
    const uint16_t outline = pack565(0, 0, 0);
    for (int t = -1; t <= 1; ++t) {
        line(data, stride_, cw_, ch_, cx - kCross, cy + t, cx + kCross, cy + t, outline);
        line(data, stride_, cw_, ch_, cx + t, cy - kCross, cx + t, cy + kCross, outline);
    }
    line(data, stride_, cw_, ch_, cx - kCross, cy, cx + kCross, cy, fg);
    line(data, stride_, cw_, ch_, cx, cy - kCross, cx, cy + kCross, fg);
    disc(data, stride_, cw_, ch_, cx, cy, 2, acc);

    // Scale bar (~1/4 width) — keep clear of attribution on the right
    const double mpp = tools::meters_per_pixel(center_lat_, z);
    double target = 100;
    const double span = cw_ * 0.25 * mpp;
    if (span > 5000) target = 5000;
    else if (span > 2000) target = 2000;
    else if (span > 1000) target = 1000;
    else if (span > 500) target = 500;
    else if (span > 200) target = 200;
    else if (span > 100) target = 100;
    else if (span > 50) target = 50;
    else target = 20;
    const int bar_w = std::max(10, static_cast<int>(target / mpp));
    const int bx = 6, by = ch_ - 10;
    line(data, stride_, cw_, ch_, bx, by, bx + bar_w, by, fg);
    line(data, stride_, cw_, ch_, bx, by - 3, bx, by + 3, fg);
    line(data, stride_, cw_, ch_, bx + bar_w, by - 3, bx + bar_w, by + 3, fg);

    auto ensure_lbl = [&](lv_obj_t*& lbl, lv_align_t al, int xoff, int yoff) {
        if (!lbl || !lv_obj_is_valid(lbl)) {
            lbl = lv_label_create(content());
            lv_obj_set_style_text_font(lbl, small_font_ ? small_font_ : &lv_font_montserrat_12, 0);
            lv_obj_set_style_bg_opa(lbl, LV_OPA_50, 0);
            lv_obj_set_style_bg_color(lbl, lv_color_hex(0x000000), 0);
            lv_obj_set_style_pad_hor(lbl, 2, 0);
        }
        lv_obj_set_style_text_color(lbl, lv_color_make(fg_r, fg_g, fg_b), 0);
        lv_obj_align(lbl, al, xoff, yoff);
        if (panel_ == Panel::Map) lv_obj_clear_flag(lbl, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(lbl, LV_OBJ_FLAG_HIDDEN);
    };
    // Top: coords + zoom together. Bottom-left: scale. Bottom-right: short attribution.
    // Avoid stacking status/attr/scale all on the left.
    ensure_lbl(coord_lbl_, LV_ALIGN_TOP_LEFT, 4, 2);
    {
        char buf[96];
        const char* net = resolver_.any_online_on_screen() ? " NET" : "";
        std::snprintf(buf, sizeof(buf), "z%d%s  %s", zoom_, net,
                      format_coords(center_lat_, center_lon_).c_str());
        lv_label_set_text(coord_lbl_, buf);
    }
    if (status_lbl_) lv_obj_add_flag(status_lbl_, LV_OBJ_FLAG_HIDDEN);
    ensure_lbl(scale_lbl_, LV_ALIGN_BOTTOM_LEFT, 4, -18);
    lv_label_set_text(scale_lbl_, format_distance(target).c_str());
    ensure_lbl(attr_lbl_, LV_ALIGN_BOTTOM_RIGHT, -4, -2);
    lv_label_set_text(attr_lbl_, "© OSM");

    if (any_missing && !resolver_.has_packs()) {
        // message already in onboarding
    } else if (any_missing && !resolver_.online_enabled()) {
        // leave checker tiles; toast once would be noisy
    }

    lv_obj_invalidate(canvas_);
    (void)any_missing;
}

void MapScreen::request_visible_tiles() {
    if (!resolver_.online_enabled()) return;
    double cpx = 0, cpy = 0;
    tools::lonlat_to_pixel(center_lon_, center_lat_, zoom_, cpx, cpy);
    const double origin_x = cpx - cw_ / 2.0;
    const double origin_y = cpy - ch_ / 2.0;
    const int tx0 = static_cast<int>(std::floor(origin_x / kTile));
    const int ty0 = static_cast<int>(std::floor(origin_y / kTile));
    const int tx1 = static_cast<int>(std::floor((origin_x + cw_) / kTile));
    const int ty1 = static_cast<int>(std::floor((origin_y + ch_) / kTile));
    std::lock_guard<std::mutex> lock(fetch_mu_);
    fetch_queue_.clear();
    for (int ty = ty0; ty <= ty1; ++ty) {
        for (int tx = tx0; tx <= tx1; ++tx) {
            tools::MapTileKey key{zoom_, tx, ty};
            bool need = false;
            (void)resolver_.resolve(key, &need);
            if (need) fetch_queue_.push_back(key);
        }
    }
}

void MapScreen::fetch_loop() {
    while (!fetch_stop_) {
        tools::MapTileKey key{};
        bool have = false;
        {
            std::lock_guard<std::mutex> lock(fetch_mu_);
            if (!fetch_queue_.empty()) {
                key = fetch_queue_.front();
                fetch_queue_.erase(fetch_queue_.begin());
                have = true;
            }
        }
        if (!have) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }
        // Skip if pack already has it (resolve without fetch).
        bool need = false;
        auto tile = resolver_.resolve(key, &need);
        if (!need || !tile.rgb565.empty()) {
            // may be placeholder with need=true
        }
        if (!need) continue;
        auto resp = platform::map_gateway().fetch_osm_tile(key.z, key.x, key.y);
        if (resp.status == 200 && !resp.body.empty()) {
            std::vector<uint8_t> png(resp.body.begin(), resp.body.end());
            resolver_.store_online_tile(key, png);
            need_redraw_ = true;
        } else if (platform::map_gateway().online_tiles_blocked()) {
            // toast from UI thread next timer — set flag via need_redraw and message
            need_redraw_ = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

void MapScreen::pan(int dx, int dy, bool accelerate) {
    follow_ = false;
    last_move_ms_ = lv_tick_get();
    if (accelerate && lv_tick_elaps(last_pan_ms_) < 200) pan_accel_ = std::min(pan_accel_ + 1, 8);
    else pan_accel_ = 1;
    last_pan_ms_ = lv_tick_get();
    const double mpp = tools::meters_per_pixel(center_lat_, zoom_);
    const double step = 24.0 * pan_accel_ * mpp;
    // Approximate: x = lon, y = lat inverted
    const double dlon = (dx * step) / (111320.0 * std::cos(center_lat_ * 3.14159265 / 180.0));
    const double dlat = -(dy * step) / 110540.0;
    center_lon_ = std::clamp(center_lon_ + dlon, -180.0, 180.0);
    center_lat_ = std::clamp(center_lat_ + dlat, -85.0, 85.0);
    need_redraw_ = true;
}

void MapScreen::zoom_by(int delta) {
    last_move_ms_ = lv_tick_get();
    zoom_ = std::clamp(zoom_ + delta, 0, 18);
    need_redraw_ = true;
}

void MapScreen::recenter_follow() {
    if (have_last_fix_) {
        center_lat_ = last_fix_lat_;
        center_lon_ = last_fix_lon_;
        follow_ = true;
        need_redraw_ = true;
        show_toast("Follow on");
    } else {
        show_toast("No GPS fix");
    }
}

void MapScreen::save_place_at_crosshair() {
    save_name_.clear();
    save_notes_.clear();
    save_cat_ = 5;
    save_field_ = 0;
    double lat = center_lat_, lon = center_lon_;
    if (follow_ && have_last_fix_) {
        lat = last_fix_lat_;
        lon = last_fix_lon_;
    }
    const auto nearest = tools::map_nearest_place_name(pack_names_, lat, lon);
    if (!nearest.empty()) save_name_ = nearest;
    typing_buf_ = save_name_;
    push_panel(Panel::SavePlace);
}

std::array<view::widgets::ActionSlot, 5> MapScreen::nav_actions() {
    using Slot = view::widgets::ActionSlot;
    if (panel_ != Panel::Map) {
        return {Slot{view::ICON_ARROW_BACK, [this] { pop_panel(); }, "Back"},
                Slot{nullptr, nullptr, nullptr},
                Slot{nullptr, nullptr, nullptr},
                Slot{nullptr, nullptr, nullptr},
                Slot{nullptr, nullptr, nullptr}};
    }
    return {Slot{view::ICON_ARROW_BACK, [this] { pop_panel(); }, "Back"},
            Slot{view::ICON_MAGNIFYING_GLASS, [this] { zoom_by(-1); }, nullptr},
            Slot{view::ICON_COMPASS, [this] { recenter_follow(); }, follow_ ? "Free" : "Fol"},
            Slot{view::ICON_MAGNIFYING_GLASS, [this] { zoom_by(1); }, nullptr},
            Slot{view::ICON_OPTION, [this] { open_context(); }, "Menu"}};
}

const char* MapScreen::typing_hint() const {
    if (panel_ == Panel::Goto || panel_ == Panel::SavePlace) return "type + Enter";
    if (panel_ == Panel::Places) return "filter";
    return nullptr;
}

bool MapScreen::handle_long_key(uint32_t key) {
    if (panel_ != Panel::Map) return false;
    if (key == LV_KEY_UP || key == 'f' || key == 'F') {
        pan(0, -1, true);
        return true;
    }
    if (key == LV_KEY_DOWN || key == 'x' || key == 'X') {
        pan(0, 1, true);
        return true;
    }
    if (key == LV_KEY_LEFT || key == 'z' || key == 'Z') {
        pan(-1, 0, true);
        return true;
    }
    if (key == LV_KEY_RIGHT || key == 'c' || key == 'C') {
        pan(1, 0, true);
        return true;
    }
    return false;
}

void MapScreen::open_context() {
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({"Saved places", nullptr, [this] { push_panel(Panel::Places); }});
    acts.push_back({"Map packs", nullptr, [this] { push_panel(Panel::Packs); }});
    acts.push_back({"GPS status", nullptr, [this] { push_panel(Panel::Gps); }});
    acts.push_back({"Go to coords", nullptr, [this] {
                        typing_buf_.clear();
                        push_panel(Panel::Goto);
                    }});
    acts.push_back({"Measure", nullptr, [this] {
                        measure_armed_ = true;
                        measure_have_a_ = false;
                        push_panel(Panel::Measure);
                    }});
    acts.push_back({tracking_ ? "Stop track" : "Start track", nullptr, [this] {
                        tracking_ = !tracking_;
                        if (!tracking_ && track_.size() >= 2) {
                            char name[64];
                            std::snprintf(name, sizeof(name), "%lld_map_track.gpx",
                                          static_cast<long long>(std::time(nullptr)));
                            const auto path = (fs::path(tools::maps_tracks_dir()) / name).string();
                            tools::map_track_save_gpx(path, track_);
                            show_toast("Track saved");
                        }
                        if (tracking_) track_.clear();
                        show_toast(tracking_ ? "Recording track" : "Track stopped");
                    }});
    acts.push_back({wardrive_visible_ ? "Hide wardrive" : "Show wardrive", nullptr, [this] {
                        refresh_layers();
                        wardrive_visible_ = !wardrive_visible_;
                        for (auto& layer : layers_)
                            if (layer.id == "wardrive") layer.visible = wardrive_visible_;
                        selected_layer_ = selected_point_ = -1;
                        need_redraw_ = true;
                        show_toast(wardrive_visible_ ? "Wardrive on" : "Wardrive off");
                    }});
    if (!layers_.empty()) acts.push_back({"Layers", nullptr, [this] {
                                             refresh_layers();
                                             push_panel(Panel::Layers);
                                         }});
    acts.push_back({"Download pack URL…", nullptr, [this] {
                        typing_buf_.clear();
                        push_panel(Panel::Packs);
                        show_toast("Paste https://…mbtiles");
                    }});
    acts.push_back({"Freeze view as pack", nullptr, [this] { freeze_view_as_pack(); }});
    acts.push_back({"Settings", nullptr, [this] { push_panel(Panel::Settings); }});
    acts.push_back({"Storage", nullptr, [this] { push_panel(Panel::Storage); }});
    open_context_menu("Map", std::move(acts));
}

void MapScreen::rebuild_panel_ui() {
    if (!overlay_) return;
    lv_obj_clean(overlay_);
    auto* font = font_ ? font_ : &lv_font_montserrat_12;
    auto* small = small_font_ ? small_font_ : font;
    auto add_line = [&](const std::string& t, int y) {
        auto* l = lv_label_create(overlay_);
        lv_obj_set_style_text_font(l, small, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(0xe6e6e6), 0);
        lv_label_set_text(l, t.c_str());
        lv_obj_set_pos(l, 6, y);
        return l;
    };

    if (panel_ == Panel::Onboarding) {
        add_line("Offline Map", 8);
        add_line("No map packs yet.", 28);
        add_line("D packs: paste https://…mbtiles", 48);
        add_line("or G freeze online-cache view", 66);
        add_line("USB copy to ~/kvxputer/maps/packs/", 84);
        add_line("Esc back", 108);
        return;
    }
    if (panel_ == Panel::Packs) {
        add_line("Packs  G freeze  R reload  D del", 4);
        const auto& packs = resolver_.packs();
        int y = 20;
        if (packs.empty()) {
            add_line("(empty) paste https URL + Enter", y);
            y += 14;
            add_line("or G after Online pan/zoom", y);
            y += 14;
        } else {
            for (size_t i = 0; i < packs.size() && y < ch_ - 22; ++i) {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "%s%s  %.1f MB", (int)i == pack_sel_ ? "> " : "  ",
                              packs[i].name.c_str(), packs[i].bytes / (1024.0 * 1024.0));
                add_line(buf, y);
                y += 14;
            }
        }
        add_line(typing_buf_.empty() ? "type URL or place + Enter" : std::string("> ") + typing_buf_,
                 ch_ - 16);
        return;
    }
    if (panel_ == Panel::Places) {
        add_line("Places  Enter=detail  Del=rm", 4);
        std::vector<size_t> order;
        for (size_t i = 0; i < places_.size(); ++i) {
            if (!place_filter_.empty()) {
                std::string n = places_[i].name;
                for (char& c : n)
                    if (c >= 'A' && c <= 'Z') c += 32;
                std::string f = place_filter_;
                for (char& c : f)
                    if (c >= 'A' && c <= 'Z') c += 32;
                if (n.find(f) == std::string::npos) continue;
            }
            order.push_back(i);
        }
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            if (place_sort_ == 1 && have_last_fix_) {
                return tools::map_haversine_m(last_fix_lat_, last_fix_lon_, places_[a].lat, places_[a].lon) <
                       tools::map_haversine_m(last_fix_lat_, last_fix_lon_, places_[b].lat, places_[b].lon);
            }
            if (place_sort_ == 2) return places_[a].updated > places_[b].updated;
            return places_[a].name < places_[b].name;
        });
        if (place_sel_ >= static_cast<int>(order.size())) place_sel_ = 0;
        int y = 22;
        for (size_t oi = 0; oi < order.size() && y < ch_ - 20; ++oi) {
            const auto& p = places_[order[oi]];
            char buf[96];
            std::snprintf(buf, sizeof(buf), "%s%s%s", (int)oi == place_sel_ ? "> " : "  ",
                          p.pinned ? "*" : "", p.name.c_str());
            add_line(buf, y);
            y += 16;
        }
        if (order.empty()) add_line("(no places — S on map)", 22);
        return;
    }
    if (panel_ == Panel::PlaceDetail && detail_place_ >= 0 &&
        detail_place_ < static_cast<int>(places_.size())) {
        const auto& p = places_[static_cast<size_t>(detail_place_)];
        add_line(p.name, 4);
        add_line(std::string(tools::map_place_category_name(p.category)) + "  " + format_coords(p.lat, p.lon),
                 22);
        if (have_last_fix_) {
            const double d = tools::map_haversine_m(last_fix_lat_, last_fix_lon_, p.lat, p.lon);
            const double b = tools::map_bearing_deg(last_fix_lat_, last_fix_lon_, p.lat, p.lon);
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%s  bearing %.0f°", format_distance(d).c_str(), b);
            add_line(buf, 40);
        }
        add_line(p.notes.empty() ? "(no notes)" : p.notes, 58);
        add_line("Enter=show  P=pin  Del=delete", 100);
        return;
    }
    if (panel_ == Panel::Gps) {
        add_line("GPS status", 4);
        if (!gps_started_ || !gps_) {
            add_line("No GPS / desktop", 24);
            add_line("Port/baud: GPS → Config", 44);
        } else {
            const auto st = gps_->state();
            char buf[96];
            std::snprintf(buf, sizeof(buf), "Fix %s  sats %d/%d  HDOP %.1f", fix_mode_str(st.fix_mode),
                          st.sats, st.sats_in_view, st.hdop);
            add_line(buf, 22);
            if (st.valid) {
                add_line(format_coords(st.lat, st.lon), 40);
                std::snprintf(buf, sizeof(buf), "alt %.0fm  %.1f m/s  course %.0f", st.alt_m, st.speed_mps,
                              st.course_deg);
                add_line(buf, 58);
                std::snprintf(buf, sizeof(buf), "UTC %s  age %u ms", st.time_utc.c_str(), st.age_ms);
                add_line(buf, 76);
            } else if (have_last_fix_) {
                add_line("Last known (grey on map):", 40);
                add_line(format_coords(last_fix_lat_, last_fix_lon_), 58);
            } else {
                add_line(st.last_error.empty() ? "Waiting for fix…" : st.last_error, 40);
            }
            add_line("Port/baud: GPS → Config", 100);
        }
        return;
    }
    if (panel_ == Panel::Settings) {
        add_line("Settings  Enter cycles", 4);
        add_line(std::string("Theme: ") +
                     (theme_ == Theme::Day ? "day" : theme_ == Theme::Contrast ? "contrast" : "night"),
                 24);
        add_line(std::string("Units: ") + (units_ == Units::Imperial ? "imperial" : "metric"), 42);
        add_line(std::string("Coords: ") + (coord_fmt_ == CoordFmt::Dms ? "dms" : "decimal"), 60);
        add_line(std::string("Online: ") +
                     (online_ == OnlineMode::Off ? "off"
                                                 : online_ == OnlineMode::Always ? "always" : "wifi"),
                 78);
        add_line("F/X move  Enter change", 104);
        return;
    }
    if (panel_ == Panel::Goto) {
        add_line("Go to coordinates", 8);
        add_line("decimal or DMS, Enter", 28);
        add_line(typing_buf_.empty() ? "_" : typing_buf_, 52);
        return;
    }
    if (panel_ == Panel::Measure) {
        add_line("Measure", 8);
        add_line("Enter marks point A/B", 28);
        if (measure_have_a_) {
            char buf[64];
            const double blat = measure_blat_ != 0 || measure_blon_ != 0 ? measure_blat_ : center_lat_;
            const double blon = measure_blat_ != 0 || measure_blon_ != 0 ? measure_blon_ : center_lon_;
            const double d = tools::map_haversine_m(measure_alat_, measure_alon_, blat, blon);
            std::snprintf(buf, sizeof(buf), "Distance: %s", format_distance(d).c_str());
            add_line(buf, 52);
        }
        return;
    }
    if (panel_ == Panel::Layers) {
        add_line("Layers  Enter toggle  (W on map)", 4);
        int y = 22;
        for (size_t i = 0; i < layers_.size(); ++i) {
            char buf[80];
            std::snprintf(buf, sizeof(buf), "%s%s %s (%zu)", (int)i == layer_sel_ ? "> " : "  ",
                          layers_[i].visible ? "[x]" : "[ ]", layers_[i].name.c_str(),
                          layers_[i].points.size());
            add_line(buf, y);
            y += 16;
        }
        if (layers_.empty()) add_line("(no wardrive captures)", 22);
        return;
    }
    if (panel_ == Panel::PointDetail) {
        const auto* pt = selected_layer_point();
        if (!pt) {
            add_line("No point selected", 20);
            return;
        }
        add_line(pt->label.empty() ? "Capture" : pt->label, 4);
        int y = 22;
        std::string rest = pt->detail;
        while (!rest.empty() && y < ch_ - 20) {
            const auto nl = rest.find('\n');
            const std::string line = nl == std::string::npos ? rest : rest.substr(0, nl);
            add_line(line, y);
            y += 14;
            if (nl == std::string::npos) break;
            rest = rest.substr(nl + 1);
        }
        add_line("Esc back", ch_ - 16);
        return;
    }
    if (panel_ == Panel::Storage) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "Packs: %.1f MB", resolver_.packs_bytes() / (1024.0 * 1024.0));
        add_line(buf, 8);
        std::snprintf(buf, sizeof(buf), "Online cache: %.1f MB",
                      resolver_.online_cache_bytes() / (1024.0 * 1024.0));
        add_line(buf, 28);
        std::snprintf(buf, sizeof(buf), "Places: %zu", places_.size());
        add_line(buf, 48);
        add_line("Wardrive: ~/kvxputer/gps/", 68);
        return;
    }
    if (panel_ == Panel::ConfirmDelete) {
        add_line("Confirm delete", 20);
        add_line(confirm_msg_, 44);
        add_line("Enter=yes  Esc=no", 80);
        return;
    }
    if (panel_ == Panel::SavePlace) {
        static const char* cats[] = {"home", "work", "food", "camp", "wifi", "custom"};
        add_line("Save place  Tab field", 4);
        add_line(std::string(save_field_ == 0 ? "> " : "  ") + "Name: " +
                     (save_field_ == 0 ? typing_buf_ : save_name_),
                 24);
        add_line(std::string(save_field_ == 1 ? "> " : "  ") + "Notes: " +
                     (save_field_ == 1 ? typing_buf_ : save_notes_),
                 44);
        add_line(std::string(save_field_ == 2 ? "> " : "  ") + "Cat: " + cats[save_cat_ % 6], 64);
        add_line("Enter saves", 100);
        return;
    }
}

bool MapScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ESC) {
        if (panel_ == Panel::Map && chrome_hidden_) {
            chrome_hidden_ = false;
            set_chrome_visible(true);
            return true;
        }
        pop_panel();
        return true;
    }

    if (panel_ == Panel::ConfirmDelete) {
        if (key == LV_KEY_ENTER || key == '\n') {
            if (confirm_fn_) confirm_fn_();
            confirm_fn_ = nullptr;
            pop_panel();
            return true;
        }
        return true;
    }

    if (panel_ == Panel::Goto) {
        if (key == LV_KEY_ENTER || key == '\n') {
            double lat = 0, lon = 0;
            if (tools::parse_coord(typing_buf_, lat, lon)) {
                center_lat_ = lat;
                center_lon_ = lon;
                follow_ = false;
                pop_panel();
                need_redraw_ = true;
                show_toast("Moved");
            } else
                show_toast("Bad coordinates");
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
            if (!typing_buf_.empty()) typing_buf_.pop_back();
            rebuild_panel_ui();
            return true;
        }
        if (key >= 32 && key < 127) {
            typing_buf_.push_back(static_cast<char>(key));
            rebuild_panel_ui();
            return true;
        }
        return true;
    }

    if (panel_ == Panel::SavePlace) {
        if (key == '\t' || key == LV_KEY_NEXT) {
            if (save_field_ == 0) save_name_ = typing_buf_;
            else if (save_field_ == 1) save_notes_ = typing_buf_;
            save_field_ = (save_field_ + 1) % 3;
            typing_buf_ = save_field_ == 0 ? save_name_ : save_field_ == 1 ? save_notes_ : "";
            rebuild_panel_ui();
            return true;
        }
        if (save_field_ == 2 && (key == LV_KEY_LEFT || key == LV_KEY_RIGHT || key == 'z' || key == 'c')) {
            save_cat_ = (save_cat_ + (key == LV_KEY_RIGHT || key == 'c' ? 1 : 5)) % 6;
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            if (save_field_ == 0) save_name_ = typing_buf_;
            if (save_field_ == 1) save_notes_ = typing_buf_;
            tools::MapPlace p;
            p.id = std::to_string(std::time(nullptr));
            p.name = save_name_.empty() ? "Place" : save_name_;
            p.notes = save_notes_;
            p.category = static_cast<tools::MapPlaceCategory>(save_cat_ % 6);
            p.lat = (follow_ && have_last_fix_) ? last_fix_lat_ : center_lat_;
            p.lon = (follow_ && have_last_fix_) ? last_fix_lon_ : center_lon_;
            p.created = p.updated = static_cast<int64_t>(std::time(nullptr));
            places_.push_back(p);
            tools::map_places_save(tools::maps_places_path(), places_);
            pop_panel();
            show_toast("Place saved");
            return true;
        }
        if (save_field_ < 2) {
            if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
                if (!typing_buf_.empty()) typing_buf_.pop_back();
                rebuild_panel_ui();
                return true;
            }
            if (key >= 32 && key < 127) {
                typing_buf_.push_back(static_cast<char>(key));
                rebuild_panel_ui();
                return true;
            }
        }
        return true;
    }

    if (panel_ == Panel::Map) {
        if (key == '1') {
            chrome_hidden_ = !chrome_hidden_;
            set_chrome_visible(!chrome_hidden_);
            return true;
        }
        if (key == LV_KEY_UP || key == 'f' || key == 'F') {
            pan(0, -1, false);
            return true;
        }
        if (key == LV_KEY_DOWN || key == 'x' || key == 'X') {
            pan(0, 1, false);
            return true;
        }
        if (key == LV_KEY_LEFT || key == 'z' || key == 'Z') {
            pan(-1, 0, false);
            return true;
        }
        if (key == LV_KEY_RIGHT || key == 'c' || key == 'C') {
            pan(1, 0, false);
            return true;
        }
        if (key == '5' || key == '-') {
            zoom_by(-1);
            return true;
        }
        if (key == '7' || key == '=' || key == '+') {
            zoom_by(1);
            return true;
        }
        if (key == '6') {
            if (follow_) {
                follow_ = false;
                show_toast("Free mode");
            } else
                recenter_follow();
            rebuild_action_bar();
            return true;
        }
        if (key == 's' || key == 'S') {
            save_place_at_crosshair();
            return true;
        }
        if (key == 'd' || key == 'D') {
            push_panel(Panel::Packs);
            return true;
        }
        if (key == 'p' || key == 'P') {
            push_panel(Panel::Places);
            return true;
        }
        if (key == 'g' || key == 'G') {
            push_panel(Panel::Gps);
            return true;
        }
        if (key == 'l' || key == 'L') {
            refresh_layers();
            if (layers_.empty()) show_toast("No layers");
            else push_panel(Panel::Layers);
            return true;
        }
        if (key == 'w' || key == 'W') {
            refresh_layers();
            bool found = false;
            for (auto& layer : layers_) {
                if (layer.id != "wardrive") continue;
                wardrive_visible_ = !wardrive_visible_;
                layer.visible = wardrive_visible_;
                found = true;
                show_toast(wardrive_visible_ ? "Wardrive on" : "Wardrive off");
                break;
            }
            if (!found) show_toast("No wardrive data");
            selected_layer_ = selected_point_ = -1;
            need_redraw_ = true;
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            refresh_layers();
            if (select_nearest_layer_point()) {
                push_panel(Panel::PointDetail);
                need_redraw_ = true;
            } else
                show_toast("No point in magnet");
            return true;
        }
        if (key == 'm' || key == 'M') {
            measure_armed_ = true;
            measure_have_a_ = false;
            push_panel(Panel::Measure);
            return true;
        }
        if (key == 'n' || key == 'N') {
            typing_buf_.clear();
            push_panel(Panel::Goto);
            return true;
        }
        if (key == '\t') {
            open_context();
            return true;
        }
        if (key == '8') {
            open_context();
            return true;
        }
        return KvxScreen::handle_key(key);
    }

    // List panels
    if (panel_ == Panel::Packs) {
        if (key == LV_KEY_UP || key == 'f' || key == 'F' || key == '5') {
            pack_sel_ = std::max(0, pack_sel_ - 1);
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_DOWN || key == 'x' || key == 'X' || key == '7') {
            pack_sel_ = std::min(std::max(0, (int)resolver_.packs().size() - 1), pack_sel_ + 1);
            rebuild_panel_ui();
            return true;
        }
        if (key == 'd' || key == 'D' || key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
            if (!resolver_.packs().empty()) {
                delete_pack_idx_ = static_cast<size_t>(pack_sel_);
                confirm_msg_ = "Delete pack? Enter again";
                confirm_fn_ = [this] {
                    const auto& packs = resolver_.packs();
                    if (delete_pack_idx_ >= packs.size()) return;
                    std::error_code ec;
                    fs::remove(packs[delete_pack_idx_].path, ec);
                    fs::remove(packs[delete_pack_idx_].path + ".sha256", ec);
                    resolver_.reload_packs();
                    show_toast("Pack deleted");
                };
                push_panel(Panel::ConfirmDelete);
            }
            return true;
        }
        if (key == 'r' || key == 'R') {
            resolver_.reload_packs();
            pack_names_ = tools::map_pack_names_load(tools::maps_packs_dir());
            {
                const auto bundled_names = tools::map_pack_names_load(tools::maps_bundled_packs_dir());
                pack_names_.insert(pack_names_.end(), bundled_names.begin(), bundled_names.end());
            }
            show_toast("Reloaded");
            rebuild_panel_ui();
            return true;
        }
        if ((key == 'g' || key == 'G') && typing_buf_.empty()) {
            freeze_view_as_pack();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            if (!typing_buf_.empty()) {
                const std::string q = trim(typing_buf_);
                if (q.rfind("https://", 0) == 0) {
                    start_pack_download(q);
                    typing_buf_.clear();
                } else {
                    auto r = platform::map_gateway().nominatim_search(q);
                    if (r.status == 200 && r.body.find("\"lat\"") != std::string::npos) {
                        const auto p = fs::path(tools::maps_config_dir()) / "nominatim_cache.json";
                        std::ofstream out(p, std::ios::trunc);
                        if (out) out << r.body;
                        double lat = 0, lon = 0;
                        auto grab = [&](const char* key, double& outv) {
                            const std::string needle = std::string("\"") + key + "\":\"";
                            const auto at = r.body.find(needle);
                            if (at == std::string::npos) return false;
                            const auto start = at + needle.size();
                            const auto end = r.body.find('"', start);
                            if (end == std::string::npos) return false;
                            try {
                                outv = std::stod(r.body.substr(start, end - start));
                                return true;
                            } catch (...) {
                                return false;
                            }
                        };
                        if (grab("lat", lat) && grab("lon", lon)) {
                            center_lat_ = lat;
                            center_lon_ = lon;
                            follow_ = false;
                            stack_.clear();
                            show_panel(Panel::Map);
                            need_redraw_ = true;
                            show_toast("Moved — Online then G to save pack");
                        } else
                            show_toast("Found (parse failed)");
                        typing_buf_.clear();
                    } else if (!r.error.empty())
                        show_toast(r.error);
                    else
                        show_toast("No results / offline");
                }
            }
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
            if (!typing_buf_.empty()) typing_buf_.pop_back();
            rebuild_panel_ui();
            return true;
        }
        if (key >= 32 && key < 127 && key != 'd' && key != 'D' && key != 'r' && key != 'R') {
            typing_buf_.push_back(static_cast<char>(key));
            rebuild_panel_ui();
            return true;
        }
        return true;
    }

    if (panel_ == Panel::Places) {
        if (key == LV_KEY_UP || key == 'f' || key == 'F' || key == '5') {
            place_sel_ = std::max(0, place_sel_ - 1);
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_DOWN || key == 'x' || key == 'X' || key == '7') {
            place_sel_++;
            rebuild_panel_ui();
            return true;
        }
        if (key == 'o' || key == 'O') {
            place_sort_ = (place_sort_ + 1) % 3;
            show_toast(place_sort_ == 0 ? "Sort name" : place_sort_ == 1 ? "Sort distance" : "Sort date");
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            // resolve filtered index
            std::vector<size_t> order;
            for (size_t i = 0; i < places_.size(); ++i) order.push_back(i);
            if (place_sel_ < static_cast<int>(order.size())) {
                detail_place_ = static_cast<int>(order[static_cast<size_t>(place_sel_)]);
                // re-filter properly
                order.clear();
                for (size_t i = 0; i < places_.size(); ++i) {
                    if (!place_filter_.empty()) {
                        std::string n = places_[i].name;
                        for (char& c : n)
                            if (c >= 'A' && c <= 'Z') c += 32;
                        std::string f = place_filter_;
                        for (char& c : f)
                            if (c >= 'A' && c <= 'Z') c += 32;
                        if (n.find(f) == std::string::npos) continue;
                    }
                    order.push_back(i);
                }
                std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
                    if (place_sort_ == 1 && have_last_fix_)
                        return tools::map_haversine_m(last_fix_lat_, last_fix_lon_, places_[a].lat,
                                                      places_[a].lon) <
                               tools::map_haversine_m(last_fix_lat_, last_fix_lon_, places_[b].lat,
                                                      places_[b].lon);
                    if (place_sort_ == 2) return places_[a].updated > places_[b].updated;
                    return places_[a].name < places_[b].name;
                });
                if (place_sel_ < static_cast<int>(order.size())) {
                    detail_place_ = static_cast<int>(order[static_cast<size_t>(place_sel_)]);
                    push_panel(Panel::PlaceDetail);
                }
            }
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
            if (!place_filter_.empty()) {
                place_filter_.pop_back();
                rebuild_panel_ui();
                return true;
            }
        }
        if (key >= 'a' && key <= 'z') {
            place_filter_.push_back(static_cast<char>(key));
            rebuild_panel_ui();
            return true;
        }
        return true;
    }

    if (panel_ == Panel::PlaceDetail) {
        if (key == LV_KEY_ENTER || key == '\n') {
            if (detail_place_ >= 0 && detail_place_ < static_cast<int>(places_.size())) {
                center_lat_ = places_[static_cast<size_t>(detail_place_)].lat;
                center_lon_ = places_[static_cast<size_t>(detail_place_)].lon;
                navigate_place_ = detail_place_;
                follow_ = false;
                stack_.clear();
                show_panel(Panel::Map);
                need_redraw_ = true;
            }
            return true;
        }
        if (key == 'p' || key == 'P') {
            if (detail_place_ >= 0 && detail_place_ < static_cast<int>(places_.size())) {
                places_[static_cast<size_t>(detail_place_)].pinned =
                    !places_[static_cast<size_t>(detail_place_)].pinned;
                tools::map_places_save(tools::maps_places_path(), places_);
                rebuild_panel_ui();
            }
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8 || key == 127 || key == 'd' || key == 'D') {
            delete_place_idx_ = static_cast<size_t>(detail_place_);
            confirm_msg_ = "Delete place? Enter";
            confirm_fn_ = [this] {
                if (delete_place_idx_ < places_.size()) {
                    places_.erase(places_.begin() + static_cast<std::ptrdiff_t>(delete_place_idx_));
                    tools::map_places_save(tools::maps_places_path(), places_);
                    show_toast("Deleted");
                }
            };
            push_panel(Panel::ConfirmDelete);
            return true;
        }
        // Export shortcuts
        if (key == 'e' || key == 'E') {
            const auto dir = tools::maps_data_dir();
            tools::map_places_export_gpx((fs::path(dir) / "places_export.gpx").string(), places_);
            tools::map_places_export_geojson((fs::path(dir) / "places_export.geojson").string(), places_);
            tools::map_places_export_csv((fs::path(dir) / "places_export.csv").string(), places_);
            show_toast("Exported places");
            return true;
        }
        return true;
    }

    if (panel_ == Panel::Settings) {
        static int row = 0;
        if (key == LV_KEY_UP || key == 'f' || key == 'F') {
            row = (row + 3) % 4;
            return true;
        }
        if (key == LV_KEY_DOWN || key == 'x' || key == 'X') {
            row = (row + 1) % 4;
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            if (row == 0)
                theme_ = theme_ == Theme::Day      ? Theme::Night
                         : theme_ == Theme::Night ? Theme::Contrast
                                                  : Theme::Day;
            else if (row == 1)
                units_ = units_ == Units::Metric ? Units::Imperial : Units::Metric;
            else if (row == 2)
                coord_fmt_ = coord_fmt_ == CoordFmt::Decimal ? CoordFmt::Dms : CoordFmt::Decimal;
            else
                online_ = online_ == OnlineMode::Off      ? OnlineMode::Wifi
                          : online_ == OnlineMode::Wifi ? OnlineMode::Always
                                                        : OnlineMode::Off;
            save_settings();
            rebuild_panel_ui();
            return true;
        }
        return true;
    }

    if (panel_ == Panel::Measure) {
        if (key == LV_KEY_ENTER || key == '\n') {
            if (!measure_have_a_) {
                measure_alat_ = center_lat_;
                measure_alon_ = center_lon_;
                measure_have_a_ = true;
                measure_blat_ = measure_blon_ = 0;
                show_toast("Point A");
            } else {
                measure_blat_ = center_lat_;
                measure_blon_ = center_lon_;
                measure_armed_ = false;
                show_toast(format_distance(
                    tools::map_haversine_m(measure_alat_, measure_alon_, measure_blat_, measure_blon_)));
            }
            rebuild_panel_ui();
            return true;
        }
        // Allow pan while measuring via arrows then Esc back to map — jump to map
        if (key == LV_KEY_UP || key == LV_KEY_DOWN || key == LV_KEY_LEFT || key == LV_KEY_RIGHT) {
            stack_.clear();
            show_panel(Panel::Map);
            return handle_key(key);
        }
        return true;
    }

    if (panel_ == Panel::Layers) {
        if (key == LV_KEY_UP || key == 'f' || key == 'F') {
            layer_sel_ = std::max(0, layer_sel_ - 1);
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_DOWN || key == 'x' || key == 'X') {
            layer_sel_ = std::min(std::max(0, (int)layers_.size() - 1), layer_sel_ + 1);
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            if (layer_sel_ < static_cast<int>(layers_.size())) {
                auto& layer = layers_[static_cast<size_t>(layer_sel_)];
                layer.visible = !layer.visible;
                if (layer.id == "wardrive") wardrive_visible_ = layer.visible;
                need_redraw_ = true;
                rebuild_panel_ui();
            }
            return true;
        }
        return true;
    }

    if (panel_ == Panel::PointDetail) {
        // Esc handled above; any other key stays on detail.
        return true;
    }

    if (panel_ == Panel::Onboarding) {
        if (key == 'd' || key == 'D') {
            push_panel(Panel::Packs);
            return true;
        }
        return true;
    }

    return KvxScreen::handle_key(key);
}

} // namespace screen

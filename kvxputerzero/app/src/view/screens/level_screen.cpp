#include "level_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"
#include "user_paths.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace screen {
namespace {

constexpr float kPi = 3.14159265358979f;

uint16_t pack565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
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
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}
void ring(uint8_t* data, int stride, int w, int h, int cx, int cy, int r, uint16_t c) {
    for (int a = 0; a < 360; a += 2)
        put_px(data, stride, w, h, cx + static_cast<int>(r * std::cos(a * kPi / 180.f)),
               cy + static_cast<int>(r * std::sin(a * kPi / 180.f)), c);
}
void disc(uint8_t* data, int stride, int w, int h, int cx, int cy, int r, uint16_t c) {
    for (int y = -r; y <= r; ++y)
        for (int x = -r; x <= r; ++x)
            if (x * x + y * y <= r * r) put_px(data, stride, w, h, cx + x, cy + y, c);
}
void triangle(uint8_t* data, int stride, int w, int h, int x0, int y0, int x1, int y1, int x2, int y2,
              uint16_t c) {
    // Filled triangle via scan of bounding box (small canvas, fine for the rose tip).
    const int minx = std::max(0, std::min({x0, x1, x2}));
    const int maxx = std::min(w - 1, std::max({x0, x1, x2}));
    const int miny = std::max(0, std::min({y0, y1, y2}));
    const int maxy = std::min(h - 1, std::max({y0, y1, y2}));
    auto edge = [](int ax, int ay, int bx, int by, int px, int py) {
        return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
    };
    const int a0 = edge(x0, y0, x1, y1, x2, y2);
    if (a0 == 0) {
        line(data, stride, w, h, x0, y0, x1, y1, c);
        line(data, stride, w, h, x1, y1, x2, y2, c);
        return;
    }
    for (int y = miny; y <= maxy; ++y) {
        for (int x = minx; x <= maxx; ++x) {
            const int w0 = edge(x1, y1, x2, y2, x, y);
            const int w1 = edge(x2, y2, x0, y0, x, y);
            const int w2 = edge(x0, y0, x1, y1, x, y);
            if ((w0 >= 0 && w1 >= 0 && w2 >= 0) || (w0 <= 0 && w1 <= 0 && w2 <= 0))
                put_px(data, stride, w, h, x, y, c);
        }
    }
}
const char* cardinal(float deg) {
    static const char* k[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"}; // i18n-ignore: name
    return k[static_cast<int>((deg + 22.5f) / 45.f) & 7];
}

// Tiny 5x7 glyphs for N/S/E/W on the canvas compass (no LVGL label needed).
void blit_letter(uint8_t* data, int stride, int w, int h, int x0, int y0, char ch, uint16_t c) {
    auto row = [](char ch, int r) -> uint8_t {
        // bit4..bit0 = left..right
        switch (ch) {
        case 'N': {
            static const uint8_t g[7] = {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11};
            return g[r];
        }
        case 'S': {
            static const uint8_t g[7] = {0x0E, 0x11, 0x10, 0x0E, 0x01, 0x11, 0x0E};
            return g[r];
        }
        case 'E': {
            static const uint8_t g[7] = {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F};
            return g[r];
        }
        case 'W': {
            static const uint8_t g[7] = {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11};
            return g[r];
        }
        default:
            return 0;
        }
    };
    for (int r = 0; r < 7; ++r) {
        const uint8_t bits = row(ch, r);
        for (int cbit = 0; cbit < 5; ++cbit) {
            if (bits & (1u << (4 - cbit))) put_px(data, stride, w, h, x0 + cbit, y0 + r, c);
        }
    }
}

// Standing pose: gravity lives in the XY plane (Z left the vertical when we
// left "flat"). Pick the stronger of X/Y as the upright axis so bottom-edge and
// short-edge stands both read 0° when plumb. Lateral lean drives the bubble.
struct StandingLean {
    float from_vertical_deg{0.f};  // 0 = plumb
    float lateral_deg{0.f};        // signed L/R in the screen plane
};
StandingLean standing_lean(float ax, float ay, float /*az*/, float g) {
    if (g < 1e-3f) g = 1.f;
    const bool y_up = std::fabs(ay) >= std::fabs(ax);
    const float a_up = y_up ? ay : ax;
    const float a_lat = y_up ? ax : ay;
    StandingLean out;
    out.from_vertical_deg = std::acos(std::clamp(std::fabs(a_up) / g, 0.f, 1.f)) * 180.f / kPi;
    const float denom = std::fabs(a_up) < 1e-3f ? 1e-3f : std::fabs(a_up);
    out.lateral_deg = std::atan2(a_lat, denom) * 180.f / kPi;
    return out;
}

// 0 → green, past ~6° → normal ink. Same mix drives the bubble / angle stroke.
float level_green_t(float abs_deg) {
    return std::clamp(1.f - abs_deg / 6.f, 0.f, 1.f);
}
lv_color_t mix_level_color(float t, lv_color_t ink) {
    const lv_color_t green = lv_color_hex(0x39FF14);
    return lv_color_mix(green, ink, static_cast<lv_opa_t>(std::clamp(t, 0.f, 1.f) * 255.f));
}
uint16_t mix_level_565(float t, uint16_t ink, uint16_t green) {
    // Approximate RGB565 lerp via unpack.
    auto unpack = [](uint16_t c, int& r, int& g, int& b) {
        r = (c >> 11) & 0x1F;
        g = (c >> 5) & 0x3F;
        b = c & 0x1F;
    };
    int r0, g0, b0, r1, g1, b1;
    unpack(ink, r0, g0, b0);
    unpack(green, r1, g1, b1);
    const float u = std::clamp(t, 0.f, 1.f);
    const int r = static_cast<int>(r0 + (r1 - r0) * u);
    const int g = static_cast<int>(g0 + (g1 - g0) * u);
    const int b = static_cast<int>(b0 + (b1 - b0) * u);
    return static_cast<uint16_t>((r << 11) | (g << 5) | b);
}

} // namespace

LevelScreen::LevelScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    load_threshold();
    std::string err;
    imu_ok_ = imu_.open(err);
#if USE_DESKTOP
    imu_ok_ = true;  // synthetic sensors so the instrument layout can be previewed
#endif
    init();
}

LevelScreen::~LevelScreen() {
    if (timer_) lv_timer_delete(timer_);
    if (canvas_ && lv_obj_is_valid(canvas_)) lv_obj_delete(canvas_);
    if (draw_) lv_draw_buf_destroy(draw_);
}

void LevelScreen::build() {
    auto* root = content();
    const auto tok = tokens();
    make_header(root, tr("Level"));

    if (!imu_ok_) {
        notice_ = lv_label_create(root);
        auto* font = assets().load_standard_font(13);
        lv_obj_set_style_text_font(notice_, font ? font : KVX_FONT(14), 0);
        lv_obj_set_style_text_color(notice_, tok.ink, 0);
        lv_obj_set_width(notice_, ui::px(300));
        lv_label_set_long_mode(notice_, LV_LABEL_LONG_WRAP);
        lv_obj_align(notice_, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_base_dir(notice_, view::language_dir(), 0);
        lv_label_set_text(notice_,
                          tr("Motion sensor not found.\n\nLevel, angle and compass are only available "
                             "on the initial Kickstarter Cardputer (BMI270 / BMM150)."));
        return;
    }

    auto* font = assets().load_standard_font(12);
    // Tabs span the full width; the section name is the chrome, so no top-right
    // chip here (it would collide with the "Compass" tab label).
    // i18n: max 98 px at 12
    tabs_.build(root, 20, {tr("Level"), tr("Angle"), tr("Compass")}, font, tok);

    w_ = 120;
    h_ = view::kContentHeight - ui::px(46);
    if (h_ < 60) h_ = 60;
    draw_ = lv_draw_buf_create(w_, h_, LV_COLOR_FORMAT_RGB565, 0);
    if (draw_ && draw_->data) {
        stride_ = static_cast<int>(draw_->header.stride);
        canvas_ = lv_canvas_create(root);
        lv_canvas_set_draw_buf(canvas_, draw_);
        lv_obj_set_pos(canvas_, ui::px(8), ui::px(40));
        lv_obj_remove_flag(canvas_, LV_OBJ_FLAG_SCROLLABLE);
    }

    // Right column (x=146, w=170): compact readout + caption + 2 hint rows that
    // clear the action bar (pad_bottom). Hints use a smaller font / zero gap.
    constexpr int col_x = ui::px(146);
    constexpr int col_w = ui::px(170);
    constexpr int col_top = ui::px(40);
    constexpr int gap = 0;
    constexpr int pad_bottom = 0;
    const lv_font_t* big_font = assets().load_standard_font(24);
    const lv_font_t* use_font = font ? font : KVX_FONT(12);
    const lv_font_t* hint_font = assets().load_standard_font(10);
    const lv_font_t* use_hint = hint_font ? hint_font : use_font;
    const int big_lh = lv_font_get_line_height(big_font ? big_font : KVX_FONT(28));
    const int cap_lh = lv_font_get_line_height(use_font);
    const int hint_lh = lv_font_get_line_height(use_hint);

    // Two hint rows, no gap between them, above the action bar.
    const int hint_block = hint_lh * 2;
    int y = col_top;

    big_ = view::widgets::make_readout(root, big_font ? big_font : use_font, tok);
    lv_obj_set_width(big_, col_w);
    lv_obj_set_pos(big_, col_x, y);
    y += big_lh + gap;

    const int hints_top = view::kContentHeight - pad_bottom - hint_block;
    const int cap_budget = std::max(cap_lh, hints_top - gap - y);
    cap_ = view::widgets::make_caption(root, use_font, tok);
    lv_obj_set_width(cap_, col_w);
    lv_obj_set_style_base_dir(cap_, view::language_dir(), 0);
    lv_label_set_long_mode(cap_, LV_LABEL_LONG_CLIP);
    lv_obj_set_pos(cap_, col_x, y);
    lv_obj_set_height(cap_, std::min(cap_lh * 2, cap_budget));

    int hint_y = hints_top;
    if (hint_y < y + cap_lh) hint_y = y + cap_lh;

    hint_mode_ = lv_label_create(root);
    lv_obj_set_style_text_font(hint_mode_, use_hint, 0);
    lv_obj_set_style_text_color(hint_mode_, tok.ink_dim, 0);
    lv_obj_set_style_pad_all(hint_mode_, 0, 0);
    lv_obj_set_width(hint_mode_, col_w);
    lv_obj_set_style_base_dir(hint_mode_, view::language_dir(), 0);
    lv_obj_set_pos(hint_mode_, col_x, hint_y);

    hint_y += hint_lh;

    hint_keys_ = lv_label_create(root);
    lv_obj_set_style_text_font(hint_keys_, use_hint, 0);
    lv_obj_set_style_text_color(hint_keys_, tok.ink_dim, 0);
    lv_obj_set_style_pad_all(hint_keys_, 0, 0);
    lv_obj_set_style_base_dir(hint_keys_, view::language_dir(), 0);
    lv_obj_set_width(hint_keys_, col_w);
    lv_label_set_long_mode(hint_keys_, LV_LABEL_LONG_CLIP);
    lv_obj_set_pos(hint_keys_, col_x, hint_y);
    update_hint();

    bubx_.reset(0.f);
    buby_.reset(0.f);
    horizon_.reset(0.f);
    rose_.reset(0.f);
    last_ms_ = lv_tick_get();
    timer_ = lv_timer_create(timer_cb, 40, this);
    draw();
}

void LevelScreen::timer_cb(lv_timer_t* t) {
    auto* self = static_cast<LevelScreen*>(lv_timer_get_user_data(t));
    if (self) self->on_timer();
}

void LevelScreen::on_timer() {
    const uint32_t dt = lv_tick_elaps(last_ms_);
    last_ms_ = lv_tick_get();

    if (!hold_) {
        platform::ImuSample s;
        std::string err;
        bool ok = imu_.read(s, err);
#if USE_DESKTOP
        if (!ok) {
            static float tt = 0.f;
            tt += 0.02f;
            s.accel = true;
            s.ax = 0.15f * std::sin(tt);
            s.ay = 0.10f * std::cos(tt * 0.7f);
            s.az = 0.98f;
            s.mag = true;
            s.mx = 25.f * std::cos(tt * 0.4f);
            s.my = 25.f * std::sin(tt * 0.4f);
            s.mz = 10.f;
            ok = true;
        }
#endif
        if (ok) {
            if (s.accel) {
                // Low-pass the accel so a still device reads steady (kills jitter).
                constexpr float A = 0.12f;
                ax_ += A * (s.ax - ax_);
                ay_ += A * (s.ay - ay_);
                az_ += A * (s.az - az_);
                grav_g_ = std::sqrt(ax_ * ax_ + ay_ * ay_ + az_ * az_);
                const float denom = std::sqrt(ay_ * ay_ + az_ * az_);
                pitch_ = std::atan2(-ax_, denom < 1e-4f ? 1e-4f : denom) * 180.f / kPi - pitch0_;
                roll_ = std::atan2(ay_, az_) * 180.f / kPi - roll0_;
                // Tilt of the back from horizontal: 0deg = flat on its back, 90deg =
                // standing on the bottom edge. Switch at the user threshold with a
                // +/-4deg hysteresis band so holding it doesn't flicker.
                const float ratio = grav_g_ > 1e-3f ? std::clamp(std::fabs(az_) / grav_g_, 0.f, 1.f) : 1.f;
                tilt_deg_ = std::acos(ratio) * 180.f / kPi;
                if (!standing_ && tilt_deg_ > static_cast<float>(orient_threshold_) + 4.f) standing_ = true;
                else if (standing_ && tilt_deg_ < static_cast<float>(orient_threshold_) - 4.f) standing_ = false;
                flat_ = !standing_;
            }
            if (s.mag) {
                mx_min_ = std::min(mx_min_, s.mx);
                mx_max_ = std::max(mx_max_, s.mx);
                my_min_ = std::min(my_min_, s.my);
                my_max_ = std::max(my_max_, s.my);
                mz_min_ = std::min(mz_min_, s.mz);
                mz_max_ = std::max(mz_max_, s.mz);
                // Low-pass the mag too (heading is very noise-sensitive).
                constexpr float M = 0.15f;
                mxf_ += M * (s.mx - mxf_);
                myf_ += M * (s.my - myf_);
                mzf_ += M * (s.mz - mzf_);
                const float mx = mxf_ - (mx_min_ + mx_max_) * 0.5f;  // hard-iron (all 3 axes)
                const float my = myf_ - (my_min_ + my_max_) * 0.5f;
                const float mz = mzf_ - (mz_min_ + mz_max_) * 0.5f;
                // Gimbal-lock-free tilt-compensated heading via cross products.
                // Flat: bearing of the top/long edge (device X). Standing on the
                // bottom edge: bearing of the screen face into the room (−Z), so
                // yawing in place on the table tracks north correctly.
                const float an = grav_g_ > 1e-3f ? grav_g_ : 1.f;
                const float ux = ax_ / an, uy = ay_ / an, uz = az_ / an;  // up (accel)
                const float mdu = mx * ux + my * uy + mz * uz;
                const float nx = mx - mdu * ux, ny = my - mdu * uy, nz = mz - mdu * uz;      // north-h
                const float ex = uy * nz - uz * ny, ey = uz * nx - ux * nz, ez = ux * ny - uy * nx;  // east
                const float Px = flat_ ? 1.f : 0.f, Py = 0.f, Pz = flat_ ? 0.f : -1.f;
                const float pdu = Px * ux + Py * uy + Pz * uz;
                const float px = Px - pdu * ux, py = Py - pdu * uy, pz = Pz - pdu * uz;
                const float plen = std::sqrt(px * px + py * py + pz * pz);
                if (plen > 1e-4f) {
                    float hd = std::atan2(px * ex + py * ey + pz * ez, px * nx + py * ny + pz * nz) * 180.f / kPi;
                    if (hd < 0) hd += 360.f;
                    heading_deg_ = hd;
                }
                mag_cal_ = (mx_max_ - mx_min_) > 5.f && (my_max_ - my_min_) > 5.f &&
                           (mz_max_ - mz_min_) > 5.f;
                field_ut_ = std::sqrt(mxf_ * mxf_ + myf_ * myf_ + mzf_ * mzf_);
            }
        }
    }

    // Section stays where the user put it (Left/Right). Only the VIEW inside it
    // changes with orientation (flat on a table vs standing upright).

    // Smooth followers (~120ms, pocket-zero bubble/ruler/compass rule).
    bubx_.set(std::clamp(roll_ / 30.f, -1.f, 1.f));
    buby_.set(std::clamp(-pitch_ / 30.f, -1.f, 1.f));
    horizon_.set(roll_);
    bubx_.tick(static_cast<float>(dt), 350.f);  // heavier smoothing: bubble should sit still
    buby_.tick(static_cast<float>(dt), 350.f);
    horizon_.tick(static_cast<float>(dt), 200.f);
    // Compass rose rotation smoothed with wrap handling.
    if (heading_deg_ >= 0.f) {
        float d = heading_deg_ - rose_.value;
        while (d > 180.f) d -= 360.f;
        while (d < -180.f) d += 360.f;
        rose_.target = rose_.value + d;
        rose_.tick(static_cast<float>(dt), 120.f);
    }

    const float g_now = grav_g_ > 1e-3f ? grav_g_ : 1.f;
    const StandingLean stand = standing_lean(ax_, ay_, az_, g_now);

    const int sec = tabs_.active();
    const auto tok = tokens();
    if (big_ && cap_) {
        if (sec == 0) {  // Level
            // Standing: same "from vertical" number as Angle (not pitch/roll magnitude).
            const float tilt = flat_ ? std::sqrt(pitch_ * pitch_ + roll_ * roll_) : stand.from_vertical_deg;
            lv_label_set_text_fmt(big_, "%.1f\xC2\xB0", tilt);
            if (flat_) {
                lv_label_set_text_fmt(cap_, "%s\n%s", i18n::ltr(sfmt("R%+.0f P%+.0f  %.2fg", roll_, pitch_, grav_g_)).c_str(), // i18n-ignore: unit
                                      tilt < 1.5f ? tr("LEVEL (<1.5°)") : tr("centre the bubble"));
            } else {
                // i18n: max 170 px at 12
                lv_label_set_text(cap_, (sfmt(tr("lean %+.0f  %.2fg"), stand.lateral_deg, grav_g_) + "\n" +
                                         (tilt < 1.5f ? tr("LEVEL (<1.5°)") : tr("plumb the edge"))).c_str());
            }
            lv_obj_set_style_text_color(big_, mix_level_color(level_green_t(tilt), tok.ink), 0);
        } else if (sec == 1) {  // Angle finder: 0 at the rest position
            // Flat: tilt from horizontal. Standing: lean from vertical (same as Level).
            const float ang = flat_ ? tilt_deg_ : stand.from_vertical_deg;
            lv_label_set_text_fmt(big_, "%.0f\xC2\xB0", ang);
            // i18n: max 170 px at 12
            const char* gravity = zeroed_ ? tr("grav %.2fg  zero:set") : tr("grav %.2fg  zero:none");
            lv_label_set_text(cap_, (std::string(flat_ ? tr("from horizontal") : tr("from vertical")) + "\n" +
                                     sfmt(gravity, grav_g_)).c_str());
            lv_obj_set_style_text_color(big_, mix_level_color(level_green_t(std::fabs(ang)), tok.ink), 0);
        } else {  // Compass
            lv_obj_set_style_text_color(big_, tok.ink, 0);
            if (!imu_.info().has_mag) {
                lv_label_set_text(big_, "--");
                lv_label_set_text(cap_, "no magnetometer"); // i18n-ignore: error
            } else if (!mag_cal_) {
                const float range = std::min({mx_max_ - mx_min_, my_max_ - my_min_, mz_max_ - mz_min_});
                const int pct = std::clamp(static_cast<int>(range / 25.f * 100.f), 0, 99);
                lv_label_set_text(big_, "cal"); // i18n-ignore: code
                // i18n: max 170 px at 12
                lv_label_set_text(cap_, sfmt(tr("rotate + Tab\ncalib %d%%"), pct).c_str());
            } else {
                lv_label_set_text_fmt(big_, "%.0f\xC2\xB0", heading_deg_);
                lv_label_set_text_fmt(cap_, "%s  %.0f uT\n%s", cardinal(heading_deg_), field_ut_, // i18n-ignore: unit
                                      imu_.info().mag_name.empty() ? "BMM150" : imu_.info().mag_name.c_str()); // i18n-ignore: name
            }
        }
    }
    draw();
}

void LevelScreen::draw() {
    if (!draw_ || !draw_->data) return;
    auto* data = static_cast<uint8_t*>(draw_->data);
    const uint16_t bg = pack565(8, 10, 14);
    for (int y = 0; y < h_; ++y)
        for (int x = 0; x < w_; ++x) reinterpret_cast<uint16_t*>(data + y * stride_)[x] = bg;

    const int cx = w_ / 2, cy = h_ / 2;
    const int R = std::min(cx, cy) - 3;
    const uint16_t ringc = pack565(80, 90, 110);
    const uint16_t guide = pack565(40, 46, 58);
    const uint16_t fg = pack565(120, 200, 255);
    const uint16_t ok = pack565(0x39, 0xFF, 0x14);
    const uint16_t north = pack565(255, 80, 80);
    const int sec = tabs_.active();
    const float g_draw = grav_g_ > 1e-3f ? grav_g_ : 1.f;

    if (sec == 0) {  // ---- LEVEL ----
        const StandingLean stand = standing_lean(ax_, ay_, az_, g_draw);
        const float tilt = flat_ ? std::sqrt(pitch_ * pitch_ + roll_ * roll_) : stand.from_vertical_deg;
        const uint16_t bub =
            mix_level_565(level_green_t(flat_ ? tilt : std::fabs(stand.lateral_deg)), fg, ok);
        if (flat_) {
            // Bullseye, looking down at the table.
            ring(data, stride_, w_, h_, cx, cy, R, ringc);
            ring(data, stride_, w_, h_, cx, cy, R / 2, pack565(50, 56, 70));
            const int bx = cx + static_cast<int>(bubx_.value * (R - 6));
            const int by = cy + static_cast<int>(buby_.value * (R - 6));
            disc(data, stride_, w_, h_, bx, by, 6, bub);
        } else {
            // Standing: horizontal spirit tube; bubble centres when plumb.
            const int tw = w_ - 16, th = 18;
            const int x0 = cx - tw / 2, y0 = cy - th / 2;
            for (int x = x0; x <= x0 + tw; ++x) {
                put_px(data, stride_, w_, h_, x, y0, ringc);
                put_px(data, stride_, w_, h_, x, y0 + th, ringc);
            }
            for (int y = y0; y <= y0 + th; ++y) {
                put_px(data, stride_, w_, h_, cx - 8, y, guide);
                put_px(data, stride_, w_, h_, cx + 8, y, guide);
            }
            const float lean_n = std::clamp(stand.lateral_deg / 30.f, -1.f, 1.f);
            const int bx = cx + static_cast<int>(lean_n * (tw / 2 - 8));
            disc(data, stride_, w_, h_, bx, cy, 7, bub);
        }
    } else if (sec == 1) {  // ---- ANGLE ----
        const StandingLean stand = standing_lean(ax_, ay_, az_, g_draw);
        const float ang = flat_ ? tilt_deg_ : stand.from_vertical_deg;
        const uint16_t stroke = mix_level_565(level_green_t(std::fabs(ang)), fg, ok);
        if (flat_) {
            // Surface horizon tilting by roll.
            const float a = horizon_.value * kPi / 180.f;
            const int dx = static_cast<int>(std::cos(a) * (R - 2));
            const int dy = static_cast<int>(std::sin(a) * (R - 2));
            line(data, stride_, w_, h_, cx - dx, cy + dy, cx + dx, cy - dy, stroke);
            for (int x = 0; x < w_; x += 2) put_px(data, stride_, w_, h_, x, cy, guide);
        } else {
            // Standing: centre-pivoted needle, upright when the strong axis is plumb.
            const int ncx = w_ / 2, ncy = h_ / 2;
            const int nr = std::min(ncx, ncy) - 3;
            for (int y = ncy - nr; y <= ncy + nr; y += 2) put_px(data, stride_, w_, h_, ncx, y, guide);
            const float lean = stand.lateral_deg * kPi / 180.f;
            const int ex = ncx + static_cast<int>(std::sin(lean) * nr);
            const int ey = ncy - static_cast<int>(std::cos(lean) * nr);
            line(data, stride_, w_, h_, ncx, ncy, ex, ey, stroke);
            disc(data, stride_, w_, h_, ncx, ncy, 2, pack565(200, 210, 230));
        }
    } else {  // ---- COMPASS ----
        const bool ready = imu_.info().has_mag && mag_cal_ && heading_deg_ >= 0.f;
        if (flat_) {
            // Top-down rose: ticks every 15°, longer on cardinals, N/S/E/W + north needle.
            ring(data, stride_, w_, h_, cx, cy, R, ringc);
            ring(data, stride_, w_, h_, cx, cy, R - 1, pack565(50, 56, 70));
            if (ready) {
                for (int b = 0; b < 360; b += 15) {
                    const float t = (static_cast<float>(b) - rose_.value - 90.f) * kPi / 180.f;
                    const bool card = (b % 90 == 0);
                    const bool major = (b % 45 == 0);
                    const int inset = card ? ui::px(16) : (major ? ui::px(11) : ui::px(7));
                    const uint16_t col = (b == 0) ? north : (card ? pack565(200, 210, 230) : ringc);
                    line(data, stride_, w_, h_, cx + static_cast<int>(std::cos(t) * (R - inset)),
                         cy + static_cast<int>(std::sin(t) * (R - inset)),
                         cx + static_cast<int>(std::cos(t) * R), cy + static_cast<int>(std::sin(t) * R),
                         col);
                    if (card) {
                        const char letter = (b == 0) ? 'N' : (b == 90) ? 'E' : (b == 180) ? 'S' : 'W';
                        const int lx = cx + static_cast<int>(std::cos(t) * (R - 24)) - 2;
                        const int ly = cy + static_cast<int>(std::sin(t) * (R - 24)) - 3;
                        blit_letter(data, stride_, w_, h_, lx, ly, letter, col);
                    }
                }
                // North needle (triangle pointing to N on the rose).
                const float nt = (0.f - rose_.value - 90.f) * kPi / 180.f;
                const float ct = std::cos(nt), st = std::sin(nt);
                const int tip_x = cx + static_cast<int>(ct * (R - ui::px(18)));
                const int tip_y = cy + static_cast<int>(st * (R - ui::px(18)));
                const int base_x = cx + static_cast<int>(ct * ui::px(4));
                const int base_y = cy + static_cast<int>(st * ui::px(4));
                const int px = static_cast<int>(-st * 5), py = static_cast<int>(ct * 5);
                triangle(data, stride_, w_, h_, tip_x, tip_y, base_x + px, base_y + py, base_x - px,
                         base_y - py, north);
            }
            // Fixed index at the top of the ring.
            triangle(data, stride_, w_, h_, cx, cy - R - 1, cx - 4, cy - R + 7, cx + 4, cy - R + 7, ok);
            disc(data, stride_, w_, h_, cx, cy, 3, pack565(200, 210, 230));
        } else {
            // Standing: horizontal heading tape with 15° ticks + N/S/E/W.
            const int ty = cy;
            for (int x = 0; x < w_; ++x) put_px(data, stride_, w_, h_, x, ty + 10, guide);
            if (ready) {
                const float px_per_deg = static_cast<float>(w_) / 120.f;  // ~120deg visible
                for (int b = 0; b < 360; b += 15) {
                    float rel = static_cast<float>(b) - rose_.value;
                    while (rel > 180.f) rel -= 360.f;
                    while (rel < -180.f) rel += 360.f;
                    const int x = cx + static_cast<int>(rel * px_per_deg);
                    if (x < 2 || x > w_ - 2) continue;
                    const bool card = (b % 90 == 0);
                    const uint16_t col = (b == 0) ? north : (card ? pack565(200, 210, 230) : ringc);
                    const int hh = card ? 10 : 5;
                    for (int y = ty - hh; y <= ty + hh; ++y) put_px(data, stride_, w_, h_, x, y, col);
                    if (card) {
                        const char letter = (b == 0) ? 'N' : (b == 90) ? 'E' : (b == 180) ? 'S' : 'W';
                        blit_letter(data, stride_, w_, h_, x - 2, ty + 12, letter, col);
                    }
                }
            }
            triangle(data, stride_, w_, h_, cx, ty - 14, cx - 4, ty - 6, cx + 4, ty - 6, ok);
            line(data, stride_, w_, h_, cx, ty - 6, cx, ty + 12, ok);
        }
    }
    if (canvas_) lv_obj_invalidate(canvas_);
}

void LevelScreen::zero_or_calibrate() {
    if (tabs_.active() == 2) {
        // Restart compass calibration (hard-iron min/max sweep, all 3 axes).
        mx_min_ = my_min_ = mz_min_ = 1e9f;
        mx_max_ = my_max_ = mz_max_ = -1e9f;
        mag_cal_ = false;
    } else if (zeroed_) {
        // Tab again clears the zero (pocket-zero unzero).
        pitch0_ = 0.f;
        roll0_ = 0.f;
        zeroed_ = false;
    } else {
        // Zero the level here.
        pitch0_ += pitch_;
        roll0_ += roll_;
        zeroed_ = true;
    }
}

void LevelScreen::sync_chrome() {
    update_hint();
}

bool LevelScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ESC) return KvxScreen::handle_key(key);
    if (!imu_ok_) return KvxScreen::handle_key(key);
    if (key == LV_KEY_LEFT) {
        manual_until_ = lv_tick_get() + 6000;
        tabs_.cycle(-1);
        return true;
    }
    if (key == LV_KEY_RIGHT) {
        manual_until_ = lv_tick_get() + 6000;
        tabs_.cycle(1);
        return true;
    }
    if (key == LV_KEY_UP) {
        orient_threshold_ = std::clamp(orient_threshold_ + 5, 20, 80);
        save_threshold();
        update_hint();
        return true;
    }
    if (key == LV_KEY_DOWN) {
        orient_threshold_ = std::clamp(orient_threshold_ - 5, 20, 80);
        save_threshold();
        update_hint();
        return true;
    }
    if (key == LV_KEY_ENTER || key == ' ') {
        hold_ = !hold_;
        sync_chrome();
        return true;
    }
    if (key == platform::kKeyTab) {
        zero_or_calibrate();
        return true;
    }
    return KvxScreen::handle_key(key);
}

void LevelScreen::update_hint() {
    if (!hint_mode_ || !hint_keys_) return;
    // i18n: each max 170 px at 10
    if (hold_) {
        lv_label_set_text(hint_mode_, tr("HELD"));
        lv_label_set_text(hint_keys_, tr("Enter resume"));
    } else {
        lv_label_set_text(hint_mode_, sfmt(tr("L/R mode  U/D %d°"), orient_threshold_).c_str());
        lv_label_set_text(hint_keys_, tr("Enter hold   Tab zero"));
    }
}

void LevelScreen::load_threshold() {
    std::ifstream in(tools::config_file("level_orient.txt"));
    int v = 0;
    if (in && (in >> v) && v >= 20 && v <= 80) orient_threshold_ = v;
}

void LevelScreen::save_threshold() {
    std::ofstream out(tools::config_file("level_orient.txt"), std::ios::trunc);
    if (out) out << orient_threshold_ << "\n";
}

std::array<view::widgets::ActionSlot, 5> LevelScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_ARROW_LEFT, [this]() { if (imu_ok_) tabs_.cycle(-1); }},
        {view::ICON_CHECK, [this]() { if (imu_ok_) { hold_ = !hold_; sync_chrome(); } }},
        {view::ICON_ARROW_RIGHT, [this]() { if (imu_ok_) tabs_.cycle(1); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen

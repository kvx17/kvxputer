#include "motion_screen.h"

#include "asset_manager.h"
#include "instrument.h"
#include "i18n.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace screen {
namespace {

constexpr int kBarW = ui::px(150);
constexpr int kListRowH = ui::px(16);
constexpr int kListTop = ui::px(18);
constexpr size_t kImpactCap = 64;

uint16_t pack565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
void put_px(uint8_t* data, int stride, int w, int h, int x, int y, uint16_t c) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    reinterpret_cast<uint16_t*>(data + y * stride)[x] = c;
}

void set_hidden(lv_obj_t* obj, bool hide) {
    if (!obj) return;
    if (hide) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

} // namespace

MotionScreen::MotionScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    std::string err;
    imu_ok_ = imu_.open(err) && imu_.info().has_accel;
    init();
}

MotionScreen::~MotionScreen() {
    if (timer_) lv_timer_delete(timer_);
    if (canvas_ && lv_obj_is_valid(canvas_)) lv_obj_delete(canvas_);
    if (draw_) lv_draw_buf_destroy(draw_);
}

void MotionScreen::build() {
    auto* root = content();
    const auto tok = tokens();
    make_header(root, tr("Motion"));

    auto* font = assets().load_standard_font(12);
    list_font_ = font ? font : KVX_FONT(12);

    if (!imu_ok_) {
        notice_ = lv_label_create(root);
        auto* nfont = assets().load_standard_font(13);
        lv_obj_set_style_text_font(notice_, nfont ? nfont : KVX_FONT(14), 0);
        lv_obj_set_style_text_color(notice_, tok.ink, 0);
        lv_obj_set_width(notice_, ui::px(300));
        lv_label_set_long_mode(notice_, LV_LABEL_LONG_WRAP);
        lv_obj_align(notice_, LV_ALIGN_CENTER, 0, 0);
        lv_label_set_text(notice_,
                          tr("Accelerometer not found.\n\nMotion is only available on the initial "
                             "Kickstarter Cardputer (BMI270)."));
        return;
    }

    chip_ = view::widgets::make_status_chip(root, tr("LIVE"), view::StatusPillKind::Ok, font, tok);

    auto* big = assets().load_standard_font(28);
    mag_lbl_ = view::widgets::make_readout(root, big, tok);
    lv_obj_set_pos(mag_lbl_, ui::px(8), ui::px(18));

    imp_cap_ = view::widgets::make_caption(root, font, tok);
    lv_obj_set_width(imp_cap_, ui::px(118));
    lv_obj_set_height(imp_cap_, ui::px(14));
    lv_label_set_long_mode(imp_cap_, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(imp_cap_, ui::px(8), ui::px(52));

    const char* names[3] = {"X", "Y", "Z"};
    const int bar_x = ui::px(150);
    const int bar_w = ui::px(110);
    for (int i = 0; i < 3; ++i) {
        const int y = ui::px(24) + i * ui::px(15);
        axis_lbl_[i] = lv_label_create(root);
        lv_obj_set_style_text_font(axis_lbl_[i], font ? font : KVX_FONT(12), 0);
        lv_obj_set_style_text_color(axis_lbl_[i], tok.ink_dim, 0);
        lv_obj_set_pos(axis_lbl_[i], ui::px(130), y - ui::px(2));
        lv_label_set_text(axis_lbl_[i], names[i]);

        auto* track = lv_obj_create(root);
        lv_obj_remove_style_all(track);
        lv_obj_set_size(track, bar_w, ui::px(7));
        lv_obj_set_pos(track, bar_x, y);
        lv_obj_set_style_radius(track, ui::px(3), 0);
        lv_obj_set_style_bg_color(track, tok.surface, 0);
        lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
        axis_track_[i] = track;

        auto* fill = lv_obj_create(track);
        lv_obj_remove_style_all(fill);
        lv_obj_set_size(fill, 0, ui::px(7));
        lv_obj_align(fill, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_set_style_radius(fill, ui::px(3), 0);
        lv_obj_set_style_bg_color(fill, tok.accent, 0);
        lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
        axis_bar_[i] = fill;
    }

    w_ = view::kScreenWidth;
    h_ = view::kContentHeight - ui::px(74);
    if (h_ < 40) h_ = 40;
    draw_ = lv_draw_buf_create(w_, h_, LV_COLOR_FORMAT_RGB565, 0);
    if (draw_ && draw_->data) {
        stride_ = static_cast<int>(draw_->header.stride);
        canvas_ = lv_canvas_create(root);
        lv_canvas_set_draw_buf(canvas_, draw_);
        lv_obj_set_pos(canvas_, 0, ui::px(72));
        lv_obj_remove_flag(canvas_, LV_OBJ_FLAG_SCROLLABLE);
    }

    list_status_ = lv_label_create(root);
    lv_label_set_text(list_status_, tr("impacts"));
    lv_obj_set_style_text_font(list_status_, list_font_, 0);
    lv_obj_set_style_text_color(list_status_, tok.ink_dim, 0);
    lv_label_set_long_mode(list_status_, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(list_status_, view::kScreenWidth - ui::px(8));
    lv_obj_align(list_status_, LV_ALIGN_TOP_LEFT, ui::px(4), kListTop);
    set_hidden(list_status_, true);

    list_grid_ = lv_obj_create(root);
    lv_obj_remove_style_all(list_grid_);
    lv_obj_set_size(list_grid_, view::kScreenWidth, view::kContentHeight - (kListTop + ui::px(12)));
    lv_obj_align(list_grid_, LV_ALIGN_TOP_LEFT, 0, kListTop + ui::px(12));
    lv_obj_clear_flag(list_grid_, LV_OBJ_FLAG_SCROLLABLE);
    set_hidden(list_grid_, true);

    list_empty_ = lv_label_create(root);
    lv_label_set_text(list_empty_, tr("No impacts yet"));
    lv_obj_set_style_text_font(list_empty_, list_font_, 0);
    lv_obj_set_style_text_color(list_empty_, tok.ink_dim, 0);
    lv_obj_align(list_empty_, LV_ALIGN_TOP_LEFT, ui::px(8), kListTop + kListRowH + ui::px(18));
    set_hidden(list_empty_, true);

    trace_.assign(static_cast<size_t>(w_), 1.f);
    timer_ = lv_timer_create(timer_cb, 40, this);
    draw();
}

void MotionScreen::timer_cb(lv_timer_t* t) {
    auto* self = static_cast<MotionScreen*>(lv_timer_get_user_data(t));
    if (self) self->on_timer();
}

void MotionScreen::on_timer() {
    platform::ImuSample s;
    std::string err;
    if (!imu_.read(s, err) || !s.accel) return;

    const float mag = std::sqrt(s.ax * s.ax + s.ay * s.ay + s.az * s.az);
    trace_.push_back(mag);
    while (trace_.size() > static_cast<size_t>(w_)) trace_.pop_front();

    const bool shake = mag >= threshold_;
    if (shake) {
        above_ = true;
        if (mag >= peak_cur_) {
            peak_cur_ = mag;
            peak_ax_ = s.ax;
            peak_ay_ = s.ay;
            peak_az_ = s.az;
        }
    } else if (above_) {
        above_ = false;
        ++impact_n_;
        Impact imp;
        imp.n = impact_n_;
        imp.peak = peak_cur_;
        imp.ax = peak_ax_;
        imp.ay = peak_ay_;
        imp.az = peak_az_;
        impacts_.push_back(imp);
        while (impacts_.size() > kImpactCap) impacts_.erase(impacts_.begin());
        char buf[24];
        std::snprintf(buf, sizeof(buf), "#%d %.1fg", impact_n_, peak_cur_);
        latest_cap_ = buf;
        peak_cur_ = 0.f;
        if (mode_ == Mode::List) {
            list_sel_ = static_cast<int>(impacts_.size()) - 1;
            refresh_list();
        }
    }

    if (mode_ == Mode::Live) {
        if (mag_lbl_) lv_label_set_text_fmt(mag_lbl_, "%.2f g", mag);
        const float av[3] = {s.ax, s.ay, s.az};
        for (int i = 0; i < 3; ++i) {
            if (axis_bar_[i])
                lv_obj_set_width(axis_bar_[i],
                                 std::clamp(static_cast<int>(std::fabs(av[i]) / 2.f * kBarW), 0, kBarW));
        }
        if (imp_cap_) lv_label_set_text(imp_cap_, latest_cap_.empty() ? tr("no impacts") : latest_cap_.c_str());
        const auto tok = tokens();
        if (chip_)
            view::set_status_pill(chip_, shake ? tr("SHAKE") : tr("LIVE"),
                                  shake ? view::StatusPillKind::Busy : view::StatusPillKind::Ok, tok);
        draw();
    }
}

void MotionScreen::draw() {
    if (!draw_ || !draw_->data || mode_ != Mode::Live) return;
    auto* data = static_cast<uint8_t*>(draw_->data);
    const uint16_t bg = pack565(8, 10, 14);
    for (int yy = 0; yy < h_; ++yy)
        for (int xx = 0; xx < w_; ++xx) reinterpret_cast<uint16_t*>(data + yy * stride_)[xx] = bg;

    auto y_of = [&](float g) { return h_ - 1 - static_cast<int>(std::clamp(g / 3.f, 0.f, 1.f) * (h_ - 2)); };
    const uint16_t basec = pack565(40, 46, 58);
    for (int x = 0; x < w_; x += 2) put_px(data, stride_, w_, h_, x, y_of(1.f), basec);
    const uint16_t thr = pack565(120, 60, 60);
    for (int x = 0; x < w_; x += 2) put_px(data, stride_, w_, h_, x, y_of(threshold_), thr);

    const uint16_t line = pack565(80, 220, 255);
    int prev = y_of(trace_.empty() ? 1.f : trace_.front());
    for (size_t x = 0; x < trace_.size() && static_cast<int>(x) < w_; ++x) {
        const int y = y_of(trace_[x]);
        int y0 = std::min(prev, y), y1 = std::max(prev, y);
        for (int yy = y0; yy <= y1; ++yy) put_px(data, stride_, w_, h_, static_cast<int>(x), yy, line);
        prev = y;
    }
    if (canvas_) lv_obj_invalidate(canvas_);
}

void MotionScreen::set_mode(Mode mode) {
    if (!imu_ok_ || mode_ == mode) return;
    mode_ = mode;
    const bool list = mode_ == Mode::List;
    set_hidden(chip_, list);
    set_hidden(mag_lbl_, list);
    set_hidden(imp_cap_, list);
    set_hidden(canvas_, list);
    for (int i = 0; i < 3; ++i) {
        set_hidden(axis_lbl_[i], list);
        set_hidden(axis_track_[i], list);
    }
    set_hidden(list_status_, !list);
    set_hidden(list_grid_, !list);
    set_hidden(list_empty_, !list);
    if (list) {
        if (!impacts_.empty()) list_sel_ = static_cast<int>(impacts_.size()) - 1;
        refresh_list();
    } else {
        draw();
    }
}

void MotionScreen::clear_impacts() {
    impacts_.clear();
    latest_cap_.clear();
    impact_n_ = 0;
    peak_cur_ = 0.f;
    list_sel_ = 0;
    if (imp_cap_) lv_label_set_text(imp_cap_, tr("no impacts"));
    if (mode_ == Mode::List) refresh_list();
}

void MotionScreen::refresh_list() {
    if (!list_grid_) return;
    const auto tok = tokens();
    lv_obj_clean(list_grid_);

    const int count = static_cast<int>(impacts_.size());
    if (list_status_) {
        lv_label_set_text_fmt(list_status_, tr("impacts  %d"), count);
    }
    if (list_empty_) {
        if (count == 0) lv_obj_clear_flag(list_empty_, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(list_empty_, LV_OBJ_FLAG_HIDDEN);
    }
    if (count == 0) return;
    if (list_sel_ < 0) list_sel_ = 0;
    if (list_sel_ >= count) list_sel_ = count - 1;

    // Wardrive-style columns: # / Peak / X / Y / Z
    constexpr int kCols = 5;
    const int widths[kCols] = {40, 56, 70, 70, 70};
    const char* headers[kCols] = {"#", tr("Peak"), "X", "Y", "Z"};

    const int grid_h = view::kContentHeight - (kListTop + ui::px(12));
    const int vis_rows = std::max(1, (grid_h - kListRowH) / kListRowH);
    int start = list_sel_ - vis_rows / 2;
    if (start < 0) start = 0;
    if (start > count - vis_rows) start = std::max(0, count - vis_rows);

    auto add_cell = [&](lv_obj_t* parent, int x, int w, const char* text, bool header, bool row_sel) {
        auto* box = lv_obj_create(parent);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, w, kListRowH);
        lv_obj_set_pos(box, x, 0);
        lv_obj_set_style_bg_opa(box, row_sel && !header ? LV_OPA_40 : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(box, tok.surface_sel, 0);
        auto* label = lv_label_create(box);
        lv_label_set_text(label, text);
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(label, std::max(ui::px(1), w - ui::px(4)));
        lv_obj_set_style_text_font(label, list_font_, 0);
        lv_obj_set_style_text_color(label, header ? tok.ink_dim : (row_sel ? tok.ink : tok.ink_dim), 0);
        lv_obj_align(label, LV_ALIGN_LEFT_MID, ui::px(2), 0);
    };

    auto paint_line = [&](lv_obj_t* line, int data_row, bool header) {
        char buf[kCols][16];
        const char* texts[kCols];
        if (header) {
            for (int c = 0; c < kCols; ++c) texts[c] = headers[c];
        } else {
            const Impact& imp = impacts_[static_cast<size_t>(data_row)];
            std::snprintf(buf[0], sizeof(buf[0]), "%d", imp.n);
            std::snprintf(buf[1], sizeof(buf[1]), "%.2fg", static_cast<double>(imp.peak));
            std::snprintf(buf[2], sizeof(buf[2]), "%+.2f", static_cast<double>(imp.ax));
            std::snprintf(buf[3], sizeof(buf[3]), "%+.2f", static_cast<double>(imp.ay));
            std::snprintf(buf[4], sizeof(buf[4]), "%+.2f", static_cast<double>(imp.az));
            for (int c = 0; c < kCols; ++c) texts[c] = buf[c];
        }
        int x = 0;
        const bool row_sel = !header && data_row == list_sel_;
        for (int c = 0; c < kCols; ++c) {
            add_cell(line, x, widths[c], texts[c], header, row_sel);
            x += widths[c];
        }
    };

    auto* head = lv_obj_create(list_grid_);
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, view::kScreenWidth, kListRowH);
    lv_obj_set_pos(head, 0, 0);
    lv_obj_set_style_border_side(head, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(head, ui::px(1), 0);
    lv_obj_set_style_border_color(head, tok.rule, 0);
    lv_obj_set_style_border_opa(head, LV_OPA_COVER, 0);
    paint_line(head, 0, true);

    for (int r = 0; r < vis_rows; ++r) {
        const int index = start + r;
        if (index >= count) break;
        auto* line = lv_obj_create(list_grid_);
        lv_obj_remove_style_all(line);
        lv_obj_set_size(line, view::kScreenWidth, kListRowH);
        lv_obj_set_pos(line, 0, kListRowH + r * kListRowH);
        if (index == list_sel_) {
            lv_obj_set_style_border_side(line, LV_BORDER_SIDE_BOTTOM, 0);
            lv_obj_set_style_border_width(line, ui::px(1), 0);
            lv_obj_set_style_border_color(line, tok.accent, 0);
            lv_obj_set_style_border_opa(line, LV_OPA_COVER, 0);
        }
        paint_line(line, index, false);
    }
}

void MotionScreen::move_list(int delta) {
    if (impacts_.empty()) return;
    const int count = static_cast<int>(impacts_.size());
    list_sel_ = (list_sel_ + delta + count) % count;
    refresh_list();
}

bool MotionScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ESC) return KvxScreen::handle_key(key);
    if (!imu_ok_) return KvxScreen::handle_key(key);

    if (key == '5') {
        set_mode(Mode::Live);
        return true;
    }
    if (key == '7') {
        set_mode(Mode::List);
        return true;
    }

    if (mode_ == Mode::List) {
        if (key == LV_KEY_UP || key == 'f' || key == 'F') {
            move_list(-1);
            return true;
        }
        if (key == LV_KEY_DOWN || key == 'x' || key == 'X') {
            move_list(1);
            return true;
        }
        if (key == LV_KEY_LEFT || key == 'z' || key == 'Z' || key == LV_KEY_RIGHT || key == 'c' ||
            key == 'C') {
            return true;  // consume; table is single-axis for now
        }
        if (key == LV_KEY_ENTER || key == ' ' || key == LV_KEY_DEL) {
            clear_impacts();
            return true;
        }
        return false;
    }

    if (key == LV_KEY_ENTER || key == ' ' || key == LV_KEY_DEL) {
        clear_impacts();
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> MotionScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_CH_TOOLS, [this]() { set_mode(Mode::Live); }, tr("Live")},
        {view::ICON_CHECK, [this]() { clear_impacts(); }},
        {view::ICON_MENU_DICT, [this]() { set_mode(Mode::List); }, tr("List")},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen

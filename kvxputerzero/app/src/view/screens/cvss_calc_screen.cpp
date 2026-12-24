#include "cvss_calc_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "theme.h"
#include "ui_const.h"
#include "widgets/instrument.h"

#include <cstdio>

namespace screen {
namespace {
constexpr int kColX[2] = {6, 162};
constexpr int kRowY0 = 58;
constexpr int kRowH = ui::px(17);
} // namespace

CvssCalcScreen::CvssCalcScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets,
                               const std::string& seed_vector)
    : KvxScreen(view_model, assets) {
    if (seed_vector.empty()) sel_ = tools::cvss::default_sel31();
    else tools::cvss::parse31(seed_vector, sel_);  // fills defaults for any missing metric
    init();
}

void CvssCalcScreen::build() {
    make_header(content(), "CVSS v3.1"); // i18n-ignore: name
    const auto tok = tokens();
    font_ = assets().load_standard_font(12);
    small_ = assets().load_standard_font(10);
    if (!font_) font_ = KVX_FONT(12);
    if (!small_) small_ = font_;
    const lv_font_t* big = assets().load_standard_font(18);
    if (!big) big = KVX_FONT(14);

    score_ = view::widgets::make_readout(content(), big, tok);
    lv_obj_set_pos(score_, ui::px(6), ui::px(22));

    severity_ = lv_label_create(content());
    lv_obj_set_style_text_font(severity_, font_, 0);
    lv_obj_set_pos(severity_, ui::px(92), ui::px(28));

    vector_ = lv_label_create(content());
    lv_obj_set_style_text_font(vector_, small_, 0);
    lv_obj_set_style_text_color(vector_, tok.ink_dim, 0);
    lv_label_set_long_mode(vector_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(vector_, view::kScreenWidth - ui::px(12));
    lv_obj_set_pos(vector_, ui::px(6), ui::px(44));

    const auto& metrics = tools::cvss::metrics31();
    rows_.assign(metrics.size(), nullptr);
    for (size_t i = 0; i < metrics.size(); ++i) {
        lv_obj_t* lbl = lv_label_create(content());
        lv_obj_set_style_text_font(lbl, font_, 0);
        lv_obj_set_style_pad_hor(lbl, ui::px(3), 0);
        lv_obj_set_style_radius(lbl, ui::px(2), 0);
        lv_obj_set_width(lbl, ui::px(150));
        const int col = (i < 4) ? 0 : 1;
        const int row = static_cast<int>(i) % 4;
        lv_obj_set_pos(lbl, kColX[col], kRowY0 + row * kRowH);
        rows_[i] = lbl;
    }
    refresh();
}

void CvssCalcScreen::refresh() {
    const auto tok = tokens();
    std::string severity;
    const double score = tools::cvss::base31(sel_, severity);
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%.1f", score);
    lv_label_set_text(score_, buf);
    lv_label_set_text(severity_, severity.c_str());
    lv_obj_set_style_text_color(severity_, lv_color_hex(0xF5F5F5), 0);
    lv_label_set_text(vector_, tools::cvss::vector31(sel_).c_str());

    const auto& metrics = tools::cvss::metrics31();
    for (size_t i = 0; i < metrics.size(); ++i) {
        const char id = sel_[i];
        const char* opt = "";
        for (const auto& o : metrics[i].opts)
            if (o.id == id) opt = trc("CVSS", o.label);
        std::string text = std::string(metrics[i].id) + "  " + opt;
        lv_label_set_text(rows_[i], text.c_str());
        const bool sel = static_cast<int>(i) == cur_;
        lv_obj_set_style_bg_color(rows_[i], tok.surface_sel, 0);
        lv_obj_set_style_bg_opa(rows_[i], sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(rows_[i], sel ? tok.accent : tok.ink, 0);
    }
}

void CvssCalcScreen::cycle(int dir) {
    const auto& opts = tools::cvss::metrics31()[static_cast<size_t>(cur_)].opts;
    int idx = 0;
    for (size_t k = 0; k < opts.size(); ++k)
        if (opts[k].id == sel_[static_cast<size_t>(cur_)]) idx = static_cast<int>(k);
    idx = (idx + dir + static_cast<int>(opts.size())) % static_cast<int>(opts.size());
    sel_[static_cast<size_t>(cur_)] = opts[static_cast<size_t>(idx)].id;
    refresh();
}

bool CvssCalcScreen::handle_key(uint32_t key) {
    const int n = static_cast<int>(tools::cvss::metrics31().size());
    switch (key) {
    case LV_KEY_UP: case 'f': case 'F': cur_ = (cur_ - 1 + n) % n; refresh(); return true;
    case LV_KEY_DOWN: case 'x': case 'X': cur_ = (cur_ + 1) % n; refresh(); return true;
    case LV_KEY_LEFT: case 'z': case 'Z': cycle(-1); return true;
    case LV_KEY_RIGHT: case 'c': case 'C': cycle(1); return true;
    case LV_KEY_ENTER: case '\r': cycle(1); return true;
    default: return false;  // Esc falls through to the base (back)
    }
}

std::array<view::widgets::ActionSlot, 5> CvssCalcScreen::nav_actions() {
    using Slot = view::widgets::ActionSlot; // i18n: labels max 44 px at 10
    return {Slot{view::ICON_ARROW_BACK, [this] { view_model().go_back(); }, trc("action bar", "Back")},
            Slot{view::ICON_CHECK, [this] { cycle(1); }, trc("action bar", "Change")},
            Slot{nullptr, nullptr, nullptr},
            Slot{nullptr, nullptr, nullptr},
            Slot{nullptr, nullptr, nullptr}};
}

} // namespace screen

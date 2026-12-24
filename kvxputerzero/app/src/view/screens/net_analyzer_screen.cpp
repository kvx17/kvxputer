#include "net_analyzer_screen.h"
#include "i18n.h"

#include "asset_manager.h"
#include "instrument.h"
#include "theme.h"
#include "ui_const.h"

#include <vector>

namespace screen {

NetAnalyzerScreen::NetAnalyzerScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    NetInstrument::Config cfg;
    cfg.link = NetInstrument::Link::Wired;
    cfg.caps_tool = model::ToolId::NetAnalyzer;
    cfg.data_slug = "net-analyzer";
    inst_ = std::make_unique<NetInstrument>(
        view_model, assets, std::move(cfg), [this](int delta) { move_strip(delta); },
        [this](NetInstrument::Tab tab) {
            if (!inst_) return;
            inst_->set_tab(tab);
            sync_strip();
        });
    init();
}

NetAnalyzerScreen::~NetAnalyzerScreen() = default;

void NetAnalyzerScreen::build() {
    auto* root = content();
    const auto tok = tokens();
    make_header(root, tr("Network Analyzer"));

    const lv_font_t* font = assets().load_standard_font(13);
    const lv_font_t* small = assets().load_standard_font(11);
    const lv_font_t* icon = assets().load_font("Phosphor-Fill.ttf", 14);

    chip_ = view::widgets::make_status_chip(root, "", view::StatusPillKind::Idle, small, tok);

    body_ = lv_obj_create(root);
    lv_obj_remove_style_all(body_);
    lv_obj_set_pos(body_, ui::px(4), ui::px(20));
    lv_obj_set_size(body_, view::kScreenWidth - ui::px(8), view::kContentHeight - ui::px(38));
    lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(body_, ui::px(2), 0);
    lv_obj_set_scroll_dir(body_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body_, LV_SCROLLBAR_MODE_OFF);

    std::vector<const char*> labels(NetInstrument::kTabNames,
                                    NetInstrument::kTabNames + NetInstrument::kTabCount);
    strip_ = std::make_unique<view::widgets::TabStrip>(root, labels, small, tok,
                                                       view::kContentHeight - view::widgets::TabStrip::kStripH);

    inst_->attach(body_, chip_, font, small, icon);
    inst_->start();
    sync_strip();
}

void NetAnalyzerScreen::move_strip(int delta) {
    if (!inst_ || !strip_) return;
    const int n = NetInstrument::kTabCount;
    int next = (static_cast<int>(inst_->tab()) + delta) % n;
    if (next < 0) next += n;
    inst_->set_tab(static_cast<NetInstrument::Tab>(next));
    sync_strip();
}

void NetAnalyzerScreen::sync_strip() {
    if (!strip_ || !inst_) return;
    strip_->set_active(static_cast<int>(inst_->tab()), tokens());
}

bool NetAnalyzerScreen::handle_key(uint32_t key) {
    if (inst_ && inst_->handle_key(key)) {
        sync_strip();
        return true;
    }
    // Fallback if instrument left 5/7 unhandled (e.g. while editing).
    if (key == '5') {
        if (inst_ && inst_->hscroll_table(-1)) return true;
        move_strip(-1);
        return true;
    }
    if (key == '7') {
        if (inst_ && inst_->hscroll_table(1)) return true;
        move_strip(1);
        return true;
    }
    return KvxScreen::handle_key(key);
}

const char* NetAnalyzerScreen::typing_hint() const {
    return inst_ ? inst_->typing_hint() : nullptr;
}

std::array<view::widgets::ActionSlot, 5> NetAnalyzerScreen::nav_actions() {
    // 4 back · 5 left tab · 6 ok · 7 right tab · 8 home (save prompt if scans)
    return {{
        {view::ICON_ARROW_BACK,
         [this]() {
             if (inst_) inst_->handle_back();
             else view_model().go_back();
         }},
        {view::ICON_ARROW_LEFT,
         [this]() {
             if (inst_ && inst_->table_can_hscroll()) {
                 inst_->hscroll_table(-1);
                 return;
             }
             move_strip(-1);
         }},
        {view::ICON_CHECK,
         [this]() {
             if (inst_) inst_->nav_check();
             sync_strip();
         }},
        {view::ICON_ARROW_RIGHT,
         [this]() {
             if (inst_ && inst_->table_can_hscroll()) {
                 inst_->hscroll_table(1);
                 return;
             }
             move_strip(1);
         }},
        {view::ICON_HOUSE,
         [this]() {
             if (inst_) inst_->request_exit(NetInstrument::ExitDest::Home);
             else view_model().go_home();
         }},
    }};
}

} // namespace screen

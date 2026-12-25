#include "ai_run_screen.h"

#include "ai_code.h"
#include "asset_manager.h"
#include "i18n.h"
#include "kvx_style.h"
#include "theme.h"
#include "ui_const.h"

namespace screen {

AiCodeRunScreen::AiCodeRunScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    rel_ = tools::ai_code_pending_run_rel();
    if (rel_.empty()) rel_ = tools::ai_code_active_file_rel();
    std::string err;
  tools::ai_code_read_file(rel_, script_text_, err);
    init();
}

AiCodeRunScreen::~AiCodeRunScreen() {
    cancel_ = true;
    if (timer_) {
        lv_timer_delete(timer_);
        timer_ = nullptr;
    }
    if (worker_.joinable()) worker_.join();
}

void AiCodeRunScreen::build() {
    make_header(content(), tr("Run script"));
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);

    status_ = lv_label_create(content());
    lv_obj_set_width(status_, view::kScreenWidth - ui::px(8));
    lv_label_set_long_mode(status_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(status_, font, 0);
    lv_obj_set_style_text_color(status_, tok.main, 0);
    lv_obj_align(status_, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(18));
    view::set_label_text(status_, (rel_.empty() ? tr("No script") : i18n::join(tr("Enter run"), " · ", rel_)).c_str());

    preview_ = lv_textarea_create(content());
    lv_obj_set_size(preview_, view::kScreenWidth - ui::px(8), ui::px(52));
    lv_obj_align(preview_, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(34));
    lv_obj_set_style_base_dir(preview_, LV_BASE_DIR_LTR, 0); // code
    lv_textarea_set_text(preview_, script_text_.c_str());
    lv_obj_add_flag(preview_, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_clear_flag(preview_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(preview_, tok.surface, 0);
    lv_obj_set_style_text_color(preview_, tok.ink_dim, 0);
    lv_obj_set_style_text_font(preview_, font, 0);

    list_ = view::make_list(content(), ui::px(90));
    bind_escape_back();
    timer_ = lv_timer_create(tick_cb, 120, this);
}

void AiCodeRunScreen::on_shown() {}

void AiCodeRunScreen::refuse() { view_model().show_page(model::AppPage::AiCodeProject); }

void AiCodeRunScreen::start_run() {
    if (running_ || rel_.empty()) return;
    running_ = true;
    finished_ = false;
    cancel_ = false;
    if (list_) lv_obj_clean(list_);
    lines_.clear();
    {
        std::lock_guard<std::mutex> lock(mu_);
        status_text_ = tr("running…");
        dirty_ = true;
    }
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this]() {
        int code = -1;
        std::string err;
        const bool ok = tools::ai_code_run_script(
            rel_, cancel_,
            [this](const std::string& line) {
                std::lock_guard<std::mutex> lock(mu_);
                pending_.push_back(line);
                dirty_ = true;
            },
            code, err);
        std::lock_guard<std::mutex> lock(mu_);
        status_text_ = ok ? sfmt(tr("done · exit %d"), code)
                          : (err.empty() ? ("exit " + std::to_string(code)) : err); // i18n-ignore: error
        dirty_ = true;
        running_ = false;
        finished_ = true;
    });
}

void AiCodeRunScreen::tick_cb(lv_timer_t* timer) {
    auto* self = static_cast<AiCodeRunScreen*>(lv_timer_get_user_data(timer));
    if (self) self->pump();
}

void AiCodeRunScreen::pump() {
    std::vector<std::string> add;
    std::string status;
    bool dirty = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        dirty = dirty_;
        dirty_ = false;
        add.swap(pending_);
        status = status_text_;
    }
    if (!add.empty() && list_) {
        const auto tok = tokens();
        const lv_font_t* font = assets().load_standard_font(12);
        for (const auto& line : add) {
            lines_.push_back(line);
            auto* row = view::make_log_row(list_, font ? font : KVX_FONT(12), tok);
            lv_obj_t* lbl = lv_obj_get_child(row, 0);
            if (lbl) lv_obj_set_style_base_dir(lbl, LV_BASE_DIR_LTR, 0); // script output
            if (lbl) lv_label_set_text(lbl, line.c_str());
        }
    }
    if (dirty && status_) view::set_label_text(status_, status.c_str());
}

std::array<view::widgets::ActionSlot, 5> AiCodeRunScreen::nav_actions() {
    using view::widgets::ActionSlot;
    return {
        ActionSlot{},
        ActionSlot{view::ICON_PLAY, [this]() { start_run(); }},
        ActionSlot{},
        ActionSlot{},
        ActionSlot{},
    };
}

bool AiCodeRunScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ESC) {
        if (running_) {
            cancel_ = true;
            return true;
        }
        refuse();
        return true;
    }
    if (key == LV_KEY_ENTER && !running_) {
        start_run();
        return true;
    }
    return KvxScreen::handle_key(key);
}

} // namespace screen
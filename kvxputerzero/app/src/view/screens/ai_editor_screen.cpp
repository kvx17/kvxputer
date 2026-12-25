#include "ai_editor_screen.h"

#include "ai_code.h"
#include "asset_manager.h"
#include "i18n.h"
#include "base_model.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

namespace screen {

AiCodeEditorScreen::AiCodeEditorScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    rel_ = tools::ai_code_active_file_rel();
    std::string err;
    if (!rel_.empty()) tools::ai_code_read_file(rel_, loaded_, err);
    init();
}

void AiCodeEditorScreen::build() {
    const std::string title = rel_.empty() ? tr("Editor") : rel_;
    make_header(content(), title.c_str());
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);

    input_ta_ = lv_textarea_create(content());
    lv_obj_set_size(input_ta_, view::kScreenWidth - ui::px(8), view::kContentHeight - ui::px(22));
    lv_obj_align(input_ta_, LV_ALIGN_TOP_MID, 0, ui::px(20));
    lv_obj_set_style_base_dir(input_ta_, LV_BASE_DIR_LTR, 0); // code
    lv_textarea_set_text(input_ta_, loaded_.c_str());
    lv_obj_set_style_pad_all(input_ta_, ui::px(4), LV_PART_MAIN);
    lv_obj_set_style_bg_color(input_ta_, tok.surface, 0);
    lv_obj_set_style_text_color(input_ta_, tok.ink, 0);
    lv_obj_set_style_border_color(input_ta_, tok.main, 0);
    lv_obj_set_style_border_width(input_ta_, ui::px(1), 0);
    lv_obj_set_style_text_font(input_ta_, font, 0);
    lv_textarea_set_max_length(input_ta_, 12000);
}

void AiCodeEditorScreen::on_shown() { platform::set_text_entry(true); }

const char* AiCodeEditorScreen::typing_hint() const {
    // i18n: max 264 px at 11
    return tr("Esc save · Ctrl+Q discard · Ctrl+R run");
}

void AiCodeEditorScreen::save() {
    if (!input_ta_) return;
    const char* raw = lv_textarea_get_text(input_ta_);
    std::string body = raw ? raw : "";
    std::string err;
    if (rel_.empty()) {
        show_toast("no file"); // i18n-ignore: error
        return;
    }
    if (!tools::ai_code_write_file(rel_, body, err)) {
        show_toast(err.empty() ? "save failed" : err); // i18n-ignore: error
        return;
    }
    dirty_ = false;
    view_model().show_page(model::AppPage::AiCodeProject);
}

void AiCodeEditorScreen::discard_confirm() {
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back(view::widgets::ContextAction{
        .label = tr("Discard"),
        .on_select = [this]() { view_model().show_page(model::AppPage::AiCodeProject); },
        .destructive = true,
    });
    open_context_menu(tr("Discard edits?"), std::move(acts));
}

void AiCodeEditorScreen::save_run_confirm() {
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back(view::widgets::ContextAction{
        .label = tr("Save + run"),
        .on_select = [this]() {
            if (!input_ta_) return;
            const char* raw = lv_textarea_get_text(input_ta_);
            std::string body = raw ? raw : "";
            std::string err;
            if (rel_.empty() || !tools::ai_code_write_file(rel_, body, err)) {
                show_toast(err.empty() ? "save failed" : err); // i18n-ignore: error
                return;
            }
            tools::ai_code_set_pending_run_rel(rel_);
            view_model().show_page(model::AppPage::AiCodeRun);
        },
    });
    open_context_menu(tr("Save and run?"), std::move(acts));
}

bool AiCodeEditorScreen::handle_key(uint32_t key) {
    const auto mods = platform::last_key_mods();
    if (mods.ctrl && (key == 'q' || key == 'Q')) {
        discard_confirm();
        return true;
    }
    if (mods.ctrl && (key == 'r' || key == 'R')) {
        save_run_confirm();
        return true;
    }
    if (key == LV_KEY_ESC) {
        save();
        return true;
    }
    if (!input_ta_) return KvxScreen::handle_key(key);
    if (key == LV_KEY_BACKSPACE || key == 8) {
        lv_textarea_delete_char(input_ta_);
        dirty_ = true;
        return true;
    }
    if (key == LV_KEY_DEL || key == 127) {
        lv_textarea_delete_char_forward(input_ta_);
        dirty_ = true;
        return true;
    }
    if (key == LV_KEY_LEFT) {
        lv_textarea_cursor_left(input_ta_);
        return true;
    }
    if (key == LV_KEY_RIGHT) {
        lv_textarea_cursor_right(input_ta_);
        return true;
    }
    if (key == LV_KEY_UP) {
        // No line-up API — scroll the textarea.
        lv_obj_scroll_by_bounded(input_ta_, 0, ui::px(20), LV_ANIM_OFF);
        return true;
    }
    if (key == LV_KEY_DOWN) {
        lv_obj_scroll_by_bounded(input_ta_, 0, -ui::px(20), LV_ANIM_OFF);
        return true;
    }
    if (key == LV_KEY_ENTER) {
        lv_textarea_add_char(input_ta_, '\n');
        dirty_ = true;
        return true;
    }
    if (key >= 32 && key <= 126) {
        lv_textarea_add_char(input_ta_, key);
        dirty_ = true;
        return true;
    }
    return KvxScreen::handle_key(key);
}

} // namespace screen
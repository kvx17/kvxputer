#include "ai_code_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "base_model.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

namespace screen {

AiCodeScreen::AiCodeScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

void AiCodeScreen::build() {
    const auto tok = tokens();
    const lv_font_t* loaded = assets().load_standard_font(12);
    const lv_font_t* font = loaded ? loaded : KVX_FONT(12);

    make_header(content(), tr("Code projects"));
    status_ = lv_label_create(content());
    lv_obj_set_width(status_, view::kScreenWidth - ui::px(8));
    lv_label_set_long_mode(status_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(status_, font, 0);
    lv_obj_set_style_text_color(status_, tok.main, 0);
    lv_obj_align(status_, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(18));
    view::set_label_text(status_, (ui::kLarge ? tr("Enter open · N new · Shift+D delete") : tr("Enter open · N new · D delete")));

    list_ = view::make_list(content(), ui::px(34));
    name_input_ = view::make_line_input(content(), tok, font, view::kScreenWidth - ui::px(8));
    lv_obj_align(name_input_, LV_ALIGN_BOTTOM_MID, 0, -ui::px(2));
    view::set_placeholder(name_input_, tr("project name…"));
    lv_textarea_set_max_length(name_input_, 32);
    lv_obj_add_flag(name_input_, LV_OBJ_FLAG_HIDDEN);

    bind_escape_back();
    rebuild_list();
}

void AiCodeScreen::on_shown() {
    platform::set_text_entry(naming_);
    rebuild_list();
}

const char* AiCodeScreen::typing_hint() const {
    // i18n: max 264 px at 11
    if (naming_) return tr("Name · Enter create · Esc cancel");
    return nullptr;
}

void AiCodeScreen::rebuild_list() {
    projects_ = tools::ai_code_list_projects();
    rows_.clear();
    if (list_) lv_obj_clean(list_);
    const auto tok = tokens();
    const lv_font_t* loaded = assets().load_standard_font(12);
    const lv_font_t* font = loaded ? loaded : KVX_FONT(12);
    const lv_font_t* icon_font = assets().load_font("Phosphor-Fill.ttf", 14);
    const std::string active = tools::ai_code_active_project();

    for (const auto& p : projects_) {
        const bool is_active = p == active;
        const char* detail = is_active ? tr("active") : "";
        auto* row = view::make_list_row(list_, p.c_str(), view::ICON_CH_SCRIPTS, font, icon_font, tok, 0, detail,
                                        font);
        rows_.push_back(row);
    }
    if (ui::kLarge && projects_.empty() && list_) {
        // Empty state: say what this is and how to start, instead of a blank screen.
        auto* card = lv_label_create(list_);
        lv_obj_set_width(card, LV_PCT(100));
        lv_label_set_long_mode(card, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_font(card, font, 0);
        lv_obj_set_style_text_color(card, tok.ink_dim, 0);
        lv_obj_set_style_pad_all(card, ui::px(8), 0);
        lv_obj_set_style_bg_color(card, tok.surface, 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(card, ui::px(4), 0);
        view::set_label_text(card, tr("A project is a folder of code you edit and run here, with help from the "
                                      "local AI model.\n\nPress N, type a name, then Enter to create one."));
    }
    if (selected_ >= static_cast<int>(rows_.size())) selected_ = std::max(0, static_cast<int>(rows_.size()) - 1);
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        view::apply_row_state(rows_[static_cast<size_t>(i)], i == selected_, tok);
    }
    if (status_ && !naming_) {
        view::set_label_text(status_, projects_.empty() ? tr("No projects — press N") : (ui::kLarge ? tr("Enter open · N new · Shift+D delete") : tr("Enter open · N new · D delete")));
    }
}

void AiCodeScreen::move_selection(int delta) {
    if (rows_.empty()) return;
    selected_ = (selected_ + delta + static_cast<int>(rows_.size())) % static_cast<int>(rows_.size());
    const auto tok = tokens();
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        view::apply_row_state(rows_[static_cast<size_t>(i)], i == selected_, tok);
    }
    lv_obj_scroll_to_view(rows_[static_cast<size_t>(selected_)], LV_ANIM_OFF);
}

void AiCodeScreen::open_selected() {
    if (selected_ < 0 || selected_ >= static_cast<int>(projects_.size())) return;
    const std::string name = projects_[static_cast<size_t>(selected_)];
    tools::ai_code_set_active_project(name);
    view_model().show_page(model::AppPage::AiCodeProject);
}

void AiCodeScreen::start_new_name() {
    naming_ = true;
    platform::set_text_entry(true);
    if (name_input_) {
        lv_obj_clear_flag(name_input_, LV_OBJ_FLAG_HIDDEN);
        lv_textarea_set_text(name_input_, "");
    }
    if (status_) view::set_label_text(status_, tr("New project name:"));
    rebuild_action_bar();
}

void AiCodeScreen::commit_new() {
    if (!name_input_) return;
    const char* raw = lv_textarea_get_text(name_input_);
    std::string name = raw ? raw : "";
    while (!name.empty() && name.back() == ' ') name.pop_back();
    if (name.empty()) {
        show_toast(tr("Enter a name"));
        return;
    }
    std::string err;
    if (!tools::ai_code_create_project(name, err)) {
        show_toast(err.empty() ? "create failed" : err); // i18n-ignore: error
        return;
    }
    tools::ai_code_set_active_project(name);
    naming_ = false;
    platform::set_text_entry(false);
    lv_obj_add_flag(name_input_, LV_OBJ_FLAG_HIDDEN);
    rebuild_list();
    rebuild_action_bar();
    view_model().show_page(model::AppPage::AiCodeProject);
}

void AiCodeScreen::confirm_delete() {
    if (selected_ < 0 || selected_ >= static_cast<int>(projects_.size())) return;
    const std::string name = projects_[static_cast<size_t>(selected_)];
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back(view::widgets::ContextAction{
        .label = tr("Delete project"),
        .on_select = [this, name]() {
            std::string err;
            if (!tools::ai_code_delete_project(name, err)) {
                show_toast(err.empty() ? "delete failed" : err); // i18n-ignore: error
                return;
            }
            show_toast(tr("Deleted"));
            rebuild_list();
        },
        .destructive = true,
    });
    open_context_menu(sfmt(tr("Delete %s"), name.c_str()), std::move(acts));
}

std::array<view::widgets::ActionSlot, 5> AiCodeScreen::nav_actions() {
    using view::widgets::ActionSlot;
    return {
        ActionSlot{view::ICON_ARROW_UP, [this]() { move_selection(-1); }},
        ActionSlot{view::ICON_CHECK, [this]() { open_selected(); }},
        ActionSlot{},
        ActionSlot{view::ICON_ARROW_DOWN, [this]() { move_selection(1); }},
        ActionSlot{},
    };
}

bool AiCodeScreen::handle_key(uint32_t key) {
    if (naming_) {
        if (key == LV_KEY_ESC) {
            naming_ = false;
            platform::set_text_entry(false);
            if (name_input_) lv_obj_add_flag(name_input_, LV_OBJ_FLAG_HIDDEN);
            rebuild_action_bar();
            return true;
        }
        if (key == LV_KEY_ENTER) {
            commit_new();
            return true;
        }
        if (name_input_) {
            if (key == LV_KEY_BACKSPACE || key == 8) {
                lv_textarea_delete_char(name_input_);
                return true;
            }
            if (key == LV_KEY_DEL || key == 127) {
                lv_textarea_delete_char_forward(name_input_);
                return true;
            }
            if (key == LV_KEY_LEFT) {
                lv_textarea_cursor_left(name_input_);
                return true;
            }
            if (key == LV_KEY_RIGHT) {
                lv_textarea_cursor_right(name_input_);
                return true;
            }
            if (key >= 32 && key <= 126) {
                lv_textarea_add_char(name_input_, key);
                return true;
            }
        }
        return KvxScreen::handle_key(key);
    }
    if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
        move_selection(-1);
        return true;
    }
    if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
        move_selection(1);
        return true;
    }
    if (key == LV_KEY_ENTER) {
        open_selected();
        return true;
    }
    if (key == 'n' || key == 'N') {
        start_new_name();
        return true;
    }
    if (key == 'd' || key == 'D') {
        confirm_delete();
        return true;
    }
    return KvxScreen::handle_key(key);
}

} // namespace screen
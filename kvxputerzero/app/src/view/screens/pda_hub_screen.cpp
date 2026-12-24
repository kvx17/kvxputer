#include "pda_hub_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "pda_lib.h"
#include "theme.h"
#include "ui_const.h"
#include "vault_lib.h"

namespace screen {
namespace {

constexpr int kCols = 4;
constexpr int kRows = 2;

void slot_row_col(int slot, int& row, int& col) {
    row = slot % kRows;
    col = slot / kRows;
}

int index_from_row_col(int row, int col) {
    if (row < 0 || row >= kRows || col < 0 || col >= kCols) return -1;
    return col * kRows + row;
}

const char* pda_icon(int id) {
    switch (id) {
    case 0:
        return view::ICON_PDA_NOTES;
    case 1:
        return view::ICON_PDA_MEMOS;
    case 2:
        return view::ICON_PDA_TODO;
    case 3:
        return view::ICON_PDA_CALENDAR;
    case 4:
        return view::ICON_PDA_CONTACTS;
    case 5:
        return view::ICON_PDA_ALARMS;
    case 6:
        return view::ICON_PDA_WORLD;
    case 7:
        return view::ICON_PDA_CALC;
    default:
        return view::ICON_PDA_NOTES;
    }
}

const char* short_label(int id) {
    switch (id) {
    case 0:
        return N_("Notes");
    case 1:
        return N_("Memos");
    case 2:
        return N_("To-Do");
    case 3:
        return N_("Calendar");
    case 4:
        return N_("Contacts");
    case 5:
        return N_("Alarms");
    case 6:
        return N_("World");
    case 7:
        return N_("Calc");
    default:
        return N_("PDA");
    }
}

} // namespace

PdaHubScreen::PdaHubScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    selected_ = view_model.model().pda_hub_index();
    init();
}

void PdaHubScreen::build() {
    std::string error;
    tools::pda::ensure_dirs(error);
    make_header(content(), tr("PDA"));

    const auto tok = tokens();
    constexpr int margin = ui::px(6);
    constexpr int gap = ui::px(4);
    constexpr int footer_h = ui::px(14);
    const int grid_top = ui::px(20);
    const int grid_h = view::kContentHeight - grid_top - footer_h - ui::px(2);
    const int cell_w = (view::kScreenWidth - 2 * margin - (kCols - 1) * gap) / kCols;
    const int cell_h = (grid_h - (kRows - 1) * gap) / kRows;

    auto* font11 = assets().load_standard_font(11);
    auto* font10 = assets().load_standard_font(10);
    auto* icon_font = assets().load_font("Phosphor-Fill.ttf", 22);

    for (int id = 0; id < 8; ++id) {
        int row = 0, col = 0;
        slot_row_col(id, row, col);
        const int x = margin + col * (cell_w + gap);
        const int y = grid_top + row * (cell_h + gap);

        auto* tile = lv_obj_create(content());
        view::style_tile(tile, ui::px(8));
        lv_obj_set_size(tile, cell_w, cell_h);
        lv_obj_set_pos(tile, x, y);
        if (ui::kLarge) { // touch / mouse: hover selects, tap opens
            lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_user_data(tile, reinterpret_cast<void*>(static_cast<intptr_t>(id)));
            auto pick = [](lv_event_t* e) {
                auto* self = static_cast<PdaHubScreen*>(lv_event_get_user_data(e));
                const int tid = static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(static_cast<lv_obj_t*>(lv_event_get_current_target(e)))));
                if (self->vault_prompt_ != VaultPrompt::None) return;
                if (tid != self->selected_) {
                    self->selected_ = tid;
                    self->refresh();
                }
                if (lv_event_get_code(e) == LV_EVENT_CLICKED) // open after this event: it replaces the screen
                    lv_async_call([](void* p) { static_cast<PdaHubScreen*>(p)->activate(); }, self);
            };
            lv_obj_add_event_cb(tile, pick, LV_EVENT_HOVER_OVER, this);
            lv_obj_add_event_cb(tile, pick, LV_EVENT_CLICKED, this);
        }

        auto* digit = lv_label_create(tile);
        char dig[2] = {'?', '\0'};
        const auto& binds = view_model().model().pda_key_bind();
        for (int k = 0; k < 8; ++k) {
            if (binds[static_cast<size_t>(k)] == static_cast<uint8_t>(id)) {
                dig[0] = static_cast<char>('1' + k);
                break;
            }
        }
        lv_label_set_text(digit, dig);
        lv_obj_set_style_text_font(digit, font10 ? font10 : KVX_FONT(12), 0);
        lv_obj_set_style_pad_hor(digit, ui::px(2), 0);
        lv_obj_set_style_radius(digit, ui::px(3), 0);
        lv_obj_set_style_bg_opa(digit, LV_OPA_40, 0);
        lv_obj_set_style_bg_color(digit, tok.rule, 0);
        lv_obj_align(digit, LV_ALIGN_TOP_LEFT, ui::px(3), ui::px(2));

        auto* icon = lv_label_create(tile);
        lv_label_set_text(icon, pda_icon(id));
        if (icon_font) {
            lv_obj_set_style_text_font(icon, icon_font, 0);
        }
        lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, ui::px(8));

        auto* label = lv_label_create(tile);
        lv_label_set_text(label, tr(short_label(id)));
        lv_obj_set_style_text_font(label, font11 ? font11 : KVX_FONT(12), 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(label, cell_w - ui::px(6));
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(label, LV_ALIGN_BOTTOM_MID, 0, -ui::px(3));

        tiles_[id] = tile;
        tile_digits_[id] = digit;
        tile_icons_[id] = icon;
        tile_labels_[id] = label;
    }

    footer_ = lv_label_create(content());
    lv_obj_set_style_text_font(footer_, font10 ? font10 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(footer_, tok.ink_dim, 0);
    lv_obj_align(footer_, LV_ALIGN_BOTTOM_MID, 0, -ui::px(2));
    refresh();
}

void PdaHubScreen::refresh() {
    view_model().model().set_pda_hub_index(selected_);
    const auto tok = tokens();
    for (int id = 0; id < 8; ++id) {
        view::TileState state;
        state.selected = (id == selected_);
        state.kind = view::TileKind::Normal;
        view::apply_tile_state(tiles_[id], tile_icons_[id], tile_labels_[id], nullptr, state, tok);

        if (tile_digits_[id] && ui::kLarge) lv_obj_add_flag(tile_digits_[id], LV_OBJ_FLAG_HIDDEN); // no number keys
        else if (tile_digits_[id]) {
            char dig[2] = {'?', '\0'};
            const auto& binds = view_model().model().pda_key_bind();
            for (int k = 0; k < 8; ++k) {
                if (binds[static_cast<size_t>(k)] == static_cast<uint8_t>(id)) {
                    dig[0] = static_cast<char>('1' + k);
                    break;
                }
            }
            lv_label_set_text(tile_digits_[id], dig);
            lv_obj_set_style_text_color(tile_digits_[id],
                                        state.selected ? tok.ink : tok.ink_dim, 0);
        }
    }
    if (footer_) {
        const char* name = tools::pda::channel_label(static_cast<tools::pda::Channel>(selected_));
        lv_label_set_text(footer_, ui::kLarge ? sfmt(tr("%s · tap or Enter to open"), tr(name)).c_str()
                                              : sfmt(tr("%s  1-8 open  9 bind"), tr(name)).c_str());
        lv_obj_set_style_text_color(footer_, tok.ink_dim, 0);
    }
}

void PdaHubScreen::move(int drow, int dcol) {
    int row = 0, col = 0;
    slot_row_col(selected_, row, col);
    const int next = index_from_row_col(row + drow, col + dcol);
    if (next >= 0) {
        selected_ = next;
        refresh();
    }
}

void PdaHubScreen::activate() {
    view_model().open_pda_channel(selected_);
}

void PdaHubScreen::open_bound(int key1to8) {
    const auto& binds = view_model().model().pda_key_bind();
    int ch = binds[static_cast<size_t>(key1to8 - 1)];
    if (ch < 0 || ch > 7) ch = key1to8 - 1;
    selected_ = ch;
    refresh();
    view_model().open_pda_channel(ch);
}

const char* PdaHubScreen::typing_hint() const {
    // Modal drives text-entry via set_text_entry(); keep the action-bar icons.
    return nullptr;
}

void PdaHubScreen::open_vault_menu() {
    if (vault_prompt_ != VaultPrompt::None) return;
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({tr("Encrypted vault"), view::ICON_PDA_NOTES, [this]() { begin_vault_prompt(); }});
    open_context_menu(tr("PDA"), std::move(acts));
}

void PdaHubScreen::ensure_vault_modal() {
    if (vault_overlay_) return;
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(14);
    const lv_font_t* small = assets().load_standard_font(11);
    if (!font) font = KVX_FONT(14);
    if (!small) small = KVX_FONT(12);

    vault_overlay_ = lv_obj_create(root());
    lv_obj_remove_style_all(vault_overlay_);
    lv_obj_set_size(vault_overlay_, view::kScreenWidth, view::kScreenHeight);
    lv_obj_set_style_bg_color(vault_overlay_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(vault_overlay_, LV_OPA_70, 0);
    lv_obj_add_flag(vault_overlay_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(vault_overlay_, LV_OBJ_FLAG_SCROLLABLE);

    auto* panel = lv_obj_create(vault_overlay_);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, ui::px(292), ui::px(118));
    lv_obj_center(panel);
    lv_obj_set_style_radius(panel, ui::px(6), 0);
    lv_obj_set_style_bg_color(panel, tok.surface, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, tok.accent, 0);
    lv_obj_set_style_border_width(panel, ui::px(2), 0);
    lv_obj_set_style_pad_all(panel, ui::px(10), 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    vault_title_ = lv_label_create(panel);
    lv_obj_set_style_text_font(vault_title_, font, 0);
    lv_obj_set_style_text_color(vault_title_, tok.ink, 0);
    lv_obj_align(vault_title_, LV_ALIGN_TOP_LEFT, 0, 0);

    vault_note_ = lv_label_create(panel);
    lv_obj_set_style_text_font(vault_note_, small, 0);
    lv_obj_set_style_text_color(vault_note_, tok.ink_dim, 0);
    lv_obj_set_width(vault_note_, ui::px(268));
    lv_label_set_long_mode(vault_note_, LV_LABEL_LONG_WRAP);
    lv_obj_align(vault_note_, LV_ALIGN_TOP_LEFT, 0, ui::px(20));

    unlock_ta_ = view::make_line_input(panel, tok, small, ui::px(268));
    lv_textarea_set_password_mode(unlock_ta_, true);
    lv_textarea_set_password_show_time(unlock_ta_, 0);
    lv_obj_set_style_border_color(unlock_ta_, tok.accent, LV_PART_MAIN);
    lv_obj_set_style_border_width(unlock_ta_, ui::px(2), LV_PART_MAIN);
    lv_obj_align(unlock_ta_, LV_ALIGN_LEFT_MID, 0, ui::px(12));

    auto* keys = lv_label_create(panel);
    lv_obj_set_style_text_font(keys, small, 0);
    lv_obj_set_style_text_color(keys, tok.ink, 0);
    lv_label_set_text(keys, tr("Enter = OK     Esc = Cancel"));
    lv_obj_align(keys, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

void PdaHubScreen::update_vault_modal_copy() {
    if (!vault_title_ || !vault_note_ || !unlock_ta_) return;
    if (vault_prompt_ == VaultPrompt::Create1) {
        lv_label_set_text(vault_title_, tr("Create vault"));
        // i18n: max 268 px at 11
        lv_label_set_text(vault_note_, tr("Choose a passphrase. You will confirm it next."));
        view::set_placeholder(unlock_ta_, tr("new passphrase"));
    } else if (vault_prompt_ == VaultPrompt::Create2) {
        lv_label_set_text(vault_title_, tr("Confirm passphrase"));
        // i18n: max 268 px at 11
        lv_label_set_text(vault_note_, tr("Type the same passphrase again."));
        view::set_placeholder(unlock_ta_, tr("confirm passphrase"));
    } else {
        lv_label_set_text(vault_title_, tr("Unlock vault"));
        // i18n: max 268 px at 11
        lv_label_set_text(vault_note_, tr("Enter the vault passphrase."));
        view::set_placeholder(unlock_ta_, tr("vault passphrase"));
    }
}

void PdaHubScreen::show_vault_modal() {
    ensure_vault_modal();
    update_vault_modal_copy();
    if (unlock_ta_) lv_textarea_set_text(unlock_ta_, "");
    if (vault_overlay_) {
        lv_obj_clear_flag(vault_overlay_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(vault_overlay_);
    }
    // Bare F/X/Z/C must type letters, not act as arrows.
    platform::set_text_entry(true);
    rebuild_action_bar();
}

void PdaHubScreen::hide_vault_modal() {
    if (vault_overlay_) lv_obj_add_flag(vault_overlay_, LV_OBJ_FLAG_HIDDEN);
    platform::set_text_entry(false);
    rebuild_action_bar();
}

void PdaHubScreen::begin_vault_prompt() {
    if (vault_prompt_ != VaultPrompt::None) return;
    pending_pass_.clear();
    vault_prompt_ = tools::vault::exists() ? VaultPrompt::Unlock : VaultPrompt::Create1;
    show_vault_modal();
}

void PdaHubScreen::cancel_vault_prompt() {
    if (vault_prompt_ == VaultPrompt::None) return;
    vault_prompt_ = VaultPrompt::None;
    pending_pass_.clear();
    hide_vault_modal();
    refresh();
}

void PdaHubScreen::finish_vault_prompt() {
    if (vault_prompt_ == VaultPrompt::None || !unlock_ta_) return;
    const char* raw = lv_textarea_get_text(unlock_ta_);
    const std::string pass = raw ? raw : "";
    std::string error;

    if (vault_prompt_ == VaultPrompt::Create1) {
        if (pass.empty()) {
            show_toast("Passphrase required"); // i18n-ignore: error
            return;
        }
        pending_pass_ = pass;
        vault_prompt_ = VaultPrompt::Create2;
        lv_textarea_set_text(unlock_ta_, "");
        update_vault_modal_copy();
        rebuild_action_bar();
        return;
    }

    if (vault_prompt_ == VaultPrompt::Create2) {
        if (pass != pending_pass_) {
            show_toast("Passphrases do not match"); // i18n-ignore: error
            pending_pass_.clear();
            vault_prompt_ = VaultPrompt::Create1;
            lv_textarea_set_text(unlock_ta_, "");
            update_vault_modal_copy();
            rebuild_action_bar();
            return;
        }
        if (!tools::vault::create(pass, error)) {
            show_toast(error.empty() ? "Create failed" : error); // i18n-ignore: error
            lv_textarea_set_text(unlock_ta_, "");
            return;
        }
        tools::vault::set_notes_mode(true);
        cancel_vault_prompt();
        view_model().open_pda_list(model::PdaKind::Notes);
        return;
    }

    if (!tools::vault::unlock(pass, error)) {
        show_toast(error.empty() ? "Unlock failed" : error); // i18n-ignore: error
        if (unlock_ta_) lv_textarea_set_text(unlock_ta_, "");
        return;
    }
    tools::vault::set_notes_mode(true);
    cancel_vault_prompt();
    view_model().open_pda_list(model::PdaKind::Notes);
}

bool PdaHubScreen::handle_key(uint32_t key) {
    if (vault_prompt_ != VaultPrompt::None) {
        if (key == LV_KEY_ESC) {
            cancel_vault_prompt();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            finish_vault_prompt();
            return true;
        }
        if (!unlock_ta_) return true;
        if (key >= 32 && key < 127) {
            lv_textarea_add_char(unlock_ta_, key);
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8) {
            lv_textarea_delete_char(unlock_ta_);
            return true;
        }
        if (key == LV_KEY_DEL || key == 127) {
            lv_textarea_delete_char_forward(unlock_ta_);
            return true;
        }
        if (key == LV_KEY_LEFT) {
            lv_textarea_cursor_left(unlock_ta_);
            return true;
        }
        if (key == LV_KEY_RIGHT) {
            lv_textarea_cursor_right(unlock_ta_);
            return true;
        }
        return true;
    }
    key = view::mirror_key(root(), key);
    if (key == platform::kKeyTab || key == LV_KEY_NEXT) {
        open_vault_menu();
        return true;
    }
    if (key == LV_KEY_UP || key == 'w' || key == 'W') {
        move(-1, 0);
        return true;
    }
    if (key == LV_KEY_DOWN || key == 's' || key == 'S') {
        move(1, 0);
        return true;
    }
    if (key == LV_KEY_LEFT || key == 'a' || key == 'A') {
        move(0, -1);
        return true;
    }
    if (key == LV_KEY_RIGHT || key == 'd' || key == 'D') {
        move(0, 1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == ' ' || key == '\n') {
        activate();
        return true;
    }
    if (key >= '1' && key <= '8') {
        open_bound(static_cast<int>(key - '0'));
        return true;
    }
    if (key == '9') {
        view_model().open_pda_rebind();
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> PdaHubScreen::nav_actions() {
    const bool prompting = vault_prompt_ != VaultPrompt::None;
    return {{
        {view::ICON_ARROW_BACK, [this]() {
             if (vault_prompt_ != VaultPrompt::None) cancel_vault_prompt();
             else view_model().go_back();
         }},
        {view::ICON_CARET_UP, [this, prompting]() { if (!prompting) move(-1, 0); }},
        {view::ICON_CHECK, [this, prompting]() {
             if (prompting) finish_vault_prompt();
             else activate();
         }},
        {view::ICON_CARET_DOWN, [this, prompting]() { if (!prompting) move(1, 0); }},
        {view::ICON_HOUSE, [this]() {
             if (vault_prompt_ != VaultPrompt::None) cancel_vault_prompt();
             view_model().go_home();
         }},
    }};
}

} // namespace screen

#include "pda_list_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"
#include "vault_lib.h"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>

namespace screen {
namespace {

const char* title_for(model::PdaKind kind) {
    if (kind == model::PdaKind::Notes && tools::vault::notes_mode()) return tr("Vault");
    switch (kind) {
    case model::PdaKind::Notes:
        return tr("Notes");
    case model::PdaKind::Memos:
        return tr("Memos");
    case model::PdaKind::Todo:
        return tr("To-Do");
    case model::PdaKind::Contacts:
        return tr("Contacts");
    case model::PdaKind::Alarms:
        return tr("Alarms");
    }
    return tr("PDA");
}

} // namespace

PdaListScreen::PdaListScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    const std::string& stash = view_model.model().work_output();
    if (stash.rfind("__filter__", 0) == 0) {
        filter_ = stash.substr(10);
        view_model.model().set_work_output("");
    }
    init();
}

void PdaListScreen::leave_vault(bool home) {
    if (tools::vault::notes_mode()) {
        tools::vault::set_notes_mode(false);
        tools::vault::lock();
    }
    if (home) view_model().go_home();
    else view_model().go_back();
}

void PdaListScreen::maybe_offer_import() {
    if (import_prompted_ || !tools::vault::notes_mode() || !tools::vault::offer_import()) return;
    import_prompted_ = true;
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({tr("Import"), view::ICON_CHECK, [this]() {
                        std::string error;
                        if (!tools::vault::import_plaintext_secrets(error)) {
                            show_toast(error.empty() ? "Import failed" : error); // i18n-ignore: error
                        } else {
                            show_toast(tr("Imported"));
                        }
                    }});
    acts.push_back({tr("Not now"), nullptr, []() {
                        std::string error;
                        tools::vault::mark_import_done(error);
                    }});
    open_context_menu(tr("Import existing secrets?"), std::move(acts));
}

void PdaListScreen::build() {
    make_header(content(), title_for(view_model().model().pda_kind()));
    list_ = view::make_list(content(), ui::px(18));
    reload();
    maybe_offer_import();
}

namespace {
constexpr int kClip = ui::kLarge ? 90 : 36; // characters per row
} // namespace

void PdaListScreen::reload() {
    labels_.clear();
    rows_.clear();
    lv_obj_clean(list_);
    if (empty_card_) {
        lv_obj_delete(empty_card_);
        empty_card_ = nullptr;
    }

    std::string error;
    auto& model = view_model().model();
    selected_ = model.pda_item_index();

    switch (model.pda_kind()) {
    case model::PdaKind::Notes:
        notes_.clear();
        tools::pda::list_notes(notes_, error);
        for (const auto& n : notes_) {
            // The vault stores "(untitled)" in English.
            labels_.push_back(n.title.empty() || n.title == N_("(untitled)") ? tr("(untitled)") : n.title);
        }
        break;
    case model::PdaKind::Memos:
        memos_.clear();
        tools::pda::load_memos(memos_, error);
        for (const auto& m : memos_) {
            std::string s = m;
            if (i18n::clip(s, kClip) != s) s = i18n::clip(s, kClip) + "...";
            labels_.push_back(s.empty() ? tr("(empty)") : s);
        }
        break;
    case model::PdaKind::Todo:
        tasks_.clear();
        tools::pda::load_tasks(tasks_, error);
        for (const auto& t : tasks_) {
            std::string s = t.done ? "[x] " : "[ ] ";
            s += t.text;
            if (!t.due.empty()) s += " (" + i18n::ltr(t.due) + ")";
            if (i18n::clip(s, kClip) != s) s = i18n::clip(s, kClip) + "...";
            labels_.push_back(s);
        }
        break;
    case model::PdaKind::Contacts: {
        contacts_.clear();
        tools::pda::load_contacts(contacts_, error);
        std::string f = filter_;
        for (char& c : f) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        for (const auto& c : contacts_) {
            if (!f.empty()) {
                std::string n = c.name;
                for (char& ch : n) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                if (n.find(f) == std::string::npos) continue;
            }
            std::string s = c.name;
            if (!c.phone.empty()) s += " " + i18n::ltr(c.phone);
            if (i18n::clip(s, kClip) != s) s = i18n::clip(s, kClip) + "...";
            labels_.push_back(s);
        }
        break;
    }
    case model::PdaKind::Alarms:
        alarms_.clear();
        tools::pda::load_alarms(alarms_, error);
        for (const auto& a : alarms_) labels_.push_back(tools::pda::alarm_label(a));
        break;
    }

    empty_ = labels_.empty();
    if (empty_) labels_.push_back(ui::kLarge ? tr("(empty - tap + to add)") : tr("(empty - key 8 New)"));

    const auto tok = tokens();
    auto* font = assets().load_standard_font(14);
    auto* small = assets().load_standard_font(11);
    const bool dated = ui::kLarge && !empty_ && model.pda_kind() == model::PdaKind::Notes;
    for (size_t i = 0; i < labels_.size(); ++i) {
        std::string when; // HackberryPi: last edit date on the right
        if (dated && i < notes_.size()) {
            std::error_code ec;
            const auto t = std::filesystem::last_write_time(notes_[i].path, ec);
            if (!ec) {
                const auto st = std::chrono::clock_cast<std::chrono::system_clock>(t);
                const std::time_t tt = std::chrono::system_clock::to_time_t(st);
                char buf[32];
                std::strftime(buf, sizeof(buf), "%d %b %H:%M", std::localtime(&tt));
                when = buf;
            }
        }
        auto* row = view::make_list_row(list_,
                                        labels_[i].c_str(),
                                        nullptr,
                                        font ? font : KVX_FONT(14),
                                        nullptr,
                                        tok, 0, when.empty() ? nullptr : when.c_str(), font);
        if (ui::kLarge && !empty_) view::add_row_subtitle(row, subtitle(i).c_str(), small, tok);
        rows_.push_back(row);
    }
    if (ui::kLarge && empty_) {
        empty_card_ = lv_label_create(content());
        lv_obj_set_style_text_font(empty_card_, font ? font : KVX_FONT(14), 0);
        lv_obj_set_style_text_color(empty_card_, tok.ink_dim, 0);
        lv_obj_set_style_text_align(empty_card_, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(empty_card_, tr("Nothing here yet.\nPress Enter or tap the row above to add one."));
        lv_obj_center(empty_card_);
    }
    refresh();
}

std::string PdaListScreen::subtitle(size_t i) {
    // Second row line on the large UI: what the title alone does not show.
    const auto kind = view_model().model().pda_kind();
    std::string s;
    if (kind == model::PdaKind::Notes && i < notes_.size()) {
        std::string body, err;
        if (!tools::pda::read_note(notes_[i].path, body, err)) return {};
        // Skip a first line that only repeats the title ("Route notes" for route-notes.txt).
        const auto squash = [](std::string v) {
            std::string o;
            for (char c : v)
                if (std::isalnum(static_cast<unsigned char>(c))) o += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return o;
        };
        size_t start = 0;
        const size_t eol = body.find('\n');
        if (squash(body.substr(0, eol)) == squash(notes_[i].title)) start = eol == std::string::npos ? body.size() : eol + 1;
        for (size_t k = start; k < body.size() && s.size() < 140; ++k) {
            const char c = body[k];
            if (c == '\n' || c == '\r' || c == '\t') {
                if (!s.empty() && s.back() != ' ') s += ' ';
            } else {
                s += c;
            }
        }
        while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    } else if (kind == model::PdaKind::Contacts) {
        // labels_ follows the filtered order, so find the contact by its label.
        for (const auto& c : contacts_) {
            if (i < labels_.size() && labels_[i].rfind(c.name, 0) == 0) {
                s = c.address;
                break;
            }
        }
    }
    return s;
}

void PdaListScreen::refresh() {
    if (rows_.empty()) return;
    if (selected_ < 0) selected_ = 0;
    if (selected_ >= static_cast<int>(rows_.size())) selected_ = static_cast<int>(rows_.size()) - 1;
    view_model().model().set_pda_item_index(selected_);
    const auto tok = tokens();
    for (size_t i = 0; i < rows_.size(); ++i) {
        view::apply_row_state(rows_[i], static_cast<int>(i) == selected_, tok);
    }
    lv_obj_scroll_to_view(rows_[static_cast<size_t>(selected_)], LV_ANIM_OFF);
}

void PdaListScreen::move_selection(int delta) {
    if (rows_.empty()) return;
    const int count = static_cast<int>(rows_.size());
    selected_ = (selected_ + delta + count) % count;
    refresh();
}

void PdaListScreen::create_new() {
    auto& model = view_model().model();
    model.set_work_input("");
    model.set_pda_path("");
    switch (model.pda_kind()) {
    case model::PdaKind::Notes:
        view_model().open_pda_edit(model::PdaEditMode::New, true);
        break;
    case model::PdaKind::Memos:
        view_model().open_pda_edit(model::PdaEditMode::New, false);
        break;
    case model::PdaKind::Todo:
        view_model().open_pda_edit(model::PdaEditMode::New, false);
        break;
    case model::PdaKind::Contacts:
        model.set_pda_edit_field(0);
        view_model().open_pda_edit(model::PdaEditMode::PromptField, false);
        break;
    case model::PdaKind::Alarms: {
        const auto now = tools::pda::local_now();
        model.set_cal_date(now.tm_year + 1900, now.tm_mon + 1, now.tm_mday);
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%04d%02d%02d", now.tm_year + 1900, now.tm_mon + 1, now.tm_mday);
        model.set_work_input(buf);
        view_model().open_pda_edit(model::PdaEditMode::PromptDate, false);
        break;
    }
    }
}

void PdaListScreen::open_item_actions() {
    auto& model = view_model().model();
    if (empty_) {
        create_new();
        return;
    }

    switch (model.pda_kind()) {
    case model::PdaKind::Notes:
        if (selected_ < 0 || selected_ >= static_cast<int>(notes_.size())) return;
        model.set_pda_path(notes_[static_cast<size_t>(selected_)].path);
        {
            std::string body, error;
            tools::pda::read_note(model.pda_path(), body, error);
            model.set_work_input(body);
            model.set_work_output(body);
        }
        view_model().open_pda_view();
        break;
    case model::PdaKind::Memos:
        if (selected_ < 0 || selected_ >= static_cast<int>(memos_.size())) return;
        model.set_work_input(memos_[static_cast<size_t>(selected_)]);
        model.set_work_output(memos_[static_cast<size_t>(selected_)]);
        view_model().open_pda_view();
        break;
    case model::PdaKind::Todo:
        if (selected_ < 0 || selected_ >= static_cast<int>(tasks_.size())) return;
        // Toggle done on activate (quick); long path via edit uses 'e'
        tasks_[static_cast<size_t>(selected_)].done = !tasks_[static_cast<size_t>(selected_)].done;
        {
            std::string error;
            tools::pda::save_tasks(tasks_, error);
        }
        reload();
        break;
    case model::PdaKind::Contacts:
        if (selected_ < 0 || selected_ >= static_cast<int>(labels_.size())) return;
        // Map filtered selection back by label match — store absolute index in path as index string
        {
            // Rebuild filtered list to find contact
            std::string f = filter_;
            for (char& c : f) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            int shown = -1;
            for (size_t i = 0; i < contacts_.size(); ++i) {
                if (!f.empty()) {
                    std::string n = contacts_[i].name;
                    for (char& ch : n) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                    if (n.find(f) == std::string::npos) continue;
                }
                ++shown;
                if (shown == selected_) {
                    model.set_pda_item_index(static_cast<int>(i));
                    model.set_work_output(contacts_[i].name + "\n" + contacts_[i].phone + "\n" + contacts_[i].address);
                    model.set_work_input(contacts_[i].name);
                    view_model().open_pda_view();
                    return;
                }
            }
        }
        break;
    case model::PdaKind::Alarms:
        if (selected_ < 0 || selected_ >= static_cast<int>(alarms_.size())) return;
        model.set_pda_item_index(selected_);
        model.set_work_output(tools::pda::alarm_label(alarms_[static_cast<size_t>(selected_)]));
        view_model().open_pda_view();
        break;
    }
}

void PdaListScreen::activate() {
    open_item_actions();
}

bool PdaListScreen::handle_key(uint32_t key) {
    if (pass_prompt_ != PassPrompt::None) {
        if (key == LV_KEY_ESC) {
            cancel_change_pass();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            finish_change_pass();
            return true;
        }
        if (!pass_ta_) return true;
        if (key >= 32 && key < 127) {
            lv_textarea_add_char(pass_ta_, key);
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8) {
            lv_textarea_delete_char(pass_ta_);
            return true;
        }
        if (key == LV_KEY_DEL || key == 127) {
            lv_textarea_delete_char_forward(pass_ta_);
            return true;
        }
        if (key == LV_KEY_LEFT) {
            lv_textarea_cursor_left(pass_ta_);
            return true;
        }
        if (key == LV_KEY_RIGHT) {
            lv_textarea_cursor_right(pass_ta_);
            return true;
        }
        return true;
    }
    if (key == LV_KEY_DOWN) {
        move_selection(1);
        return true;
    }
    if (key == LV_KEY_UP) {
        move_selection(-1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == ' ' || key == '\n') {
        activate();
        return true;
    }
    if (key == 'n' || key == 'N') {
        create_new();
        return true;
    }
    if (key == 'e' || key == 'E') {
        auto& model = view_model().model();
        if (empty_) return true;
        switch (model.pda_kind()) {
        case model::PdaKind::Notes:
            if (selected_ < static_cast<int>(notes_.size())) {
                model.set_pda_path(notes_[static_cast<size_t>(selected_)].path);
                std::string body, error;
                tools::pda::read_note(model.pda_path(), body, error);
                model.set_work_input(body);
                view_model().open_pda_edit(model::PdaEditMode::Edit, true);
            }
            break;
        case model::PdaKind::Memos:
            if (selected_ < static_cast<int>(memos_.size())) {
                model.set_work_input(memos_[static_cast<size_t>(selected_)]);
                view_model().open_pda_edit(model::PdaEditMode::Edit, false);
            }
            break;
        case model::PdaKind::Todo:
            if (selected_ < static_cast<int>(tasks_.size())) {
                model.set_work_input(tasks_[static_cast<size_t>(selected_)].text);
                view_model().open_pda_edit(model::PdaEditMode::Edit, false);
            }
            break;
        case model::PdaKind::Contacts:
            open_item_actions();
            break;
        case model::PdaKind::Alarms:
            if (selected_ < static_cast<int>(alarms_.size())) {
                model.set_work_input(alarms_[static_cast<size_t>(selected_)].label);
                view_model().open_pda_edit(model::PdaEditMode::Edit, false);
            }
            break;
        }
        return true;
    }
    // Zero: bare X is Down arrow — delete is Del only (or Fn+X for letter x).
    if (key == LV_KEY_DEL || key == 127 || key == 'x' || key == 'X') {
        auto& model = view_model().model();
        std::string error;
        switch (model.pda_kind()) {
        case model::PdaKind::Notes:
            if (selected_ < static_cast<int>(notes_.size())) {
                tools::pda::delete_note(notes_[static_cast<size_t>(selected_)].path, error);
            }
            break;
        case model::PdaKind::Memos:
            if (selected_ < static_cast<int>(memos_.size())) {
                memos_.erase(memos_.begin() + selected_);
                tools::pda::save_memos(memos_, error);
            }
            break;
        case model::PdaKind::Todo:
            if (selected_ < static_cast<int>(tasks_.size())) {
                tasks_.erase(tasks_.begin() + selected_);
                tools::pda::save_tasks(tasks_, error);
            }
            break;
        case model::PdaKind::Contacts:
            if (selected_ < static_cast<int>(contacts_.size()) && filter_.empty()) {
                contacts_.erase(contacts_.begin() + selected_);
                tools::pda::save_contacts(contacts_, error);
            }
            break;
        case model::PdaKind::Alarms:
            if (selected_ < static_cast<int>(alarms_.size())) {
                alarms_.erase(alarms_.begin() + selected_);
                tools::pda::save_alarms(alarms_, error);
            }
            break;
        }
        reload();
        return true;
    }
    if ((key == 'f' || key == 'F') && view_model().model().pda_kind() == model::PdaKind::Contacts) {
        view_model().model().set_work_input(filter_);
        view_model().open_pda_edit(model::PdaEditMode::PromptFilter, false);
        return true;
    }
    if ((key == 'd' || key == 'D') && view_model().model().pda_kind() == model::PdaKind::Todo) {
        if (selected_ < static_cast<int>(tasks_.size())) {
            view_model().model().set_work_input(tasks_[static_cast<size_t>(selected_)].due);
            view_model().open_pda_edit(model::PdaEditMode::PromptDue, false);
        }
        return true;
    }
    if ((key == platform::kKeyTab || key == LV_KEY_NEXT) && tools::vault::notes_mode()) {
        open_vault_menu();
        return true;
    }
    if (key == LV_KEY_ESC && tools::vault::notes_mode()) {
        leave_vault(false);
        return true;
    }
    return KvxScreen::handle_key(key);
}

const char* PdaListScreen::typing_hint() const {
    // Modal drives text-entry via set_text_entry(); keep the action-bar icons.
    return nullptr;
}

void PdaListScreen::open_vault_menu() {
    if (pass_prompt_ != PassPrompt::None) return;
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({tr("Change password"), view::ICON_PDA_NOTES, [this]() { begin_change_pass(); }});
    open_context_menu(tr("Vault"), std::move(acts));
}

void PdaListScreen::ensure_pass_modal() {
    if (pass_overlay_) return;
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(14);
    const lv_font_t* small = assets().load_standard_font(11);
    if (!font) font = KVX_FONT(14);
    if (!small) small = KVX_FONT(12);

    pass_overlay_ = lv_obj_create(root());
    lv_obj_remove_style_all(pass_overlay_);
    lv_obj_set_size(pass_overlay_, view::kScreenWidth, view::kScreenHeight);
    lv_obj_set_style_bg_color(pass_overlay_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(pass_overlay_, LV_OPA_70, 0);
    lv_obj_add_flag(pass_overlay_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(pass_overlay_, LV_OBJ_FLAG_SCROLLABLE);

    auto* panel = lv_obj_create(pass_overlay_);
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

    pass_title_ = lv_label_create(panel);
    lv_obj_set_style_text_font(pass_title_, font, 0);
    lv_obj_set_style_text_color(pass_title_, tok.ink, 0);
    lv_obj_align(pass_title_, LV_ALIGN_TOP_LEFT, 0, 0);

    pass_note_ = lv_label_create(panel);
    lv_obj_set_style_text_font(pass_note_, small, 0);
    lv_obj_set_style_text_color(pass_note_, tok.ink_dim, 0);
    lv_obj_set_width(pass_note_, ui::px(268));
    lv_label_set_long_mode(pass_note_, LV_LABEL_LONG_WRAP);
    lv_obj_align(pass_note_, LV_ALIGN_TOP_LEFT, 0, ui::px(20));

    pass_ta_ = view::make_line_input(panel, tok, small, ui::px(268));
    lv_textarea_set_password_mode(pass_ta_, true);
    lv_textarea_set_password_show_time(pass_ta_, 0);
    lv_obj_set_style_border_color(pass_ta_, tok.accent, LV_PART_MAIN);
    lv_obj_set_style_border_width(pass_ta_, ui::px(2), LV_PART_MAIN);
    lv_obj_align(pass_ta_, LV_ALIGN_LEFT_MID, 0, ui::px(12));

    auto* keys = lv_label_create(panel);
    lv_obj_set_style_text_font(keys, small, 0);
    lv_obj_set_style_text_color(keys, tok.ink, 0);
    lv_label_set_text(keys, tr("Enter = OK     Esc = Cancel"));
    lv_obj_align(keys, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

void PdaListScreen::update_pass_modal_copy() {
    if (!pass_title_ || !pass_note_ || !pass_ta_) return;
    if (pass_prompt_ == PassPrompt::New1) {
        lv_label_set_text(pass_title_, tr("Change password"));
        // i18n: max 268 px at 11
        lv_label_set_text(pass_note_, tr("Choose a new passphrase. Confirm it next."));
        view::set_placeholder(pass_ta_, tr("new passphrase"));
    } else {
        lv_label_set_text(pass_title_, tr("Confirm passphrase"));
        // i18n: max 268 px at 11
        lv_label_set_text(pass_note_, tr("Type the same passphrase again."));
        view::set_placeholder(pass_ta_, tr("confirm passphrase"));
    }
}

void PdaListScreen::show_pass_modal() {
    ensure_pass_modal();
    update_pass_modal_copy();
    if (pass_ta_) lv_textarea_set_text(pass_ta_, "");
    if (pass_overlay_) {
        lv_obj_clear_flag(pass_overlay_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(pass_overlay_);
    }
    platform::set_text_entry(true);
    rebuild_action_bar();
}

void PdaListScreen::hide_pass_modal() {
    if (pass_overlay_) lv_obj_add_flag(pass_overlay_, LV_OBJ_FLAG_HIDDEN);
    platform::set_text_entry(false);
    rebuild_action_bar();
}

void PdaListScreen::begin_change_pass() {
    if (pass_prompt_ != PassPrompt::None || !tools::vault::notes_mode()) return;
    pending_pass_.clear();
    pass_prompt_ = PassPrompt::New1;
    show_pass_modal();
}

void PdaListScreen::cancel_change_pass() {
    if (pass_prompt_ == PassPrompt::None) return;
    pass_prompt_ = PassPrompt::None;
    pending_pass_.clear();
    hide_pass_modal();
}

void PdaListScreen::finish_change_pass() {
    if (pass_prompt_ == PassPrompt::None || !pass_ta_) return;
    const char* raw = lv_textarea_get_text(pass_ta_);
    const std::string pass = raw ? raw : "";
    if (pass_prompt_ == PassPrompt::New1) {
        if (pass.empty()) {
            show_toast("Passphrase required"); // i18n-ignore: error
            return;
        }
        pending_pass_ = pass;
        pass_prompt_ = PassPrompt::New2;
        lv_textarea_set_text(pass_ta_, "");
        update_pass_modal_copy();
        rebuild_action_bar();
        return;
    }
    if (pass != pending_pass_) {
        show_toast("Passphrases do not match"); // i18n-ignore: error
        pending_pass_.clear();
        pass_prompt_ = PassPrompt::New1;
        lv_textarea_set_text(pass_ta_, "");
        update_pass_modal_copy();
        rebuild_action_bar();
        return;
    }
    std::string error;
    if (!tools::vault::change_passphrase(pass, error)) {
        show_toast(error.empty() ? "Change failed" : error); // i18n-ignore: error
        return;
    }
    show_toast(tr("Password changed"));
    cancel_change_pass();
}

std::array<view::widgets::ActionSlot, 5> PdaListScreen::nav_actions() {
    const bool prompting = pass_prompt_ != PassPrompt::None;
    return {{
        {view::ICON_ARROW_BACK, [this, prompting]() {
             if (prompting) cancel_change_pass();
             else if (tools::vault::notes_mode()) leave_vault(false);
             else view_model().go_back();
         }},
        {view::ICON_CARET_UP, [this, prompting]() { if (!prompting) move_selection(-1); }},
        {view::ICON_CHECK, [this, prompting]() {
             if (prompting) finish_change_pass();
             else activate();
         }},
        {view::ICON_CARET_DOWN, [this, prompting]() { if (!prompting) move_selection(1); }},
        {view::ICON_PLUS, [this, prompting]() { if (!prompting) create_new(); }},
    }};
}

} // namespace screen

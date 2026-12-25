#include "file_text_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "clipboard.h"
#include "fs_root.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

#include <filesystem>
#include <fstream>
#include <system_error>

namespace screen {
namespace {

namespace fs = std::filesystem;

bool name_escapes_directory(const std::string& name) {
    if (name.empty() || name == "." || name == "..") return true;
    if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) return true;
    return false;
}

} // namespace

FileTextScreen::FileTextScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, std::string root,
                               std::string rel, std::string initial_text)
    : KvxScreen(view_model, assets),
      root_(std::move(root)),
      rel_(std::move(rel)),
      saved_text_(std::move(initial_text)) {
    init();
}

void FileTextScreen::build() {
    header_bar_ = make_header(content(), tr("Edit"));
    refresh_header();
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(14);
    if (!font) font = KVX_FONT(14);

    input_ta_ = lv_textarea_create(content());
    lv_obj_set_size(input_ta_, view::kScreenWidth - ui::px(8), view::kContentHeight - ui::px(22));
    lv_obj_align(input_ta_, LV_ALIGN_TOP_MID, 0, ui::px(20));
    lv_textarea_set_text(input_ta_, saved_text_.c_str());
    lv_obj_set_style_base_dir(input_ta_, LV_BASE_DIR_AUTO, 0); // the file's own text
    lv_obj_set_style_pad_all(input_ta_, ui::px(4), LV_PART_MAIN);
    lv_obj_set_style_bg_color(input_ta_, tok.surface, 0);
    lv_obj_set_style_bg_opa(input_ta_, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(input_ta_, tok.ink, 0);
    lv_obj_set_style_border_color(input_ta_, tok.main, 0);
    lv_obj_set_style_border_width(input_ta_, ui::px(1), 0);
    lv_obj_set_style_outline_width(input_ta_, 0, LV_PART_MAIN);
    lv_obj_set_style_text_font(input_ta_, font, 0);
    lv_obj_add_state(input_ta_, LV_STATE_FOCUSED);
}

void FileTextScreen::refresh_header() {
    if (!header_bar_) return;
    // make_header builds caret + title + Esc; the title label is the second label child of the bar.
    int label_i = 0;
    const uint32_t n = lv_obj_get_child_count(header_bar_);
    for (uint32_t i = 0; i < n; ++i) {
        lv_obj_t* child = lv_obj_get_child(header_bar_, i);
        if (!lv_obj_check_type(child, &lv_label_class)) continue;
        if (label_i == 1) {
            const std::string text = rel_.empty() ? tr("Edit") : fs::path(rel_).filename().string();
            view::set_label_text(child, text.c_str());
            return;
        }
        ++label_i;
    }
}

const char* FileTextScreen::typing_hint() const {
    // i18n: max 264 px at 11
    if (save_as_mode_) return tr("Name  Enter save  Esc cancel");
    // i18n: max 264 px at 11
    return tr("Type  6 Save  Tab/Esc menu");
}

std::string FileTextScreen::current_text() const {
    if (!input_ta_) return {};
    const char* text = lv_textarea_get_text(input_ta_);
    return text ? text : "";
}

bool FileTextScreen::is_dirty() const {
    return current_text() != saved_text_;
}

bool FileTextScreen::save_to_rel(const std::string& rel, const std::string& body) {
    std::string err;
    const std::string path = platform::resolve_under_root(root_, rel, err);
    if (path.empty() || !platform::path_is_under_root(root_, path)) {
        show_toast(err.empty() ? "Path rejected" : err); // i18n-ignore: error
        return false;
    }

    const fs::path dest(path);
    const fs::path tmp = dest.parent_path() / (dest.filename().string() + ".kvxputer.tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            show_toast("Cannot write temp"); // i18n-ignore: error
            return false;
        }
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
        if (!out) {
            std::error_code ec;
            fs::remove(tmp, ec);
            show_toast("Write failed"); // i18n-ignore: error
            return false;
        }
    }

    const std::string tmp_s = tmp.string();
    if (!platform::path_is_under_root(root_, tmp_s) || !platform::path_is_under_root(root_, path)) {
        std::error_code ec;
        fs::remove(tmp, ec);
        show_toast("Path rejected"); // i18n-ignore: error
        return false;
    }

    std::error_code ec;
    fs::rename(tmp, dest, ec);
    if (ec) {
        fs::remove(tmp, ec);
        show_toast("Save failed: " + ec.message()); // i18n-ignore: error
        return false;
    }
    return true;
}

bool FileTextScreen::save() {
    if (!input_ta_) return false;
    const std::string body = current_text();
    if (!save_to_rel(rel_, body)) return false;
    saved_text_ = body;
    show_toast(tr("Saved"));
    return true;
}

void FileTextScreen::begin_save_as() {
    if (save_as_mode_ || !input_ta_) return;
    save_as_mode_ = true;
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);
    save_as_ta_ = view::make_line_input(content(), tok, font, view::kScreenWidth - ui::px(16));
    view::set_placeholder(save_as_ta_, tr("new file name"));
    lv_obj_align(save_as_ta_, LV_ALIGN_BOTTOM_MID, 0, -ui::px(2));
    lv_obj_move_foreground(save_as_ta_);
    rebuild_action_bar();
}

void FileTextScreen::cancel_save_as() {
    if (!save_as_mode_) return;
    save_as_mode_ = false;
    if (save_as_ta_ && lv_obj_is_valid(save_as_ta_)) {
        lv_obj_delete(save_as_ta_);
    }
    save_as_ta_ = nullptr;
    rebuild_action_bar();
}

void FileTextScreen::finish_save_as() {
    if (!save_as_mode_ || !save_as_ta_) return;
    const char* raw = lv_textarea_get_text(save_as_ta_);
    const std::string name = raw ? raw : "";
    if (name_escapes_directory(name)) {
        show_toast("Bad file name"); // i18n-ignore: error
        return;
    }
    const fs::path parent = fs::path(rel_).parent_path();
    const std::string new_rel = parent.empty() ? name : (parent / name).string();
    const std::string body = current_text();
    if (!save_to_rel(new_rel, body)) return;
    rel_ = new_rel;
    saved_text_ = body;
    cancel_save_as();
    refresh_header();
    show_toast(tr("Saved as"));
}

void FileTextScreen::open_file_menu() {
    if (save_as_mode_) return;
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({tr("Save"), view::ICON_CHECK, [this]() { save(); }});
    acts.push_back({tr("Save as"), view::ICON_PDA_NOTES, [this]() { begin_save_as(); }});
    acts.push_back({tr("Copy all"), nullptr, [this]() { tools::clipboard_set(current_text()); }});
    acts.push_back({tr("Cut all"), nullptr,
                    [this]() {
                        tools::clipboard_set(current_text());
                        if (input_ta_) lv_textarea_set_text(input_ta_, "");
                    },
                    true});
    acts.push_back({tr("Paste"), nullptr,
                    [this]() {
                        if (input_ta_) lv_textarea_add_text(input_ta_, tools::clipboard_get().c_str());
                    },
                    false, tools::clipboard_has()});
    acts.push_back({tr("Clear"), nullptr, [this]() { if (input_ta_) lv_textarea_set_text(input_ta_, ""); }, true});
    acts.push_back({tr("Close"), view::ICON_ARROW_BACK, [this]() { request_leave(false); }});
    open_context_menu(tr("File"), std::move(acts));
}

void FileTextScreen::request_leave(bool home) {
    auto go = [this, home]() {
        if (home) view_model().go_home();
        else view_model().go_back();
    };
    if (!is_dirty()) {
        go();
        return;
    }
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({tr("Save"), view::ICON_CHECK, [this, go]() {
                        if (save()) go();
                    }});
    acts.push_back({tr("Discard"), view::ICON_MINUS, [go]() { go(); }, true});
    open_context_menu(tr("Save changes?"), std::move(acts));
}

bool FileTextScreen::handle_key(uint32_t key) {
    if (save_as_mode_) {
        if (key == LV_KEY_ESC) {
            cancel_save_as();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            finish_save_as();
            return true;
        }
        if (!save_as_ta_) return true;
        if (key >= 32 && key < 127) {
            lv_textarea_add_char(save_as_ta_, key);
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8) {
            lv_textarea_delete_char(save_as_ta_);
            return true;
        }
        if (key == LV_KEY_DEL || key == 127) {
            lv_textarea_delete_char_forward(save_as_ta_);
            return true;
        }
        if (key == LV_KEY_LEFT) {
            lv_textarea_cursor_left(save_as_ta_);
            return true;
        }
        if (key == LV_KEY_RIGHT) {
            lv_textarea_cursor_right(save_as_ta_);
            return true;
        }
        return true;
    }

    if (key == LV_KEY_ESC || key == platform::kKeyTab || key == LV_KEY_NEXT) {
        open_file_menu();
        return true;
    }
    if (!input_ta_) return KvxScreen::handle_key(key);
    if (key >= 32 && key < 127) {
        lv_textarea_add_char(input_ta_, key);
        return true;
    }
    if (key == LV_KEY_BACKSPACE || key == 8) {
        lv_textarea_delete_char(input_ta_);
        return true;
    }
    if (key == LV_KEY_DEL || key == 127) {
        lv_textarea_delete_char_forward(input_ta_);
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
        lv_textarea_cursor_up(input_ta_);
        return true;
    }
    if (key == LV_KEY_DOWN) {
        lv_textarea_cursor_down(input_ta_);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n') {
        lv_textarea_add_char(input_ta_, '\n');
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> FileTextScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() {
             if (save_as_mode_) cancel_save_as();
             else open_file_menu();
         }},
        {},
        {view::ICON_CHECK, [this]() {
             if (save_as_mode_) finish_save_as();
             else save();
         }},
        {},
        {view::ICON_HOUSE, [this]() {
             if (save_as_mode_) cancel_save_as();
             request_leave(true);
         }},
    }};
}

} // namespace screen

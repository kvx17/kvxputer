#include "file_text_screen.h"

#include "asset_manager.h"
#include "fs_root.h"
#include "kvx_style.h"
#include "theme.h"
#include "ui_const.h"

#include <filesystem>
#include <fstream>
#include <system_error>

namespace screen {
namespace {

namespace fs = std::filesystem;

} // namespace

FileTextScreen::FileTextScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, std::string root,
                               std::string rel, std::string initial_text)
    : KvxScreen(view_model, assets),
      root_(std::move(root)),
      rel_(std::move(rel)),
      initial_text_(std::move(initial_text)) {
    init();
}

void FileTextScreen::build() {
    const std::string title = rel_.empty() ? "Edit" : fs::path(rel_).filename().string();
    make_header(content(), title.c_str());
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(14);
    if (!font) font = &lv_font_montserrat_14;

    input_ta_ = lv_textarea_create(content());
    lv_obj_set_size(input_ta_, view::kScreenWidth - 8, view::kContentHeight - 22);
    lv_obj_align(input_ta_, LV_ALIGN_TOP_MID, 0, 20);
    lv_textarea_set_text(input_ta_, initial_text_.c_str());
    lv_obj_set_style_pad_all(input_ta_, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(input_ta_, tok.surface, 0);
    lv_obj_set_style_bg_opa(input_ta_, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(input_ta_, tok.ink, 0);
    lv_obj_set_style_border_color(input_ta_, tok.main, 0);
    lv_obj_set_style_border_width(input_ta_, 1, 0);
    lv_obj_set_style_outline_width(input_ta_, 0, LV_PART_MAIN);
    lv_obj_set_style_text_font(input_ta_, font, 0);
    lv_obj_add_state(input_ta_, LV_STATE_FOCUSED);
}

const char* FileTextScreen::typing_hint() const {
    return "Type 6=Save Esc=Cancel";
}

void FileTextScreen::save() {
    if (!input_ta_) return;
    const char* text = lv_textarea_get_text(input_ta_);
    const std::string body = text ? text : "";

    std::string err;
    const std::string path = platform::resolve_under_root(root_, rel_, err);
    if (path.empty() || !platform::path_is_under_root(root_, path)) {
        show_toast(err.empty() ? "Path rejected" : err);
        return;
    }

    const fs::path dest(path);
    const fs::path tmp = dest.parent_path() / (dest.filename().string() + ".kvxputer.tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            show_toast("Cannot write temp");
            return;
        }
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
        if (!out) {
            std::error_code ec;
            fs::remove(tmp, ec);
            show_toast("Write failed");
            return;
        }
    }

    const std::string tmp_s = tmp.string();
    if (!platform::path_is_under_root(root_, tmp_s) || !platform::path_is_under_root(root_, path)) {
        std::error_code ec;
        fs::remove(tmp, ec);
        show_toast("Path rejected");
        return;
    }

    std::error_code ec;
    fs::rename(tmp, dest, ec);
    if (ec) {
        fs::remove(tmp, ec);
        show_toast("Save failed: " + ec.message());
        return;
    }
    show_toast("Saved");
    view_model().go_back();
}

bool FileTextScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ESC) {
        view_model().go_back();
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
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {},
        {view::ICON_CHECK, [this]() { save(); }},
        {},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen

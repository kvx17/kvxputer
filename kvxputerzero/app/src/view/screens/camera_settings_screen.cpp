#include "camera_settings_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "camera_session.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

#include <array>
#include <cstdio>
#include <filesystem>
#include <string>

namespace screen {
namespace {

struct Preset {
    int value;
    const char* label;
};

constexpr std::array<Preset, 5> kPhotoSizes{{
    {0, N_("Full")}, {2560, "2560 px"}, {1920, "1920 px"}, {1280, "1280 px"}, {640, "640 px"}, // i18n-ignore: units
}};
constexpr std::array<Preset, 5> kPhotoQuality{{
    {100, N_("100 (max)")}, {95, N_("95 (high)")}, {85, "85"}, {75, "75"}, {60, N_("60 (small)")},
}};
constexpr std::array<Preset, 4> kVideoSizes{{
    {640, "640 x 480"}, {480, "480 x 360"}, {320, "320 x 240"}, {160, "160 x 120"}, // i18n-ignore: units
}};
constexpr std::array<Preset, 4> kVideoQuality{{
    {85, N_("85 (high)")}, {70, "70"}, {60, "60"}, {50, N_("50 (small)")},
}};
// Without labels: rebuild() writes these values itself.
constexpr std::array<Preset, 5> kTimer{{{0, ""}, {3, ""}, {5, ""}, {10, ""}, {30, ""}}};
constexpr std::array<Preset, 2> kSounds{{{1, ""}, {0, ""}}};
constexpr std::array<Preset, 9> kMulti{{
    {0, ""}, {2, ""}, {3, ""}, {4, ""}, {5, ""}, {6, ""}, {7, ""}, {8, ""}, {9, ""},
}};
constexpr std::array<Preset, 5> kMeK{{
    {10, "1.0"}, {15, N_("1.5 (default)")}, {20, "2.0"}, {25, "2.5"}, {30, "3.0"},
}};
constexpr std::array<Preset, 4> kMeGrain{{
    {0, N_("Off")}, {15, N_("Low")}, {35, N_("Medium")}, {60, N_("High")},
}};
constexpr std::array<Preset, 5> kMeFade{{
    {0, N_("Hard")}, {20, N_("Low")}, {40, N_("Medium (default)")}, {70, N_("Soft")}, {100, N_("Max")},
}};

template <size_t N>
const char* preset_label(const std::array<Preset, N>& presets, int value) {
    for (const auto& p : presets) {
        if (p.value == value) return p.label;
    }
    return presets[0].label;
}

template <size_t N>
int preset_step(const std::array<Preset, N>& presets, int value, int dir) {
    int idx = 0;
    for (size_t i = 0; i < N; ++i) {
        if (presets[i].value == value) idx = static_cast<int>(i);
    }
    idx = (idx + dir + static_cast<int>(N)) % static_cast<int>(N);
    return presets[static_cast<size_t>(idx)].value;
}

// Keep a long path readable in one row: show a leading ellipsis + the tail.
std::string short_path(const std::string& path, size_t max_len = 28) {
    if (path.size() <= max_len) return path;
    return "..." + path.substr(path.size() - (max_len - 3));
}

} // namespace

CameraSettingsScreen::CameraSettingsScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    cfg_ = platform::camera_load_config();
    init();
}

CameraSettingsScreen::~CameraSettingsScreen() {
    platform::set_text_entry(false);
}

void CameraSettingsScreen::build() {
    auto* root = content();
    const auto tok = tokens();
    make_header(root, tr("Camera settings"));

    font_ = assets().load_standard_font(13);
    icon_font_ = assets().load_font("Phosphor-Fill.ttf", 14);

    list_ = lv_obj_create(root);
    lv_obj_remove_style_all(list_);
    lv_obj_set_pos(list_, ui::px(4), ui::px(20));
    lv_obj_set_size(list_, view::kScreenWidth - ui::px(8), view::kContentHeight - ui::px(22));
    lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list_, ui::px(3), 0);
    lv_obj_set_scroll_dir(list_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list_, LV_SCROLLBAR_MODE_OFF);

    hint_ = lv_label_create(root);
    lv_obj_set_style_text_font(hint_, font_ ? font_ : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(hint_, tok.ink, 0);
    lv_label_set_long_mode(hint_, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(hint_, view::kScreenWidth - ui::px(16));
    lv_obj_set_pos(hint_, ui::px(8), ui::px(24));
    lv_obj_add_flag(hint_, LV_OBJ_FLAG_HIDDEN);

    input_ = view::make_line_input(root, tok, font_, view::kScreenWidth - ui::px(16));
    lv_obj_set_pos(input_, ui::px(8), ui::px(52));
    lv_obj_add_flag(input_, LV_OBJ_FLAG_HIDDEN);

    rebuild();
}

void CameraSettingsScreen::rebuild() {
    const auto tok = tokens();
    lv_obj_clean(list_);
    rows_.clear();
    const lv_font_t* f = font_ ? font_ : KVX_FONT(14);
    auto add = [&](const std::string& text, const char* icon) {
        rows_.push_back(view::make_list_row(list_, text.c_str(), icon, f, icon_font_, tok));
    };
    const auto folder = [](const std::string& path, const char* fallback) {
        return path.empty() ? std::string(fallback) : short_path(path);
    };
    const int timer = cfg_.self_timer_sec;
    const int shots = cfg_.multi_exposure;

    add(sfmt(tr("Photo size:  %s"), tr(preset_label(kPhotoSizes, cfg_.photo_max_dim))), view::ICON_CH_CAMERA);
    add(sfmt(tr("Photo quality:  %s"), tr(preset_label(kPhotoQuality, cfg_.photo_quality))), view::ICON_INFO);
    add(sfmt(tr("Photo folder:  %s"), folder(cfg_.photo_dir, tr("Default (Pictures)")).c_str()), view::ICON_CH_FILES);
    add(sfmt(tr("Video size:  %s"), preset_label(kVideoSizes, cfg_.video_max_dim)), view::ICON_CH_GALLERY);
    add(sfmt(tr("Video quality:  %s"), tr(preset_label(kVideoQuality, cfg_.video_quality))), view::ICON_INFO);
    add(sfmt(tr("Video folder:  %s"), folder(cfg_.video_dir, tr("Default (Videos)")).c_str()), view::ICON_CH_FILES);
    add(sfmt(tr("Self-timer:  %s"), timer ? sfmt(tr("%d s"), timer).c_str() : tr("Off")), view::ICON_CH_CLOCK);
    add(cfg_.sounds ? tr("Sounds:  On") : tr("Sounds:  Off"), view::ICON_INFO);
    add(sfmt(tr("Multi-exposure:  %s"), shots ? sfmt(trn("%d shot", "%d shots", shots), shots).c_str() : tr("Off")),
        view::ICON_CH_CAMERA);
    add(sfmt(tr("Exposure strength (k):  %s"), tr(preset_label(kMeK, cfg_.me_k_tenths))), view::ICON_INFO);
    add(sfmt(tr("Grain:  %s"), tr(preset_label(kMeGrain, cfg_.me_grain))), view::ICON_INFO);
    add(sfmt(tr("Mask fade:  %s"), tr(preset_label(kMeFade, cfg_.me_fade))), view::ICON_INFO);
    add(tr("Reset to defaults"), view::ICON_INFO);

    if (sel_ >= static_cast<int>(rows_.size())) sel_ = static_cast<int>(rows_.size()) - 1;
    if (sel_ < 0) sel_ = 0;
    for (size_t i = 0; i < rows_.size(); ++i)
        view::apply_row_state(rows_[i], static_cast<int>(i) == sel_, tok);
    if (!rows_.empty()) lv_obj_scroll_to_view(rows_[static_cast<size_t>(sel_)], LV_ANIM_OFF);
}

void CameraSettingsScreen::move_sel(int delta) {
    const int n = static_cast<int>(rows_.size());
    if (n <= 0) return;
    const auto tok = tokens();
    sel_ = (sel_ + delta + n) % n;
    for (int i = 0; i < n; ++i) view::apply_row_state(rows_[static_cast<size_t>(i)], i == sel_, tok);
    lv_obj_scroll_to_view(rows_[static_cast<size_t>(sel_)], LV_ANIM_OFF);
}

void CameraSettingsScreen::adjust(int delta) {
    switch (sel_) {
    case RPhotoSize:
        cfg_.photo_max_dim = preset_step(kPhotoSizes, cfg_.photo_max_dim, delta);
        break;
    case RPhotoQuality:
        cfg_.photo_quality = preset_step(kPhotoQuality, cfg_.photo_quality, delta);
        break;
    case RVideoSize:
        cfg_.video_max_dim = preset_step(kVideoSizes, cfg_.video_max_dim, delta);
        break;
    case RVideoQuality:
        cfg_.video_quality = preset_step(kVideoQuality, cfg_.video_quality, delta);
        break;
    case RTimer:
        cfg_.self_timer_sec = preset_step(kTimer, cfg_.self_timer_sec, delta);
        break;
    case RSounds:
        cfg_.sounds = preset_step(kSounds, cfg_.sounds, delta);
        break;
    case RMultiExposure:
        cfg_.multi_exposure = preset_step(kMulti, cfg_.multi_exposure, delta);
        break;
    case RMeStrength:
        cfg_.me_k_tenths = preset_step(kMeK, cfg_.me_k_tenths, delta);
        break;
    case RMeGrain:
        cfg_.me_grain = preset_step(kMeGrain, cfg_.me_grain, delta);
        break;
    case RMeFade:
        cfg_.me_fade = preset_step(kMeFade, cfg_.me_fade, delta);
        break;
    default:
        return;  // folder rows and reset don't cycle
    }
    platform::camera_save_config(cfg_);
    rebuild();
}

void CameraSettingsScreen::activate() {
    switch (sel_) {
    case RPhotoDir:
        begin_edit(RPhotoDir);
        return;
    case RVideoDir:
        begin_edit(RVideoDir);
        return;
    case RReset:
        cfg_ = platform::CameraConfig{};
        platform::camera_save_config(cfg_);
        rebuild();
        return;
    default:
        adjust(1);  // preset rows cycle on Enter
        return;
    }
}

void CameraSettingsScreen::begin_edit(int target) {
    editing_ = true;
    edit_target_ = target;
    platform::set_text_entry(true);
    const bool photo = target == RPhotoDir;
    const std::string& cur = photo ? cfg_.photo_dir : cfg_.video_dir;
    const std::string dflt = photo ? platform::camera_stills_dir() : platform::camera_videos_dir();
    lv_obj_add_flag(list_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(hint_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(input_, LV_OBJ_FLAG_HIDDEN);
    const std::string msg = sfmt(photo ? tr("Photo folder path.\nBlank = default (%s).")
                                       : tr("Video folder path.\nBlank = default (%s)."), dflt.c_str());
    lv_label_set_text(hint_, msg.c_str());
    lv_obj_update_layout(hint_);
    lv_obj_set_y(input_, std::max<int32_t>(ui::px(52), ui::px(24) + lv_obj_get_height(hint_))); // below a wrapped path
    lv_textarea_set_text(input_, cur.c_str());
    rebuild_action_bar();
}

void CameraSettingsScreen::commit_edit() {
    std::string value = input_ ? lv_textarea_get_text(input_) : "";
    // Trim surrounding whitespace.
    size_t a = 0;
    size_t b = value.size();
    while (a < b && (value[a] == ' ' || value[a] == '\t')) ++a;
    while (b > a && (value[b - 1] == ' ' || value[b - 1] == '\t')) --b;
    value = value.substr(a, b - a);

    if (!value.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(value, ec);
        if (ec) {
            lv_label_set_text(hint_, "Cannot create that folder. Edit or Esc to cancel."); // i18n-ignore: error
            return;  // stay in edit mode
        }
    }
    if (edit_target_ == RPhotoDir) cfg_.photo_dir = value;
    else if (edit_target_ == RVideoDir) cfg_.video_dir = value;
    platform::camera_save_config(cfg_);
    cancel_edit();
}

void CameraSettingsScreen::cancel_edit() {
    editing_ = false;
    edit_target_ = -1;
    platform::set_text_entry(false);
    lv_obj_add_flag(hint_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(input_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(list_, LV_OBJ_FLAG_HIDDEN);
    rebuild_action_bar();
    rebuild();
}

bool CameraSettingsScreen::handle_key(uint32_t key) {
    if (editing_) {
        if (key == LV_KEY_ENTER || key == '\n') {
            commit_edit();
            return true;
        }
        if (key == LV_KEY_ESC) {
            cancel_edit();
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
            lv_textarea_delete_char(input_);
            return true;
        }
        if (key >= 32 && key <= 126) {
            lv_textarea_add_char(input_, static_cast<char>(key));
            return true;
        }
        return true;  // swallow everything else while editing
    }

    if (key == LV_KEY_ESC || key == 's' || key == 'S') {
        view_model().go_back();  // config already saved on each change
        return true;
    }
    if (key == LV_KEY_UP) {
        move_sel(-1);
        return true;
    }
    if (key == LV_KEY_DOWN) {
        move_sel(1);
        return true;
    }
    if (key == LV_KEY_LEFT) {
        adjust(-1);
        return true;
    }
    if (key == LV_KEY_RIGHT) {
        adjust(1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n' || key == ' ') {
        activate();
        return true;
    }
    return KvxScreen::handle_key(key);
}

const char* CameraSettingsScreen::typing_hint() const {
    // i18n: max 264 px at 11
    return editing_ ? tr("Type path - Enter save - Esc cancel") : nullptr;
}

std::array<view::widgets::ActionSlot, 5> CameraSettingsScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() {
             if (editing_) cancel_edit();
             else view_model().go_back();
         }},
        {view::ICON_ARROW_UP, [this]() { if (!editing_) move_sel(-1); }},
        {view::ICON_CHECK, [this]() { if (!editing_) activate(); else commit_edit(); }},
        {view::ICON_ARROW_DOWN, [this]() { if (!editing_) move_sel(1); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen

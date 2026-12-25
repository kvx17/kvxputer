#include "sam_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "audio.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "sam_tts.h"
#include "theme.h"
#include "ui_const.h"
#include "user_paths.h"

#include <cstdio>
#include <fstream>
#include <vector>

namespace screen {
namespace {

constexpr const char* kSaveFile = "text2sam_last.txt";
constexpr const char* kDefaultText = "kvxputer rules!"; // i18n-ignore: SAM speaks English

const tools::SamPreset& preset_at(std::size_t i) {
    const auto& presets = tools::sam_presets();
    if (presets.empty()) {
        static const tools::SamPreset fallback{"Sam", {}}; // i18n-ignore: voice name
        return fallback;
    }
    return presets[i % presets.size()];
}

} // namespace

SamScreen::SamScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
    player_ = std::thread([this]() { player_main(); });
}

SamScreen::~SamScreen() {
    platform::set_text_entry(false);
    if (timer_) {
        lv_timer_delete(timer_);
        timer_ = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        stop_ = true;
        has_pending_ = false;
    }
    cv_.notify_all();
    if (player_.joinable()) player_.join();
}

void SamScreen::build() {
    const auto tok = tokens();
    const lv_font_t* loaded = assets().load_standard_font(12);
    const lv_font_t* font = loaded ? loaded : KVX_FONT(12);

    make_header(content(), tr("Text to SAM"));

    auto* hint = lv_label_create(content());
    lv_label_set_text(hint, view::device_key_hint(tr("Type a phrase, then Enter to speak.\nFn+F / Fn+X change the voice.")));
    lv_obj_set_style_text_color(hint, tok.ink, 0);
    lv_obj_set_style_text_font(hint, font, 0);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(hint, view::kScreenWidth - ui::px(8));
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(22));

    input_ta_ = view::make_line_input(content(), tok, font, view::kScreenWidth - ui::px(16));
    lv_obj_align_to(input_ta_, hint, LV_ALIGN_OUT_BOTTOM_LEFT, 0, ui::px(8));

    voice_label_ = lv_label_create(content());
    lv_obj_set_style_text_font(voice_label_, font, 0);
    lv_obj_set_style_text_color(voice_label_, tok.accent, 0);
    lv_obj_set_width(voice_label_, view::kScreenWidth - ui::px(16));
    lv_obj_align_to(voice_label_, input_ta_, LV_ALIGN_OUT_BOTTOM_LEFT, 0, ui::px(10));

    status_label_ = lv_label_create(content());
    lv_obj_set_style_text_font(status_label_, font, 0);
    lv_obj_set_style_text_color(status_label_, tok.main, 0);
    lv_label_set_long_mode(status_label_, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(status_label_, view::kScreenWidth - ui::px(8));
    lv_obj_align_to(status_label_, voice_label_, LV_ALIGN_OUT_BOTTOM_LEFT, 0, ui::px(6));
    lv_label_set_text(status_label_, tr("ready"));

    load_saved_text();
    refresh_voice();
    timer_ = lv_timer_create(tick_cb, 100, this);
}

void SamScreen::on_shown() {
    // Bare F/X/Z/C must type as letters here, so turn on text entry. Fn+F / Fn+X
    // still arrive as Up / Down arrows for the voice picker.
    platform::set_text_entry(true);
}

const char* SamScreen::typing_hint() const {
    // i18n: max 264 px at 11
    return view::device_key_hint(tr("Type · Enter speak · Fn+F/X voice · Esc back"));
}

void SamScreen::load_saved_text() {
    std::string text;
    std::ifstream in(tools::config_file(kSaveFile), std::ios::binary);
    if (in) {
        std::getline(in, text);
    }
    if (text.empty()) text = kDefaultText;
    lv_textarea_set_text(input_ta_, text.c_str());
}

void SamScreen::save_text(const std::string& text) {
    std::ofstream out(tools::config_file(kSaveFile), std::ios::binary | std::ios::trunc);
    if (out) out << text << "\n";
}

void SamScreen::refresh_voice() {
    if (!voice_label_) return;
    const std::string label = sfmt(tr("Voice: %s"), preset_at(preset_).name);
    lv_label_set_text(voice_label_, label.c_str());
}

void SamScreen::cycle_voice(int dir) {
    const std::size_t count = tools::sam_presets().size();
    if (count == 0) return;
    if (dir < 0) {
        preset_ = (preset_ + count - 1) % count;
    } else {
        preset_ = (preset_ + 1) % count;
    }
    refresh_voice();
}

void SamScreen::speak() {
    if (!input_ta_) return;
    const char* raw = lv_textarea_get_text(input_ta_);
    std::string text = raw ? raw : "";
    if (text.empty()) {
        set_status(tr("type something first"));
        return;
    }
    view_model().set_work_input(text);
    save_text(text);
    {
        std::lock_guard<std::mutex> lock(mu_);
        pending_text_ = text;
        pending_preset_ = preset_;
        has_pending_ = true;
        ++generation_;
    }
    cv_.notify_all();
}

void SamScreen::set_status(std::string message) {
    std::lock_guard<std::mutex> lock(mu_);
    status_ = std::move(message);
    status_dirty_ = true;
}

void SamScreen::tick_cb(lv_timer_t* timer) {
    auto* self = static_cast<SamScreen*>(lv_timer_get_user_data(timer));
    if (!self || !self->status_label_) return;
    std::string text;
    {
        std::lock_guard<std::mutex> lock(self->mu_);
        if (!self->status_dirty_) return;
        self->status_dirty_ = false;
        text = self->status_;
    }
    lv_label_set_text(self->status_label_, text.c_str());
}

void SamScreen::player_main() {
    while (true) {
        std::string text;
        std::size_t preset = 0;
        std::size_t my_gen = 0;
        {
            std::unique_lock<std::mutex> lock(mu_);
            cv_.wait(lock, [this]() { return stop_ || has_pending_; });
            if (stop_) return;
            text = pending_text_;
            preset = pending_preset_;
            has_pending_ = false;
            my_gen = generation_;
        }

        const tools::SamPreset& voice = preset_at(preset);
        set_status(sfmt(tr("%s: rendering…"), voice.name));

        std::vector<int16_t> pcm;
        std::string err;
        if (!tools::sam_render(text, voice.voice, pcm, err)) {
            set_status(err.empty() ? "render failed" : err); // i18n-ignore: error
            continue;
        }

        // A newer phrase arrived while rendering — skip straight to it.
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (stop_) return;
            if (my_gen != generation_) continue;
        }

        const std::string play = platform::raw_pcm_player(22050);
        FILE* pipe = popen(play.c_str(), "w");
        if (!pipe) {
            set_status(platform::playback_uses_pulse() ? "audio unavailable (pacat)" // i18n-ignore: error
                                                       : "audio unavailable (aplay)"); // i18n-ignore: error
            continue;
        }
        setvbuf(pipe, nullptr, _IONBF, 0);
        set_status(sfmt(tr("%s: speaking…"), voice.name));

        constexpr std::size_t kChunk = 4096;
        bool superseded = false;
        bool failed = false;
        for (std::size_t off = 0; off < pcm.size(); off += kChunk) {
            {
                std::lock_guard<std::mutex> lock(mu_);
                if (stop_) {
                    superseded = true;
                    break;
                }
                if (my_gen != generation_) {
                    superseded = true;
                    break;
                }
            }
            const std::size_t n = std::min(kChunk, pcm.size() - off);
            if (fwrite(pcm.data() + off, sizeof(int16_t), n, pipe) != n) {
                failed = true;
                break;
            }
        }
        pclose(pipe);

        {
            std::lock_guard<std::mutex> lock(mu_);
            if (stop_) return;
            if (my_gen != generation_ || has_pending_) continue;
        }
        if (failed) {
            set_status("audio playback failed"); // i18n-ignore: error
        } else if (!superseded) {
            set_status(sfmt(tr("%s: ready"), voice.name));
        }
    }
}

bool SamScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ENTER) {
        speak();
        return true;
    }
    if (key == LV_KEY_UP) {
        cycle_voice(-1);
        return true;
    }
    if (key == LV_KEY_DOWN) {
        cycle_voice(1);
        return true;
    }
    if (!input_ta_) return KvxScreen::handle_key(key);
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
    if (key >= 32 && key <= 126) {
        lv_textarea_add_char(input_ta_, key);
        return true;
    }
    return KvxScreen::handle_key(key);
}

} // namespace screen

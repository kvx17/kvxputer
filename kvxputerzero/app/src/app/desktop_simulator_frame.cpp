/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "desktop_simulator_frame.h"

#if KVX_SDL_HOST

#include "asset_manager.h"
#include "desktop_virtual_keypad.h"
#include "linux_input.h"
#include "logger.h"
#include "theme.h"

#include <SDL.h>
#include <png.h>

#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace app {
namespace {
// KVX_INPUT_LOG=1: one stderr line per pointer / touch event, to see what the panel really sends.
void log_input_event(const SDL_Event& e) {
    const auto t = static_cast<unsigned>(e.common.timestamp);
    switch (e.type) {
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        std::fprintf(stderr, "[input] %u mouse%s which=%u btn=%d %d,%d\n", t, e.type == SDL_MOUSEBUTTONDOWN ? "down" : "up",
                     e.button.which, e.button.button, e.button.x, e.button.y);
        break;
    case SDL_MOUSEMOTION:
        std::fprintf(stderr, "[input] %u motion which=%u state=%u %d,%d\n", t, e.motion.which, e.motion.state, e.motion.x, e.motion.y);
        break;
    case SDL_FINGERDOWN:
    case SDL_FINGERUP:
    case SDL_FINGERMOTION:
        std::fprintf(stderr, "[input] %u finger%s id=%lld %.3f,%.3f\n", t,
                     e.type == SDL_FINGERDOWN ? "down" : e.type == SDL_FINGERUP ? "up" : "move",
                     static_cast<long long>(e.tfinger.fingerId), e.tfinger.x, e.tfinger.y);
        break;
    case SDL_MULTIGESTURE:
        std::fprintf(stderr, "[input] %u pinch fingers=%u dist=%.4f rot=%.4f\n", t, e.mgesture.numFingers,
                     e.mgesture.dDist, e.mgesture.dTheta);
        break;
    default:
        break;
    }
}


constexpr SDL_Rect kScreenRect{DesktopSimulatorFrame::kScreenX,
                               DesktopSimulatorFrame::kScreenY,
                               view::kScreenWidth,
                               view::kScreenHeight};

uint32_t map_control_key(SDL_Keycode key) {
    switch (key) {
        case SDLK_RIGHT:
        case SDLK_KP_PLUS:
            return LV_KEY_RIGHT;
        case SDLK_LEFT:
        case SDLK_KP_MINUS:
            return LV_KEY_LEFT;
        case SDLK_UP:
            return LV_KEY_UP;
        case SDLK_DOWN:
            return LV_KEY_DOWN;
        case SDLK_ESCAPE:
            return LV_KEY_ESC;
        case SDLK_BACKSPACE:
            return LV_KEY_BACKSPACE;
        case SDLK_DELETE:
            return LV_KEY_DEL;
        case SDLK_KP_ENTER:
        case SDLK_RETURN:
            return LV_KEY_ENTER;
        case SDLK_TAB:
            return platform::kKeyTab;
        case SDLK_PAGEDOWN:
            return LV_KEY_NEXT;
        case SDLK_PAGEUP:
            return LV_KEY_PREV;
        case SDLK_HOME:
            return LV_KEY_HOME;
        case SDLK_END:
            return LV_KEY_END;
        case SDLK_PRINTSCREEN:
            return platform::kKeyPrintScreen;
        case SDLK_HELP:
        case SDLK_F1:
            return platform::kKeyHelp;
        case SDLK_KP_4:
            return '4';
        default:
            return 0;
    }
}

// Unshifted host punctuation/space. SDL keycodes for these match ASCII, so a
// normal keyboard can type CIDR / paths without Sym+letter (device still uses Sym).
// Shifted symbols (!@# etc.) stay on SDL_TEXTINPUT.
bool map_host_punctuation(SDL_Keycode key, uint32_t& out) {
    switch (key) {
        case SDLK_SPACE:
        case SDLK_EXCLAIM:
        case SDLK_QUOTEDBL:
        case SDLK_HASH:
        case SDLK_DOLLAR:
        case SDLK_PERCENT:
        case SDLK_AMPERSAND:
        case SDLK_QUOTE:
        case SDLK_LEFTPAREN:
        case SDLK_RIGHTPAREN:
        case SDLK_ASTERISK:
        case SDLK_PLUS:
        case SDLK_COMMA:
        case SDLK_MINUS:
        case SDLK_PERIOD:
        case SDLK_SLASH:
        case SDLK_COLON:
        case SDLK_SEMICOLON:
        case SDLK_LESS:
        case SDLK_EQUALS:
        case SDLK_GREATER:
        case SDLK_QUESTION:
        case SDLK_AT:
        case SDLK_LEFTBRACKET:
        case SDLK_BACKSLASH:
        case SDLK_RIGHTBRACKET:
        case SDLK_CARET:
        case SDLK_UNDERSCORE:
        case SDLK_BACKQUOTE:
        case SDLK_KP_PERIOD:
        case SDLK_KP_DIVIDE:
        case SDLK_KP_MULTIPLY:
            // KP +/- are nav (Left/Right) via map_control_key — do not treat as text.
            out = static_cast<uint32_t>(key);
            if (key == SDLK_KP_PERIOD) out = '.';
            else if (key == SDLK_KP_DIVIDE) out = '/';
            else if (key == SDLK_KP_MULTIPLY) out = '*';
            return out >= 32 && out <= 126;
        default:
            return false;
    }
}

uint32_t utf8_character_size(const char* text) {
    const auto lead = static_cast<uint8_t>(*text);
    if ((lead & 0x80U) == 0) return 1;
    if ((lead & 0xe0U) == 0xc0U) return 2;
    if ((lead & 0xf0U) == 0xe0U) return 3;
    if ((lead & 0xf8U) == 0xf0U) return 4;
    return 1;
}

} // namespace

DesktopSimulatorFrame::DesktopSimulatorFrame(const AssetManager& assets) {
    initialized_ = initialize_sdl() && load_shell_textures(assets) && initialize_display();
    if (!initialized_) {
        LOG_ERROR("failed to initialize desktop SDL compositor");
    }
}

DesktopSimulatorFrame::~DesktopSimulatorFrame() {
    if (theme_observer_) {
        lv_observer_remove(theme_observer_);
        theme_observer_ = nullptr;
    }

    keypad_.reset();
    if (pointer_) lv_indev_delete(pointer_);
    if (encoder_) lv_indev_delete(encoder_);
    pointer_ = nullptr;
    encoder_ = nullptr;

    if (display_) {
        lv_display_delete(display_);
        display_ = nullptr;
    }
    if (lvgl_texture_) SDL_DestroyTexture(lvgl_texture_);
    if (light_texture_) SDL_DestroyTexture(light_texture_);
    if (dark_texture_) SDL_DestroyTexture(dark_texture_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);

    SDL_StopTextInput();
    SDL_Quit();
}

lv_display_t* DesktopSimulatorFrame::display() const {
    return initialized_ ? display_ : nullptr;
}

bool DesktopSimulatorFrame::initialize_sdl() {
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "best");
    SDL_SetHint("SDL_WINDOWS_DPI_AWARENESS", "permonitorv2");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_TIMER) != 0) {
        LOG_ERROR("SDL_Init failed: {}", SDL_GetError());
        return false;
    }

    Uint32 window_flags = SDL_WINDOW_ALLOW_HIGHDPI;
#if KVX_DEVICE_HACKBERRY_CM5
    // On the device the UI owns the panel; KVX_WINDOWED=1 keeps a normal window.
    const char* windowed = std::getenv("KVX_WINDOWED");
    if (!windowed || windowed[0] == '\0' || windowed[0] == '0') {
        window_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    }
#endif
    window_ = SDL_CreateWindow("kvxputerzero",
                               SDL_WINDOWPOS_CENTERED,
                               SDL_WINDOWPOS_CENTERED,
                               kWidth,
                               kHeight,
                               window_flags);
    if (!window_) {
        LOG_ERROR("SDL_CreateWindow failed: {}", SDL_GetError());
        return false;
    }

    renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) {
        LOG_WARN("accelerated vsync renderer unavailable: {}", SDL_GetError());
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED);
    }
    if (!renderer_) {
        LOG_WARN("hardware renderer unavailable, falling back to software: {}", SDL_GetError());
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!renderer_) {
        LOG_ERROR("SDL_CreateRenderer failed: {}", SDL_GetError());
        return false;
    }

    if (SDL_RenderSetLogicalSize(renderer_, kWidth, kHeight) != 0) {
        LOG_ERROR("SDL_RenderSetLogicalSize failed: {}", SDL_GetError());
        return false;
    }

    SDL_RendererInfo info{};
    SDL_GetRendererInfo(renderer_, &info);
    LOG_INFO("SDL renderer: {} accelerated={} vsync={}",
             info.name ? info.name : "unknown",
             (info.flags & SDL_RENDERER_ACCELERATED) != 0,
             (info.flags & SDL_RENDERER_PRESENTVSYNC) != 0);
    SDL_StartTextInput();
    lv_tick_set_cb(SDL_GetTicks);
    lv_delay_set_cb(SDL_Delay);
    return true;
}

bool DesktopSimulatorFrame::load_shell_textures(const AssetManager& assets) {
    if constexpr (!kBezel) {
        LV_UNUSED(assets);
        return true;
    }
    const auto light_path = assets.resolve("images/cp0-light.png");
    const auto dark_path = assets.resolve("images/cp0-dark.png");
    if (light_path.empty() || dark_path.empty()) {
        LOG_ERROR("desktop simulator shell assets are missing");
        return false;
    }

    light_texture_ = load_png_texture(light_path.string().c_str());
    dark_texture_ = load_png_texture(dark_path.string().c_str());
    return light_texture_ && dark_texture_;
}

SDL_Texture* DesktopSimulatorFrame::load_png_texture(const char* path) {
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&image, path)) {
        LOG_ERROR("failed to read PNG {}: {}", path, image.message);
        return nullptr;
    }

    image.format = PNG_FORMAT_RGBA;
    std::vector<uint8_t> pixels(PNG_IMAGE_SIZE(image));
    if (!png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr)) {
        LOG_ERROR("failed to decode PNG {}: {}", path, image.message);
        png_image_free(&image);
        return nullptr;
    }

    auto* surface = SDL_CreateRGBSurfaceWithFormatFrom(pixels.data(),
                                                        static_cast<int>(image.width),
                                                        static_cast<int>(image.height),
                                                        32,
                                                        static_cast<int>(image.width * 4U),
                                                        SDL_PIXELFORMAT_RGBA32);
    if (!surface) {
        LOG_ERROR("failed to create SDL surface for {}: {}", path, SDL_GetError());
        png_image_free(&image);
        return nullptr;
    }

    auto* texture = SDL_CreateTextureFromSurface(renderer_, surface);
    SDL_FreeSurface(surface);
    png_image_free(&image);
    if (!texture) {
        LOG_ERROR("failed to create SDL texture for {}: {}", path, SDL_GetError());
    }
    return texture;
}

bool DesktopSimulatorFrame::initialize_display() {
    lvgl_texture_ = SDL_CreateTexture(renderer_,
                                      SDL_PIXELFORMAT_ARGB8888,
                                      SDL_TEXTUREACCESS_STREAMING,
                                      view::kScreenWidth,
                                      view::kScreenHeight);
    if (!lvgl_texture_) {
        LOG_ERROR("failed to create LVGL SDL texture: {}", SDL_GetError());
        return false;
    }
    SDL_SetTextureBlendMode(lvgl_texture_, SDL_BLENDMODE_NONE);
#if SDL_VERSION_ATLEAST(2, 0, 12)
    SDL_SetTextureScaleMode(lvgl_texture_, SDL_ScaleModeNearest);
#endif

    display_ = lv_display_create(view::kScreenWidth, view::kScreenHeight);
    if (!display_) {
        return false;
    }

    framebuffer_.resize(static_cast<size_t>(view::kScreenWidth) * view::kScreenHeight);
    lv_display_set_driver_data(display_, this);
    lv_display_set_color_format(display_, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(display_,
                           framebuffer_.data(),
                           nullptr,
                           framebuffer_.size() * sizeof(framebuffer_[0]),
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display_, flush_cb);

    pointer_ = lv_indev_create();
    lv_indev_set_type(pointer_, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(pointer_, pointer_read_cb);
    lv_indev_set_driver_data(pointer_, this);
    lv_indev_set_mode(pointer_, LV_INDEV_MODE_EVENT);
    lv_indev_set_display(pointer_, display_);

    encoder_ = lv_indev_create();
    lv_indev_set_type(encoder_, LV_INDEV_TYPE_ENCODER);
    lv_indev_set_read_cb(encoder_, encoder_read_cb);
    lv_indev_set_driver_data(encoder_, this);
    lv_indev_set_mode(encoder_, LV_INDEV_MODE_EVENT);
    lv_indev_set_display(encoder_, display_);

    keypad_ = std::make_unique<DesktopVirtualKeypad>(display_);
    render();
    return true;
}

void DesktopSimulatorFrame::bind_dark_mode(lv_subject_t* dark_mode_subject) {
    if (!dark_mode_subject) {
        return;
    }
    if (theme_observer_) {
        lv_observer_remove(theme_observer_);
    }
    theme_observer_ = lv_subject_add_observer(dark_mode_subject, theme_observer, this);
}

void DesktopSimulatorFrame::theme_observer(lv_observer_t* observer, lv_subject_t* subject) {
    auto* frame = static_cast<DesktopSimulatorFrame*>(lv_observer_get_user_data(observer));
    if (frame) {
        frame->set_dark_mode(lv_subject_get_int(subject) != 0);
    }
}

void DesktopSimulatorFrame::set_dark_mode(bool dark_mode) {
    dark_mode_ = dark_mode;
    render();
}

void DesktopSimulatorFrame::flush_cb(lv_display_t* display, const lv_area_t* area, uint8_t* px_map) {
    LV_UNUSED(area);
    LV_UNUSED(px_map);
    auto* frame = static_cast<DesktopSimulatorFrame*>(lv_display_get_driver_data(display));
    if (frame && lv_display_flush_is_last(display)) {
        SDL_UpdateTexture(frame->lvgl_texture_,
                          nullptr,
                          frame->framebuffer_.data(),
                          view::kScreenWidth * static_cast<int>(sizeof(uint32_t)));
        frame->render();
    }
    lv_display_flush_ready(display);
}

void DesktopSimulatorFrame::pointer_read_cb(lv_indev_t* indev, lv_indev_data_t* data) {
    auto* frame = static_cast<DesktopSimulatorFrame*>(lv_indev_get_driver_data(indev));
    data->point.x = frame->pointer_x_;
    data->point.y = frame->pointer_y_;
    data->state = frame->pointer_pressed_ ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void DesktopSimulatorFrame::encoder_read_cb(lv_indev_t* indev, lv_indev_data_t* data) {
    auto* frame = static_cast<DesktopSimulatorFrame*>(lv_indev_get_driver_data(indev));
    data->enc_diff = frame->encoder_diff_;
    data->state = frame->encoder_pressed_ ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    frame->encoder_diff_ = 0;
}

bool DesktopSimulatorFrame::process_events() {
    if (!initialized_) {
        return false;
    }

    bool running = true;
    SDL_Event event{};
    static const bool input_log = std::getenv("KVX_INPUT_LOG") != nullptr; // touch / mouse debugging
    while (SDL_PollEvent(&event)) {
        if (input_log) log_input_event(event);
        if (merge_trackpad_select(event, running)) continue;
        handle_event(event, running);
    }
    if (!held_clicks_.empty() && SDL_GetTicks() - held_clicks_.front().button.timestamp > kSelectMergeMs) {
        // No Enter followed: a real click or tap. Deliver it now.
        const auto held = std::move(held_clicks_);
        held_clicks_.clear();
        for (const auto& click : held) handle_event(click, running);
    }

    // Desktop debug: /tmp/kvx_inject_keys — one token per frame (Esc Enter Sym letter/digit).
    if (keypad_) {
        std::ifstream inject("/tmp/kvx_inject_keys");
        if (inject) {
            std::vector<std::string> tokens;
            for (std::string token; inject >> token;) tokens.push_back(std::move(token));
            inject.close();
            std::remove("/tmp/kvx_inject_keys");
            if (!tokens.empty()) {
                const std::string token = tokens.front();
                if (token == "Esc" || token == "Escape") {
                    keypad_->emit_key(LV_KEY_ESC);
                } else if (token == "Enter" || token == "Return") {
                    keypad_->emit_key(LV_KEY_ENTER);
                } else if (token == "Sym") {
                    keypad_->handle_pointer(8 + 25, 195 + 49 + 23, true);
                    keypad_->handle_pointer(8 + 25, 195 + 49 + 23, false);
                } else if (token.size() == 1) {
                    const char ch = token[0];
                    if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
                        keypad_->host_key_event(ch, true);
                        keypad_->host_key_event(ch, false);
                    } else if (ch >= 'A' && ch <= 'Z') {
                        keypad_->set_host_shift(true);
                        keypad_->host_key_event(static_cast<char>(ch - 'A' + 'a'), true);
                        keypad_->host_key_event(static_cast<char>(ch - 'A' + 'a'), false);
                        keypad_->set_host_shift(false);
                    } else {
                        keypad_->emit_key(static_cast<uint32_t>(static_cast<unsigned char>(ch)));
                    }
                }
                if (tokens.size() > 1) {
                    std::ofstream rest("/tmp/kvx_inject_keys");
                    for (size_t i = 1; i < tokens.size(); ++i) {
                        if (i > 1) rest << ' ';
                        rest << tokens[i];
                    }
                }
            }
        }
    }
    return running;
}

void DesktopSimulatorFrame::begin_input_gate() {
    gate_active_ = true;
    gate_triggered_ = false;
}

bool DesktopSimulatorFrame::gate_engaged() const {
    return gate_active_ || !SDL_TICKS_PASSED(SDL_GetTicks(), gate_grace_until_);
}

namespace {
// Widgets flagged USER_1 (the map canvas) take raw drags and pinches themselves.
bool owns_drag(int32_t x, int32_t y) {
    lv_point_t p{x, y};
    for (auto* obj = lv_indev_search_obj(lv_screen_active(), &p); obj; obj = lv_obj_get_parent(obj))
        if (lv_obj_has_flag(obj, LV_OBJ_FLAG_USER_1)) return true;
    return false;
}
} // namespace

void DesktopSimulatorFrame::end_input_gate() {
    gate_active_ = false;
    gate_triggered_ = false;
    // A double tap or double key press: the first skips the intro, the second must not
    // land on the menu.
    gate_grace_until_ = SDL_GetTicks() + 350;
}

// True when the event belongs to the boot intro and must not reach the UI.
// The HackberryPi kvxducky trackpad press sends a left click at the (often hidden)
// pointer and, a few ms later, Enter. Taken separately, the click opens whatever sits
// under the pointer before Enter opens the selected item. Hold left-button events
// briefly; if Enter follows, the press was a select key and the click is dropped.
bool DesktopSimulatorFrame::merge_trackpad_select(const SDL_Event& event, bool& running) {
    const bool gating = gate_engaged();
    if (gating || kBezel) return false; // the intro gate owns input; the bezel simulator clicks keys
    // Touch never sends the extra Enter; only the trackpad (a real mouse) is held back.
    const bool left_button = (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) &&
                             event.button.button == SDL_BUTTON_LEFT && event.button.which != SDL_TOUCH_MOUSEID;
    if (left_button) {
        held_clicks_.push_back(event);
        return true;
    }
    // A held left press that moves is a drag (mouse or trackpad), never the trackpad select
    // press: deliver it now so the drag keeps its pressed state.
    if (!held_clicks_.empty() && event.type == SDL_MOUSEMOTION &&
        held_clicks_.back().type == SDL_MOUSEBUTTONDOWN &&
        std::abs(event.motion.x - held_clicks_.back().button.x) + std::abs(event.motion.y - held_clicks_.back().button.y) > 8) {
        const auto held = std::move(held_clicks_);
        held_clicks_.clear();
        for (const auto& click : held) handle_event(click, running);
    }
    if (!held_clicks_.empty() && event.type == SDL_KEYDOWN && !event.key.repeat &&
        (event.key.keysym.sym == SDLK_RETURN || event.key.keysym.sym == SDLK_KP_ENTER) &&
        event.key.timestamp - held_clicks_.front().button.timestamp <= kSelectMergeMs) {
        held_clicks_.clear();
        handle_event(event, running);
        return true;
    }
    return false;
}

bool DesktopSimulatorFrame::gate_filter(const SDL_Event& event) {
    const bool gating = gate_engaged();
    switch (event.type) {
        case SDL_KEYDOWN:
            if (!gating) return gate_keys_.count(event.key.keysym.sym) > 0; // auto-repeat
            gate_triggered_ = true;
            gate_keys_.insert(event.key.keysym.sym);
            return true;
        case SDL_KEYUP:
            if (gate_keys_.erase(event.key.keysym.sym) > 0) return true;
            return gating;
        case SDL_TEXTINPUT:
            return gating || !gate_keys_.empty();
        case SDL_MOUSEBUTTONDOWN:
            if (!gating) return false;
            gate_triggered_ = true;
            gate_buttons_ |= 1u << event.button.button;
            return true;
        case SDL_MOUSEBUTTONUP:
            if (gate_buttons_ & (1u << event.button.button)) {
                gate_buttons_ &= ~(1u << event.button.button);
                return true;
            }
            return gating;
        case SDL_FINGERDOWN:
        case SDL_MOUSEWHEEL:
            if (!gating) return false;
            gate_triggered_ = true;
            return true;
        default:
            return false;
    }
}

void DesktopSimulatorFrame::handle_event(const SDL_Event& event, bool& running) {
    if (gate_filter(event)) {
        return;
    }
    switch (event.type) {
        case SDL_QUIT:
            running = false;
            return;
        case SDL_WINDOWEVENT:
            if (event.window.event == SDL_WINDOWEVENT_CLOSE) running = false;
            if (event.window.event == SDL_WINDOWEVENT_EXPOSED) render();
            if (event.window.event == SDL_WINDOWEVENT_LEAVE) update_pointer(0, 0, false);
            return;
        case SDL_MULTIGESTURE:
            // Pinch over a widget that owns its drags (the map): every ~6% of screen size is one
            // zoom step, sent as the widget's =/- keys.
            if (event.mgesture.numFingers == 2 &&
                owns_drag(static_cast<int32_t>(event.mgesture.x * view::kScreenWidth),
                          static_cast<int32_t>(event.mgesture.y * view::kScreenHeight))) {
                pinch_acc_ += event.mgesture.dDist;
                for (; pinch_acc_ >= 0.06F; pinch_acc_ -= 0.06F) emit_physical_key('=', true), emit_physical_key('=', false);
                for (; pinch_acc_ <= -0.06F; pinch_acc_ += 0.06F) emit_physical_key('-', true), emit_physical_key('-', false);
            }
            return;
        case SDL_MOUSEMOTION:
            update_pointer(event.motion.x, event.motion.y, pointer_pressed_);
            if constexpr (!kBezel) {
                if (pointer_pressed_) track_vertical_swipe(pointer_x_, pointer_y_, true, false);
            }
            return;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP: {
            const bool pressed = event.type == SDL_MOUSEBUTTONDOWN;
            if (event.button.button == SDL_BUTTON_LEFT) {
                float logical_x = 0.0F;
                float logical_y = 0.0F;
                SDL_RenderWindowToLogical(renderer_, event.button.x, event.button.y, &logical_x, &logical_y);
                const auto x = static_cast<int32_t>(logical_x);
                const auto y = static_cast<int32_t>(logical_y);
                const bool in_screen = x >= kScreenRect.x && x < kScreenRect.x + kScreenRect.w &&
                                       y >= kScreenRect.y && y < kScreenRect.y + kScreenRect.h;
                update_pointer(event.button.x, event.button.y, pressed && in_screen);
                if constexpr (kBezel) keypad_->handle_pointer(x, y, pressed);
                if constexpr (!kBezel) {
                    track_edge_swipe(x, y, pressed);
                    track_vertical_swipe(pointer_x_, pointer_y_, pressed && in_screen, !pressed);
                }
                render();
            }
            else if (event.button.button == SDL_BUTTON_RIGHT && !kBezel) {
                // Right click / two-finger tap: the Tab context menu, like the keypad.
                emit_physical_key(static_cast<int32_t>(platform::kKeyTab), pressed);
            }
            else if (event.button.button == SDL_BUTTON_MIDDLE) {
                encoder_pressed_ = pressed;
                lv_indev_read(encoder_);
            }
            return;
        }
        case SDL_MOUSEWHEEL:
            if (ui::kLarge && wheel_scroll(event.wheel.x, event.wheel.y)) return;
            encoder_diff_ = static_cast<int16_t>(-event.wheel.y);
            lv_indev_read(encoder_);
            return;
        case SDL_KEYDOWN:
        case SDL_KEYUP: {
            if (event.key.repeat) {
                return;
            }
            const bool down = event.type == SDL_KEYDOWN;
            const auto sym = event.key.keysym.sym;
            const auto mod = event.key.keysym.mod;
            if (keypad_) {
                if (sym == SDLK_LALT || sym == SDLK_RALT) {
                    keypad_->set_host_fn(down);
                    return;
                }
                if (sym == SDLK_LSHIFT || sym == SDLK_RSHIFT) {
                    keypad_->set_host_shift(down);
                    return;
                }
                char base = 0;
                if ((mod & KMOD_CTRL) == 0 && sym >= SDLK_a && sym <= SDLK_z) {
                    base = static_cast<char>(sym);
                }
                else if ((mod & KMOD_CTRL) == 0 && sym >= SDLK_0 && sym <= SDLK_9) {
                    base = static_cast<char>(sym);
                }
                if (base != 0) {
                    keypad_->host_key_event(base, down);
                    if (down) {
                        // Suppress the duplicate SDL_TEXTINPUT for this letter/digit.
                        // Character-specific so a stale flag cannot eat '.' '/' ',' later.
                        const bool shifted = (mod & KMOD_SHIFT) != 0;
                        swallow_text_char_ =
                            (shifted && base >= 'a' && base <= 'z') ? (base - 'a' + 'A') : base;
                    }
                    return;
                }
                // Host '.' '/' ',' ' ' etc. — do not require Sym+letter (device still does).
                uint32_t punct = 0;
                const bool no_chord = (mod & (KMOD_CTRL | KMOD_ALT | KMOD_GUI)) == 0;
                const bool unshifted = (mod & KMOD_SHIFT) == 0;
                if (no_chord && unshifted && map_host_punctuation(sym, punct)) {
                    keypad_->emit_key_state(punct, down);
                    if (down) {
                        swallow_text_char_ = static_cast<int>(punct);
                    }
                    return;
                }
            }
            const auto control = map_control_key(sym);
            if (control != 0) {
                emit_physical_key(static_cast<int32_t>(control), down);
            }
            return;
        }
        case SDL_TEXTINPUT: {
            const char* cursor = event.text.text;
            if (swallow_text_char_ >= 0 && cursor &&
                static_cast<unsigned char>(cursor[0]) ==
                    static_cast<unsigned char>(swallow_text_char_)) {
                swallow_text_char_ = -1;
                return;
            }
            swallow_text_char_ = -1;
            while (cursor && *cursor != '\0') {
                const auto length = utf8_character_size(cursor);
                uint32_t key = 0;
                std::copy_n(reinterpret_cast<const uint8_t*>(cursor),
                            std::min<uint32_t>(length, sizeof(key)),
                            reinterpret_cast<uint8_t*>(&key));
                if (keypad_ && key != '4') {
                    keypad_->emit_key(key);
                }
                cursor += length;
            }
            return;
        }
        default:
            return;
    }
}

// Touch back gesture: a swipe that starts at the left edge and travels right is Esc.
// Only edge swipes count, so map panning and horizontal scrolling keep working.
void DesktopSimulatorFrame::track_edge_swipe(int32_t x, int32_t y, bool pressed) {
    const int32_t edge = ui::px(14);
    const int32_t travel = view::kScreenWidth / 5;
    if (pressed) {
        swipe_active_ = x < edge;
        swipe_x_ = x;
        swipe_y_ = y;
        swipe_ticks_ = SDL_GetTicks();
        return;
    }
    if (!swipe_active_) return;
    swipe_active_ = false;
    const bool fast = SDL_GetTicks() - swipe_ticks_ < 800;
    if (fast && x - swipe_x_ > travel && std::abs(y - swipe_y_) < travel) {
        emit_physical_key(static_cast<int32_t>(LV_KEY_ESC), true);
        emit_physical_key(static_cast<int32_t>(LV_KEY_ESC), false);
    }
}

void DesktopSimulatorFrame::inject_pointer(const std::string& kind, int x, int y) {
    // Script points are screen pixels; the window may be scaled (offscreen test window).
    int wx = 0, wy = 0;
    SDL_RenderLogicalToWindow(renderer_, static_cast<float>(x + kScreenRect.x), static_cast<float>(y + kScreenRect.y), &wx, &wy);
    x = wx - kScreenRect.x;
    y = wy - kScreenRect.y;
    SDL_Event e{};
    e.type = kind == "down" ? SDL_MOUSEBUTTONDOWN : kind == "up" ? SDL_MOUSEBUTTONUP : SDL_MOUSEMOTION;
    if (e.type == SDL_MOUSEMOTION) {
        e.motion.x = x + kScreenRect.x;
        e.motion.y = y + kScreenRect.y;
        e.motion.state = SDL_BUTTON_LMASK;
    } else {
        e.button.button = SDL_BUTTON_LEFT;
        e.button.which = 0;
        e.button.x = x + kScreenRect.x;
        e.button.y = y + kScreenRect.y;
    }
    SDL_PushEvent(&e);
}

void DesktopSimulatorFrame::inject_pinch(float d_dist) {
    SDL_Event e{};
    e.type = SDL_MULTIGESTURE;
    e.mgesture.numFingers = 2;
    e.mgesture.dDist = d_dist;
    e.mgesture.x = 0.5F; // centre of the screen
    e.mgesture.y = 0.5F;
    SDL_PushEvent(&e);
}

void DesktopSimulatorFrame::inject_wheel(int x, int y, int wheel_y, int wheel_x) {
    inject_move(x, y);
    SDL_Event e{};
    e.type = SDL_MOUSEWHEEL;
    e.wheel.y = wheel_y;
    e.wheel.x = wheel_x;
    SDL_PushEvent(&e);
}

void DesktopSimulatorFrame::inject_move(int x, int y) {
    // Script points are screen pixels; the window may be scaled (offscreen test window).
    int wx = 0, wy = 0;
    SDL_RenderLogicalToWindow(renderer_, static_cast<float>(x + kScreenRect.x), static_cast<float>(y + kScreenRect.y), &wx, &wy);
    x = wx - kScreenRect.x;
    y = wy - kScreenRect.y;
    SDL_Event e{};
    e.type = SDL_MOUSEMOTION;
    e.motion.x = x + kScreenRect.x;
    e.motion.y = y + kScreenRect.y;
    SDL_PushEvent(&e);
}

void DesktopSimulatorFrame::track_vertical_swipe(int32_t x, int32_t y, bool pressed, bool released) {
    constexpr int32_t kStart = 32; // px of mostly vertical travel before it counts as a swipe
    constexpr int32_t kStep = 48;  // px per arrow key
    if (released || !pressed) {
        vswipe_tracking_ = false;
        vswipe_on_ = false;
        return;
    }
    if (!vswipe_tracking_) {
        // Starts in the content area only: the title and action bars keep their taps.
        vswipe_tracking_ = y >= view::kTitleBarHeight && y < view::kScreenHeight - view::kActionBarHeight &&
                           x >= ui::px(14); // the left edge is the back swipe
        vswipe_on_ = false;
        vswipe_x_ = x;
        vswipe_y_ = y;
        vswipe_sent_ = 0;
        return;
    }
    const int32_t dy = y - vswipe_y_;
    const int32_t dx = x - vswipe_x_;
    if (!vswipe_on_) {
        const bool vertical = std::abs(dy) >= kStart && std::abs(dy) >= 2 * std::abs(dx);
        const bool horizontal = std::abs(dx) >= kStart && std::abs(dx) >= 2 * std::abs(dy);
        if (!vertical && !horizontal) return;
        vswipe_horizontal_ = horizontal;
        if (lv_indev_get_scroll_obj(pointer_) || owns_drag(vswipe_x_, vswipe_y_)) { // LVGL / the widget handles it
            vswipe_tracking_ = false;
            return;
        }
        vswipe_on_ = true;
        // Cancel the touch press so the row under the finger is not clicked on release.
        lv_indev_reset(pointer_, nullptr);
        lv_indev_wait_release(pointer_);
    }
    const int32_t d = vswipe_horizontal_ ? dx : dy;
    const int want = (std::abs(d) - kStart) / kStep + 1;
    // Content follows the finger: finger up / left shows what is below / to the right.
    const uint32_t key = vswipe_horizontal_ ? (d < 0 ? LV_KEY_RIGHT : LV_KEY_LEFT) : (d < 0 ? LV_KEY_DOWN : LV_KEY_UP);
    for (; vswipe_sent_ < want; ++vswipe_sent_) {
        emit_physical_key(static_cast<int32_t>(key), true);
        emit_physical_key(static_cast<int32_t>(key), false);
    }
}

bool DesktopSimulatorFrame::wheel_scroll(int32_t wx, int32_t wy) {
    if (SDL_GetModState() & KMOD_SHIFT) { // Shift+wheel scrolls sideways
        wx = -wy;
        wy = 0;
    }
    if (wx == 0 && wy == 0) return true;
    lv_point_t p{pointer_x_, pointer_y_};
    lv_obj_t* obj = lv_indev_search_obj(lv_layer_top(), &p);
    if (!obj) obj = lv_indev_search_obj(lv_screen_active(), &p);
    constexpr int32_t kStep = 64; // px per wheel notch
    for (lv_obj_t* o = obj; o; o = lv_obj_get_parent(o)) {
        if (wy != 0 && lv_obj_has_flag(o, LV_OBJ_FLAG_USER_1)) {
            int32_t diff = -wy; // like LVGL's encoder: positive = down
            lv_obj_send_event(o, LV_EVENT_ROTARY, &diff);
            return true;
        }
        if (!lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE)) continue;
        if (!(lv_obj_get_scroll_dir(o) & (wy != 0 ? LV_DIR_VER : LV_DIR_HOR))) continue;
        // A few px of accidental overflow (cells 1 px too wide) is not a list to scroll.
        constexpr int32_t kMinRoom = ui::px(12);
        const bool room = wy > 0 ? lv_obj_get_scroll_top(o) > kMinRoom
                        : wy < 0 ? lv_obj_get_scroll_bottom(o) > kMinRoom
                        : wx > 0 ? lv_obj_get_scroll_right(o) > kMinRoom
                                 : lv_obj_get_scroll_left(o) > kMinRoom;
        if (!room) continue;
        lv_obj_scroll_by_bounded(o, -wx * kStep, wy * kStep, LV_ANIM_ON);
        return true;
    }
    // Nothing scrollable (canvas tables, fixed-window lists): one arrow key per notch.
    const uint32_t key = wy > 0 ? LV_KEY_UP : wy < 0 ? LV_KEY_DOWN : wx > 0 ? LV_KEY_RIGHT : LV_KEY_LEFT;
    for (int i = 0, n = std::abs(wy != 0 ? wy : wx); i < n; ++i) {
        emit_physical_key(static_cast<int32_t>(key), true);
        emit_physical_key(static_cast<int32_t>(key), false);
    }
    return true;
}

void DesktopSimulatorFrame::update_pointer(int32_t window_x, int32_t window_y, bool pressed) {
    float logical_x = 0.0F;
    float logical_y = 0.0F;
    SDL_RenderWindowToLogical(renderer_, window_x, window_y, &logical_x, &logical_y);
    pointer_x_ = std::clamp(static_cast<int32_t>(logical_x) - kScreenRect.x,
                            0,
                            view::kScreenWidth - 1);
    pointer_y_ = std::clamp(static_cast<int32_t>(logical_y) - kScreenRect.y,
                            0,
                            view::kScreenHeight - 1);
    if (pressed && !pointer_pressed_) {
        // A page change calls lv_indev_wait_release(); LVGL then drops presses until it reads a
        // released state. Feed one first, or the first touch on a page opened by key is lost.
        lv_indev_read(pointer_);
    }
    pointer_pressed_ = pressed;
    lv_indev_read(pointer_);
}

void DesktopSimulatorFrame::emit_physical_key(int32_t key, bool pressed) {
    if (keypad_) {
        keypad_->emit_key_state(static_cast<uint32_t>(key), pressed);
    }
}

void DesktopSimulatorFrame::render() {
    if (!renderer_) {
        return;
    }

    SDL_SetRenderDrawColor(renderer_, 0x20, 0x21, 0x24, 0xff);
    SDL_RenderClear(renderer_);
    if constexpr (kBezel) {
        auto* shell = dark_mode_ ? dark_texture_ : light_texture_;
        if (shell) SDL_RenderCopy(renderer_, shell, nullptr, nullptr);
        if (keypad_) keypad_->render(renderer_);
    }
    if (lvgl_texture_) SDL_RenderCopy(renderer_, lvgl_texture_, nullptr, &kScreenRect);
    SDL_RenderPresent(renderer_);
}

bool DesktopSimulatorFrame::inject_named_key(const std::string& name) {
    if (!inject_named_key_state(name, true)) return false;
    return inject_named_key_state(name, false);
}

bool DesktopSimulatorFrame::inject_named_key_state(const std::string& name, bool pressed) {
    if (!keypad_ || name.empty()) return false;

    auto lower = name;
    for (char& c : lower) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }

    auto emit = [&](uint32_t key) {
        keypad_->emit_key_state(key, pressed);
        return true;
    };

    if (lower == "up") return emit(LV_KEY_UP);
    if (lower == "down") return emit(LV_KEY_DOWN);
    if (lower == "left") return emit(LV_KEY_LEFT);
    if (lower == "right") return emit(LV_KEY_RIGHT);
    if (lower == "enter" || lower == "return" || lower == "ok") return emit(LV_KEY_ENTER);
    if (lower == "esc" || lower == "escape" || lower == "back") return emit(LV_KEY_ESC);
    if (lower == "backspace" || lower == "del" || lower == "delete") return emit(LV_KEY_BACKSPACE);
    if (lower == "tab") return emit(platform::kKeyTab);
    if (lower == "space" || lower == "spc") return emit(static_cast<uint32_t>(' '));
    if (lower == "home") return emit(static_cast<uint32_t>('8'));
    if (lower == "fn+h" || lower == "help") return emit(platform::kKeyHelp);
    if (lower == "fn+j" || lower == "printscreen" || lower == "screenshot") {
        return emit(platform::kKeyPrintScreen);
    }
    if (lower.rfind("fn+", 0) == 0 && lower.size() == 4) {
        const char base = lower[3];
        if (pressed) keypad_->set_host_fn(true);
        keypad_->host_key_event(base, pressed);
        if (!pressed) keypad_->set_host_fn(false);
        return true;
    }
    if (lower.size() == 1) {
        const char ch = lower[0];
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            keypad_->host_key_event(ch, pressed);
            return true;
        }
    }
    LOG_WARN("ui script: unknown key '{}'", name);
    return false;
}

bool DesktopSimulatorFrame::inject_char(char ch) {
    if (!keypad_) return false;
    if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
        keypad_->host_key_event(ch, true);
        keypad_->host_key_event(ch, false);
        return true;
    }
    if (ch >= 'A' && ch <= 'Z') {
        keypad_->set_host_shift(true);
        keypad_->host_key_event(static_cast<char>(ch - 'A' + 'a'), true);
        keypad_->host_key_event(static_cast<char>(ch - 'A' + 'a'), false);
        keypad_->set_host_shift(false);
        return true;
    }
    keypad_->emit_key(static_cast<uint32_t>(static_cast<unsigned char>(ch)));
    return true;
}

void DesktopSimulatorFrame::inject_text(const std::string& text) {
    for (char ch : text) {
        inject_char(ch);
    }
}

} // namespace app

#endif

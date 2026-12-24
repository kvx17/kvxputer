/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#if KVX_SDL_HOST

#include "lvgl.h"
#include "theme.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

struct SDL_Renderer;
struct SDL_Texture;
struct SDL_Window;
union SDL_Event;

namespace app {

class AssetManager;
class DesktopVirtualKeypad;

// SDL host window. Compact profile: the Cardputer bezel with the screen inset and a
// clickable virtual keypad (desktop simulator). Large profile: a bare window the
// size of the UI (fullscreen on SDL devices such as the HackberryPi CM5); the host
// keyboard still feeds the same Cardputer key router through the virtual keypad.
class DesktopSimulatorFrame {
public:
    static constexpr bool kBezel  = !ui::kLarge;
    static constexpr int kWidth   = kBezel ? 630 : view::kScreenWidth;
    static constexpr int kHeight  = kBezel ? 405 : view::kScreenHeight;
    static constexpr int kScreenX = kBezel ? 155 : 0;
    static constexpr int kScreenY = kBezel ? 21 : 0;

    explicit DesktopSimulatorFrame(const AssetManager& assets);
    ~DesktopSimulatorFrame();

    DesktopSimulatorFrame(const DesktopSimulatorFrame&) = delete;
    DesktopSimulatorFrame& operator=(const DesktopSimulatorFrame&) = delete;

    lv_display_t* display() const;
    bool process_events();

    // Boot intro: while the gate is open every key, click, tap or wheel only asks to
    // skip the intro and never reaches the UI. Releases of keys and buttons that were
    // pressed during the intro are dropped after it ends, so the input that skipped it
    // cannot activate whatever sits under the pointer on the menu that follows.
    void begin_input_gate();
    void end_input_gate();
    bool input_gate_triggered() const { return gate_triggered_; }
    // The intro gate or its short grace period after the intro is active.
    bool gate_engaged() const;
    void bind_dark_mode(lv_subject_t* dark_mode_subject);

    // Deterministic desktop automation (KVX_UI_SCRIPT). Returns false if keypad missing.
    bool inject_named_key(const std::string& name);
    bool inject_named_key_state(const std::string& name, bool pressed);
    bool inject_char(char ch);
    void inject_text(const std::string& text);
    // UI script: a left-button drag in screen pixels, queued as SDL mouse events.
    // One left-button pointer event: kind is "down", "up" or "move" (button held).
    void inject_pointer(const std::string& kind, int x, int y);
    void inject_move(int x, int y); // pointer moves with no button down (hover)
    void inject_pinch(float d_dist);  // two-finger pinch step (+ spread, - pinch)
    void inject_wheel(int x, int y, int wheel_y, int wheel_x); // pointer moves to x,y first

private:
    static void flush_cb(lv_display_t* display, const lv_area_t* area, uint8_t* px_map);
    static void pointer_read_cb(lv_indev_t* indev, lv_indev_data_t* data);
    static void encoder_read_cb(lv_indev_t* indev, lv_indev_data_t* data);
    static void theme_observer(lv_observer_t* observer, lv_subject_t* subject);

    bool initialize_sdl();
    bool initialize_display();
    bool load_shell_textures(const AssetManager& assets);
    SDL_Texture* load_png_texture(const char* path);
    void handle_event(const SDL_Event& event, bool& running);
    bool gate_filter(const SDL_Event& event);
    bool merge_trackpad_select(const SDL_Event& event, bool& running);
    void update_pointer(int32_t window_x, int32_t window_y, bool pressed);
    void track_edge_swipe(int32_t x, int32_t y, bool pressed);
    // Vertical swipe in the content area: arrow keys (swipe up = Down), unless LVGL is
    // already scrolling a list under the finger.
    void track_vertical_swipe(int32_t x, int32_t y, bool pressed, bool released);
    // Large UI mouse wheel: scroll the LVGL list under the pointer, hand it to a widget that owns
    // its drags (LV_EVENT_ROTARY), else arrow keys (Shift / tilt wheel = Left/Right).
    bool wheel_scroll(int32_t wx, int32_t wy);
    void emit_physical_key(int32_t sdl_key, bool pressed);
    void render();
    void set_dark_mode(bool dark_mode);

    SDL_Window* window_{nullptr};
    SDL_Renderer* renderer_{nullptr};
    SDL_Texture* light_texture_{nullptr};
    SDL_Texture* dark_texture_{nullptr};
    SDL_Texture* lvgl_texture_{nullptr};
    lv_display_t* display_{nullptr};
    lv_indev_t* pointer_{nullptr};
    lv_indev_t* encoder_{nullptr};
    lv_observer_t* theme_observer_{nullptr};
    std::unique_ptr<DesktopVirtualKeypad> keypad_;
    std::vector<uint32_t> framebuffer_;
    int32_t pointer_x_{0};
    int32_t pointer_y_{0};
    int16_t encoder_diff_{0};
    bool pointer_pressed_{false};
    bool encoder_pressed_{false};
    bool vswipe_tracking_{false};
    bool vswipe_on_{false};
    float pinch_acc_ = 0.0F;
    int32_t vswipe_x_{0};
    int32_t vswipe_y_{0};
    int vswipe_sent_{0};
    bool vswipe_horizontal_{false}; // sideways swipe: Left/Right keys (wardrive columns, …)
    bool swipe_active_{false};
    int32_t swipe_x_{0};
    int32_t swipe_y_{0};
    uint32_t swipe_ticks_{0};
    bool dark_mode_{false};
    bool initialized_{false};
    // SDL TEXTINPUT echo to suppress after KEYDOWN already emitted the glyph.
    // -1 = none; otherwise the ASCII code that the next TEXTINPUT may repeat.
    int swallow_text_char_{-1};
    bool gate_active_{false};
    bool gate_triggered_{false};
    uint32_t gate_grace_until_{0};            // SDL ticks: presses right after the intro are swallowed too
    uint32_t gate_buttons_{0};                // mouse buttons pressed during the intro, still held
    std::unordered_set<int32_t> gate_keys_;   // keys pressed during the intro, still held
    static constexpr uint32_t kSelectMergeMs = 40;
    std::vector<SDL_Event> held_clicks_;      // left-button events waiting to see if Enter follows
};

} // namespace app

#endif

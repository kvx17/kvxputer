#pragma once

#include "lvgl.h"

#include <cstdint>
#include <string>
#include <vector>

namespace app {
class AssetManager;
}

namespace view {

// Large-profile (720x720) intro: two parallax layers of anti-aliased glyph rain,
// then the KVXPUTER wordmark decrypting letter by letter on a dark panel.
// Same contract as MatrixRain: mount, step() every loop, finished() after kDurationMs.
class MatrixRainHd {
public:
    static constexpr uint32_t kDurationMs = 5000;
    static constexpr uint32_t kFrameMs = 33;

    MatrixRainHd() = default;
    ~MatrixRainHd();

    MatrixRainHd(const MatrixRainHd&) = delete;
    MatrixRainHd& operator=(const MatrixRainHd&) = delete;

    bool mount(lv_obj_t* parent, app::AssetManager* assets);
    void step();
    bool finished() const;
    void shutdown();

private:
    struct Atlas {
        int cell_w = 0;
        int cell_h = 0;
        int count = 0;
        std::vector<uint8_t> alpha; // count cells of cell_w * cell_h coverage
    };
    struct Column {
        float head = 0.f;  // head position in pixels
        float speed = 0.f; // pixels per frame
        int length = 0;    // trail length in cells
        std::vector<uint8_t> glyphs;
    };
    struct Layer {
        Atlas atlas;
        std::vector<Column> columns;
        int rows = 0;
        uint8_t r = 0, g = 0, b = 0; // tail colour at full brightness
        float gain = 1.f;
    };

    bool build_atlas(Atlas& atlas, const lv_font_t* font);
    void init_layer(Layer& layer, float speed_min, float speed_max);
    void reset_column(Layer& layer, Column& col, bool anywhere);
    void advance(Layer& layer);
    void draw_layer(const Layer& layer);
    void draw_cell(const Atlas& atlas, int glyph, int x, int y, uint8_t r, uint8_t g, uint8_t b, float a);
    void build_overlay(lv_obj_t* parent, app::AssetManager* assets);
    void update_overlay(uint32_t elapsed);
    uint32_t rnd();
    float frnd() { return static_cast<float>(rnd() & 0xFFFFFF) / static_cast<float>(0x1000000); }

    lv_obj_t* canvas_ = nullptr;
    lv_draw_buf_t* draw_ = nullptr;
    uint32_t* px_ = nullptr;
    int stride_px_ = 0;
    Layer far_;
    Layer near_;
    uint32_t rng_ = 0xC0FFEEU;
    uint32_t started_ = 0;
    uint32_t last_step_ = 0;

    // Overlay (LVGL objects above the canvas).
    lv_obj_t* panel_ = nullptr;
    std::vector<lv_obj_t*> letters_;
    lv_obj_t* subtitle_ = nullptr;
    lv_obj_t* hint_ = nullptr;
    lv_obj_t* progress_ = nullptr;
    std::string glyph_set_;
};

} // namespace view

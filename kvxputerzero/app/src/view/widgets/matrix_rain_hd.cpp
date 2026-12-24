#include "matrix_rain_hd.h"

#include "asset_manager.h"
#include "device_traits.h"
#include "theme.h"

#include "src/misc/cache/instance/lv_image_cache.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace view {
namespace {

// Rain glyphs: digits, Latin capitals and a few Greek letters and symbols, all in
// the bundled DejaVu Sans Mono so every cell has the same advance.
constexpr const char* kGlyphs[] = {
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "A", "C", "E", "F", "H", "K", "L", "M", "N",
    "P", "R", "T", "U", "V", "X", "Z", "=", "+", "*", "<", ">", ":", "|", "\xCE\x94", "\xCE\xA3",
    "\xCE\x9B", "\xCE\x9E", "\xCE\xA0", "\xCE\xA6", "\xCE\xA8", "\xCE\xA9",
};
constexpr int kGlyphCount = static_cast<int>(sizeof(kGlyphs) / sizeof(kGlyphs[0]));
constexpr const char* kWord = "KVXPUTER";
constexpr int kWordLen = 8;
constexpr const char* kScramble = "ABCDEFHKLMNPRTUVXYZ0123456789";

// Timeline (ms from mount).
constexpr uint32_t kPanelIn = 700;
constexpr uint32_t kPanelFade = 400;
constexpr uint32_t kLetterStart = 1100;
constexpr uint32_t kLetterStep = 140;
constexpr uint32_t kSubtitleIn = 2500;

uint32_t xrgb(uint8_t r, uint8_t g, uint8_t b) {
    return 0xFF000000u | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | b;
}

lv_opa_t ramp(uint32_t t, uint32_t start, uint32_t span) {
    if (t <= start) return LV_OPA_TRANSP;
    if (t >= start + span) return LV_OPA_COVER;
    return static_cast<lv_opa_t>((t - start) * 255u / span);
}

} // namespace

MatrixRainHd::~MatrixRainHd() {
    shutdown();
}

bool MatrixRainHd::mount(lv_obj_t* parent, app::AssetManager* assets) {
    shutdown();
    if (!parent || !assets) return false;

    const lv_font_t* near_font = assets->load_font("DejaVuSansMono.ttf", 13);
    const lv_font_t* far_font = assets->load_font("DejaVuSansMono.ttf", 8);
    if (!near_font || !far_font) return false;

    draw_ = lv_draw_buf_create(view::kScreenWidth, view::kScreenHeight, LV_COLOR_FORMAT_XRGB8888, 0);
    if (!draw_ || !draw_->data) {
        shutdown();
        return false;
    }
    px_ = reinterpret_cast<uint32_t*>(draw_->data);
    stride_px_ = static_cast<int>(draw_->header.stride / 4);

    canvas_ = lv_canvas_create(parent);
    if (!canvas_) {
        shutdown();
        return false;
    }
    lv_canvas_set_draw_buf(canvas_, draw_);
    lv_obj_set_pos(canvas_, 0, 0);
    lv_obj_remove_flag(canvas_, LV_OBJ_FLAG_SCROLLABLE);

    if (!build_atlas(near_.atlas, near_font) || !build_atlas(far_.atlas, far_font)) {
        shutdown();
        return false;
    }

    rng_ ^= lv_tick_get() * 1664525u + 1013904223u;
    if (rng_ == 0) rng_ = 0xA5A5F00Du;

    far_.r = 0, far_.g = 150, far_.b = 40, far_.gain = 0.55f;
    near_.r = 30, near_.g = 255, near_.b = 70, near_.gain = 1.f;
    init_layer(far_, 1.2f, 2.6f);
    init_layer(near_, 2.4f, 5.0f);

    build_overlay(parent, assets);
    started_ = lv_tick_get();
    last_step_ = started_;
    step();
    return true;
}

void MatrixRainHd::shutdown() {
    for (lv_obj_t** obj : {&panel_, &hint_, &progress_, &canvas_}) {
        if (*obj && lv_obj_is_valid(*obj)) lv_obj_delete(*obj);
        *obj = nullptr;
    }
    letters_.clear(); // children of panel_
    subtitle_ = nullptr;
    if (draw_) {
        lv_draw_buf_destroy(draw_);
        draw_ = nullptr;
    }
    px_ = nullptr;
}

bool MatrixRainHd::build_atlas(Atlas& atlas, const lv_font_t* font) {
    atlas.cell_h = lv_font_get_line_height(font);
    atlas.cell_w = static_cast<int>(lv_font_get_glyph_width(font, 'M', 0)) + 4;
    atlas.count = kGlyphCount;
    if (atlas.cell_w <= 0 || atlas.cell_h <= 0) return false;

    lv_draw_buf_t* buf = lv_draw_buf_create(atlas.cell_w, atlas.cell_h, LV_COLOR_FORMAT_ARGB8888, 0);
    if (!buf) return false;
    lv_obj_t* scratch = lv_canvas_create(lv_layer_sys());
    lv_obj_add_flag(scratch, LV_OBJ_FLAG_HIDDEN);
    lv_canvas_set_draw_buf(scratch, buf);

    const size_t cell = static_cast<size_t>(atlas.cell_w) * static_cast<size_t>(atlas.cell_h);
    atlas.alpha.assign(cell * static_cast<size_t>(atlas.count), 0);
    for (int i = 0; i < atlas.count; ++i) {
        lv_canvas_fill_bg(scratch, lv_color_black(), LV_OPA_TRANSP);
        lv_layer_t layer;
        lv_canvas_init_layer(scratch, &layer);
        lv_draw_label_dsc_t dsc;
        lv_draw_label_dsc_init(&dsc);
        dsc.font = font;
        dsc.color = lv_color_white();
        dsc.text = kGlyphs[i];
        dsc.align = LV_TEXT_ALIGN_CENTER;
        lv_area_t area{0, 0, atlas.cell_w - 1, atlas.cell_h - 1};
        lv_draw_label(&layer, &dsc, &area);
        lv_canvas_finish_layer(scratch, &layer);

        const uint32_t stride = buf->header.stride;
        for (int y = 0; y < atlas.cell_h; ++y) {
            const uint8_t* row = buf->data + static_cast<size_t>(y) * stride;
            for (int x = 0; x < atlas.cell_w; ++x) {
                atlas.alpha[cell * static_cast<size_t>(i) + static_cast<size_t>(y * atlas.cell_w + x)] =
                    row[x * 4 + 3];
            }
        }
    }
    lv_obj_delete(scratch);
    lv_draw_buf_destroy(buf);
    return true;
}

void MatrixRainHd::init_layer(Layer& layer, float speed_min, float speed_max) {
    const int cols = view::kScreenWidth / layer.atlas.cell_w;
    layer.rows = view::kScreenHeight / layer.atlas.cell_h + 1;
    layer.columns.assign(static_cast<size_t>(cols), {});
    for (auto& col : layer.columns) {
        col.speed = speed_min + (speed_max - speed_min) * frnd();
        col.glyphs.resize(static_cast<size_t>(layer.rows));
        reset_column(layer, col, true);
    }
}

void MatrixRainHd::reset_column(Layer& layer, Column& col, bool anywhere) {
    col.length = 8 + static_cast<int>(rnd() % 16u);
    const float h = static_cast<float>(layer.atlas.cell_h);
    col.head = anywhere ? frnd() * static_cast<float>(view::kScreenHeight + col.length * layer.atlas.cell_h)
                        : -h * static_cast<float>(1 + rnd() % 12u);
    for (auto& g : col.glyphs) g = static_cast<uint8_t>(rnd() % static_cast<uint32_t>(kGlyphCount));
}

void MatrixRainHd::advance(Layer& layer) {
    const float h = static_cast<float>(layer.atlas.cell_h);
    for (auto& col : layer.columns) {
        col.head += col.speed;
        if ((rnd() % 5u) == 0) {
            col.glyphs[rnd() % col.glyphs.size()] = static_cast<uint8_t>(rnd() % static_cast<uint32_t>(kGlyphCount));
        }
        if (col.head - h * static_cast<float>(col.length) > static_cast<float>(view::kScreenHeight)) {
            reset_column(layer, col, false);
        }
    }
}

void MatrixRainHd::draw_cell(const Atlas& atlas, int glyph, int x, int y, uint8_t r, uint8_t g, uint8_t b,
                             float a) {
    const size_t cell = static_cast<size_t>(atlas.cell_w) * static_cast<size_t>(atlas.cell_h);
    const uint8_t* mask = atlas.alpha.data() + cell * static_cast<size_t>(glyph);
    const int x0 = std::max(0, x), x1 = std::min(view::kScreenWidth, x + atlas.cell_w);
    const int y0 = std::max(0, y), y1 = std::min(view::kScreenHeight, y + atlas.cell_h);
    const int ai = static_cast<int>(a * 256.f);
    for (int py = y0; py < y1; ++py) {
        uint32_t* dst = px_ + py * stride_px_;
        const uint8_t* m = mask + (py - y) * atlas.cell_w;
        for (int px = x0; px < x1; ++px) {
            const int cov = m[px - x] * ai >> 8;
            if (cov == 0) continue;
            const uint32_t d = dst[px];
            // Lighten blend: overlapping layers glow instead of covering each other.
            const uint32_t nr = std::max<uint32_t>((d >> 16) & 0xFF, static_cast<uint32_t>(r * cov >> 8));
            const uint32_t ng = std::max<uint32_t>((d >> 8) & 0xFF, static_cast<uint32_t>(g * cov >> 8));
            const uint32_t nb = std::max<uint32_t>(d & 0xFF, static_cast<uint32_t>(b * cov >> 8));
            dst[px] = 0xFF000000u | (nr << 16) | (ng << 8) | nb;
        }
    }
}

void MatrixRainHd::draw_layer(const Layer& layer) {
    const int w = layer.atlas.cell_w, h = layer.atlas.cell_h;
    for (size_t c = 0; c < layer.columns.size(); ++c) {
        const Column& col = layer.columns[c];
        const int x = static_cast<int>(c) * w;
        // Glyphs sit on a fixed grid; brightness follows the head smoothly down the column.
        const int head_row = static_cast<int>(std::floor(col.head / static_cast<float>(h)));
        for (int k = 0; k <= col.length; ++k) {
            const int row = head_row - k;
            if (row < 0 || row >= layer.rows) continue;
            const float behind = (col.head - static_cast<float>(row * h)) / static_cast<float>(h);
            if (behind < 0.f || behind > static_cast<float>(col.length)) continue;
            const float f = 1.f - behind / static_cast<float>(col.length);
            const int glyph = col.glyphs[static_cast<size_t>(row)];
            if (behind < 1.f) {
                draw_cell(layer.atlas, glyph, x, row * h, 210, 255, 215, layer.gain); // leading glyph
            } else {
                draw_cell(layer.atlas, glyph, x, row * h, layer.r, layer.g, layer.b, layer.gain * f * f);
            }
        }
    }
}

void MatrixRainHd::build_overlay(lv_obj_t* parent, app::AssetManager* assets) {
    const lv_font_t* word_font = assets->load_standard_font(36);
    const lv_font_t* sub_font = assets->load_standard_font(11, app::StandardFontWeight::Regular);
    const lv_font_t* hint_font = assets->load_standard_font(9, app::StandardFontWeight::Regular);
    const lv_color_t accent = lv_color_hex(0x5AFF30);

    lv_point_t slot{};
    lv_text_get_size(&slot, "M", word_font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const int slot_w = slot.x + ui::px(2);
    const int panel_w = slot_w * kWordLen + ui::px(28);

    panel_ = lv_obj_create(parent);
    lv_obj_remove_style_all(panel_);
    lv_obj_set_size(panel_, panel_w, LV_SIZE_CONTENT);
    lv_obj_align(panel_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(panel_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(panel_, LV_OPA_90, 0);
    lv_obj_set_style_radius(panel_, ui::px(6), 0);
    lv_obj_set_style_border_color(panel_, accent, 0);
    lv_obj_set_style_border_width(panel_, ui::px(1), 0);
    lv_obj_set_style_border_opa(panel_, LV_OPA_60, 0);
    lv_obj_set_style_pad_ver(panel_, ui::px(8), 0);
    lv_obj_set_style_pad_hor(panel_, ui::px(14), 0);
    lv_obj_set_flex_flow(panel_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(panel_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(panel_, ui::px(2), 0);
    lv_obj_remove_flag(panel_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_opa(panel_, LV_OPA_TRANSP, 0);

    auto* word = lv_obj_create(panel_);
    lv_obj_remove_style_all(word);
    lv_obj_set_size(word, slot_w * kWordLen, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(word, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(word, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < kWordLen; ++i) {
        auto* l = lv_label_create(word);
        lv_obj_set_width(l, slot_w);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(l, word_font, 0);
        lv_obj_set_style_text_color(l, accent, 0);
        lv_label_set_text(l, " ");
        letters_.push_back(l);
    }

    subtitle_ = lv_label_create(panel_);
    lv_obj_set_style_text_font(subtitle_, sub_font, 0);
    lv_obj_set_style_text_color(subtitle_, lv_color_hex(0xB8FFB0), 0);
    lv_obj_set_style_text_letter_space(subtitle_, ui::px(2), 0);
    const std::string sub = std::string("pocket toolkit \xC2\xB7 ") + platform::kDevice.name;
    lv_label_set_text(subtitle_, sub.c_str());
    lv_obj_set_style_opa(subtitle_, LV_OPA_TRANSP, 0);

    hint_ = lv_label_create(parent);
    lv_obj_set_style_text_font(hint_, hint_font, 0);
    lv_obj_set_style_text_color(hint_, lv_color_hex(0x4C9A4C), 0);
    lv_label_set_text(hint_, "press any key or tap to skip"); // i18n-ignore: boot
    lv_obj_set_style_bg_color(hint_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(hint_, LV_OPA_80, 0);
    lv_obj_set_style_pad_hor(hint_, ui::px(6), 0);
    lv_obj_set_style_pad_ver(hint_, ui::px(2), 0);
    lv_obj_set_style_radius(hint_, ui::px(4), 0);
    lv_obj_align(hint_, LV_ALIGN_BOTTOM_MID, 0, -ui::px(12));

    progress_ = lv_obj_create(parent);
    lv_obj_remove_style_all(progress_);
    lv_obj_set_style_bg_color(progress_, accent, 0);
    lv_obj_set_style_bg_opa(progress_, LV_OPA_70, 0);
    lv_obj_set_size(progress_, 0, ui::px(2));
    lv_obj_align(progress_, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

void MatrixRainHd::update_overlay(uint32_t elapsed) {
    if (panel_) lv_obj_set_style_opa(panel_, ramp(elapsed, kPanelIn, kPanelFade), 0);
    for (int i = 0; i < static_cast<int>(letters_.size()); ++i) {
        const uint32_t settle = kLetterStart + static_cast<uint32_t>(i) * kLetterStep;
        char text[2] = {kWord[i], 0};
        if (elapsed < settle) text[0] = kScramble[rnd() % std::strlen(kScramble)];
        lv_label_set_text(letters_[static_cast<size_t>(i)], text);
    }
    if (subtitle_) lv_obj_set_style_opa(subtitle_, ramp(elapsed, kSubtitleIn, 500), 0);
    if (progress_) {
        const uint32_t t = std::min(elapsed, kDurationMs);
        lv_obj_set_width(progress_, static_cast<int32_t>(view::kScreenWidth * t / kDurationMs));
    }
}

void MatrixRainHd::step() {
    if (!draw_) return;
    const uint32_t dt = lv_tick_elaps(last_step_);
    if (dt < kFrameMs && dt != 0) return;
    int frames = static_cast<int>(dt / kFrameMs);
    if (frames < 1) frames = 1;
    if (frames > 3) frames = 3;
    last_step_ = lv_tick_get();
    for (int i = 0; i < frames; ++i) {
        advance(far_);
        advance(near_);
    }

    for (int y = 0; y < view::kScreenHeight; ++y) {
        uint32_t* row = px_ + y * stride_px_;
        std::fill(row, row + view::kScreenWidth, xrgb(0, 4, 0));
    }
    draw_layer(far_);
    draw_layer(near_);
    lv_image_cache_drop(draw_);
    if (canvas_) lv_obj_invalidate(canvas_);
    update_overlay(lv_tick_elaps(started_));
}

bool MatrixRainHd::finished() const {
    return !draw_ || lv_tick_elaps(started_) >= kDurationMs;
}

uint32_t MatrixRainHd::rnd() {
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return rng_;
}

} // namespace view

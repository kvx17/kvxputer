#include "map_screen.h"
#include "device_traits.h"
#include "gps_source_menu.h"
#include "gps_fix.h"

#include "asset_manager.h"
#include "device_status.h"
#include "i18n.h"
#include "kvx_style.h"
#include "map_catalog.h"
#include "map_discovery_layer.h"
#include "map_gateway.h"
#include "map_layer.h"
#include "map_limits.h"
#include "map_pmtiles.h"
#include "map_search.h"
#include "map_wardrive_layer.h"
#include "menu_icons.h"
#include "theme.h"
#include "tool_registry.h"
#include "ui_const.h"
#include "user_paths.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>

namespace screen {
namespace {
// Cardputer-only digit shortcuts (5/7 zoom, 6 follow…). The HackberryPi keyboard has real keys,
// so there digits stay digits, also while typing. F/X/Z/C arrows: ui::cp_arrow.
constexpr bool cp_digit(uint32_t key, char digit) { return !ui::kLarge && key == static_cast<uint32_t>(digit); }

namespace fs = std::filesystem;
constexpr int kTile = 256;

uint16_t pack565(uint8_t r, uint8_t g, uint8_t b) { return tools::map_rgb565(r, g, b); }

void put_px(uint8_t* data, int stride, int w, int h, int x, int y, uint16_t c) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    reinterpret_cast<uint16_t*>(data + y * stride)[x] = c;
}

void line(uint8_t* data, int stride, int w, int h, int x0, int y0, int x1, int y1, uint16_t c) {
    int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        put_px(data, stride, w, h, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void disc(uint8_t* data, int stride, int w, int h, int cx, int cy, int r, uint16_t c) {
    for (int y = -r; y <= r; ++y)
        for (int x = -r; x <= r; ++x)
            if (x * x + y * y <= r * r) put_px(data, stride, w, h, cx + x, cy + y, c);
}

void ring(uint8_t* data, int stride, int w, int h, int cx, int cy, int r, uint16_t c) {
    constexpr float kPi = 3.14159265f;
    for (int a = 0; a < 360; a += 3)
        put_px(data, stride, w, h, cx + static_cast<int>(r * std::cos(a * kPi / 180.f)),
               cy + static_cast<int>(r * std::sin(a * kPi / 180.f)), c);
}

void fill_rect(uint8_t* data, int stride, int w, int h, int x0, int y0, int x1, int y1, uint16_t c) {
    if (x0 > x1) std::swap(x0, x1);
    if (y0 > y1) std::swap(y0, y1);
    x0 = std::max(0, x0);
    y0 = std::max(0, y0);
    x1 = std::min(w - 1, x1);
    y1 = std::min(h - 1, y1);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) put_px(data, stride, w, h, x, y, c);
}

// 5×7 glyphs for scale bar + map labels (digits, A–Z, a–z, basic punct).
constexpr uint8_t kGlyph5x7[][7] = {
    // 0-9
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
    {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}, {0x0E, 0x11, 0x01, 0x06, 0x01, 0x11, 0x0E},
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
    // . ' - , (10-13)
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}, {0x0C, 0x0C, 0x04, 0x08, 0x00, 0x00, 0x00},
    {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08},
    // A-Z (14-39)
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E},
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}, {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C},
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10},
    {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}, {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},
    {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, {0x01, 0x01, 0x01, 0x01, 0x11, 0x11, 0x0E},
    {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}, {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F},
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11},
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},
    {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}, {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},
    {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}, {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04},
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}, {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11},
    {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F},
    // a-z (40-65) — compact lowercase
    {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F}, {0x10, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x1E},
    {0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E}, {0x01, 0x01, 0x0F, 0x11, 0x11, 0x11, 0x0F},
    {0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E}, {0x06, 0x08, 0x08, 0x1C, 0x08, 0x08, 0x08},
    {0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x0E}, {0x10, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x11},
    {0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E}, {0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C},
    {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}, {0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E},
    {0x00, 0x00, 0x1A, 0x15, 0x15, 0x15, 0x15}, {0x00, 0x00, 0x1E, 0x11, 0x11, 0x11, 0x11},
    {0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E}, {0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10},
    {0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x01}, {0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10},
    {0x00, 0x00, 0x0F, 0x10, 0x0E, 0x01, 0x1E}, {0x08, 0x08, 0x1C, 0x08, 0x08, 0x08, 0x06},
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x11, 0x0F}, {0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04},
    {0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A}, {0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11},
    {0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E}, {0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F},
};

int scale_glyph_index(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch == '.') return 10;
    if (ch == '\'' || ch == '`') return 11;
    if (ch == '-') return 12;
    if (ch == ',') return 13;
    if (ch >= 'A' && ch <= 'Z') return 14 + (ch - 'A');
    if (ch >= 'a' && ch <= 'z') return 40 + (ch - 'a');
    // Legacy scale-bar aliases still map.
    if (ch == 'k' || ch == 'K') return ch == 'k' ? 40 + ('k' - 'a') : 14 + ('K' - 'A');
    if (ch == 'm' || ch == 'M') return ch == 'm' ? 40 + ('m' - 'a') : 14 + ('M' - 'A');
    if (ch == 'f' || ch == 'F') return ch == 'f' ? 40 + ('f' - 'a') : 14 + ('F' - 'A');
    if (ch == 't' || ch == 'T') return ch == 't' ? 40 + ('t' - 'a') : 14 + ('T' - 'A');
    if (ch == 'i' || ch == 'I') return ch == 'i' ? 40 + ('i' - 'a') : 14 + ('I' - 'A');
    return -1;
}

void draw_scale_char(uint8_t* data, int stride, int w, int h, int x, int y, char ch, uint16_t c,
                     int scale) {
    const int gi = scale_glyph_index(ch);
    if (gi < 0) return;
    for (int row = 0; row < 7; ++row) {
        const uint8_t bits = kGlyph5x7[gi][row];
        for (int col = 0; col < 5; ++col) {
            if ((bits & (1 << (4 - col))) == 0) continue;
            for (int dy = 0; dy < scale; ++dy)
                for (int dx = 0; dx < scale; ++dx)
                    put_px(data, stride, w, h, x + col * scale + dx, y + row * scale + dy, c);
        }
    }
}

int scale_text_width(const char* s, int scale) {
    if (!s) return 0;
    int cx = 0;
    for (const char* p = s; *p; ++p) {
        if (*p == ' ') {
            cx += 3 * scale;
            continue;
        }
        cx += 6 * scale; // 5px glyph + 1px gap, scaled
    }
    return cx;
}

void draw_scale_text(uint8_t* data, int stride, int w, int h, int x, int y, const char* s, uint16_t c,
                     int scale) {
    if (!s) return;
    int cx = x;
    for (const char* p = s; *p; ++p) {
        if (*p == ' ') {
            cx += 3 * scale;
            continue;
        }
        draw_scale_char(data, stride, w, h, cx, y, *p, c, scale);
        cx += 6 * scale;
    }
}

bool utf8_next_cp(const std::string& s, size_t& i, uint32_t& cp) {
    if (i >= s.size()) return false;
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
        cp = c;
        ++i;
        return true;
    }
    if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
        cp = (c & 0x1Fu) << 6 | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
        i += 2;
        return true;
    }
    if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
        cp = (c & 0x0Fu) << 12 | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6 |
             (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
        i += 3;
        return true;
    }
    if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
        cp = (c & 0x07u) << 18 | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12 |
             (static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6 |
             (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
        i += 4;
        return true;
    }
    ++i;
    return false;
}

void blend_rgb565(uint8_t* data, int stride, int w, int h, int x, int y, uint16_t ink, uint8_t a) {
    if (a == 0 || x < 0 || y < 0 || x >= w || y >= h) return;
    auto* row = reinterpret_cast<uint16_t*>(data + y * stride);
    if (a >= 250) {
        row[x] = ink;
        return;
    }
    const uint16_t dst = row[x];
    const int dr = (dst >> 11) & 0x1F;
    const int dg = (dst >> 5) & 0x3F;
    const int db = dst & 0x1F;
    const int sr = (ink >> 11) & 0x1F;
    const int sg = (ink >> 5) & 0x3F;
    const int sb = ink & 0x1F;
    const int inv = 255 - a;
    const int rr = (sr * a + dr * inv) / 255;
    const int gg = (sg * a + dg * inv) / 255;
    const int bb = (sb * a + db * inv) / 255;
    row[x] = static_cast<uint16_t>((rr << 11) | (gg << 5) | bb);
}

// Measure / draw UTF-8 with an LVGL FreeType font (Noto Sans) so Slovak/Latin
// diacritics render on the map canvas instead of the ASCII-only 5×7 glyphs.
std::string utf8_encode(uint32_t cp) {
    char buf[5] = {};
    if (cp < 0x80) {
        buf[0] = static_cast<char>(cp);
    } else if (cp < 0x800) {
        buf[0] = static_cast<char>(0xC0 | (cp >> 6));
        buf[1] = static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        buf[0] = static_cast<char>(0xE0 | (cp >> 12));
        buf[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        buf[2] = static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        buf[0] = static_cast<char>(0xF0 | (cp >> 18));
        buf[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        buf[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        buf[3] = static_cast<char>(0x80 | (cp & 0x3F));
    }
    return buf;
}

int utf8_text_width(const lv_font_t* font, const std::string& s) {
    if (!font || s.empty()) return 0;
    int w = 0;
    size_t i = 0;
    uint32_t cp = 0;
    while (utf8_next_cp(s, i, cp)) {
        if (cp == ' ') {
            w += std::max<int>(3, font->line_height / 3);
            continue;
        }
        size_t j = i;
        uint32_t next = 0;
        const bool has_next = utf8_next_cp(s, j, next);
        lv_font_glyph_dsc_t g{};
        if (!lv_font_get_glyph_dsc(font, &g, cp, has_next ? next : 0)) {
            w += std::max<int>(4, font->line_height / 3);
            continue;
        }
        w += static_cast<int>(g.adv_w);
    }
    return w;
}

std::string utf8_ellipsis(const lv_font_t* font, const std::string& s, int max_w) {
    if (!font || utf8_text_width(font, s) <= max_w) return s;
    const std::string dots = "..";
    const int dots_w = utf8_text_width(font, dots);
    std::string out;
    size_t i = 0;
    uint32_t cp = 0;
    while (utf8_next_cp(s, i, cp)) {
        const size_t prev_len = out.size();
        out += utf8_encode(cp);
        if (utf8_text_width(font, out) + dots_w > max_w) {
            out.resize(prev_len);
            break;
        }
    }
    out += dots;
    return out;
}

void draw_utf8_text(uint8_t* data, int stride, int w, int h, int x, int y, const std::string& s,
                    const lv_font_t* font, uint16_t ink) {
    if (!font || s.empty() || !data) return;
    const int baseline = static_cast<int>(font->line_height - font->base_line);
    int pen_x = x;
    size_t i = 0;
    uint32_t cp = 0;
    while (utf8_next_cp(s, i, cp)) {
        size_t j = i;
        uint32_t next = 0;
        const bool has_next = utf8_next_cp(s, j, next);
        if (cp == ' ') {
            pen_x += std::max<int>(3, font->line_height / 3);
            continue;
        }
        lv_font_glyph_dsc_t g{};
        if (!lv_font_get_glyph_dsc(font, &g, cp, has_next ? next : 0)) {
            pen_x += std::max<int>(4, font->line_height / 3);
            continue;
        }
        const lv_draw_buf_t* gb =
            static_cast<const lv_draw_buf_t*>(lv_font_get_glyph_bitmap(&g, nullptr));
        if (gb && gb->data && g.box_w > 0 && g.box_h > 0) {
            const int gx = pen_x + g.ofs_x;
            const int gy = y + baseline - g.box_h - g.ofs_y;
            const uint8_t* src = static_cast<const uint8_t*>(gb->data);
            const int src_stride = static_cast<int>(gb->header.stride);
            for (int row = 0; row < g.box_h; ++row) {
                const uint8_t* line = src + row * src_stride;
                for (int col = 0; col < g.box_w; ++col) {
                    const uint8_t a = line[col];
                    if (a) blend_rgb565(data, stride, w, h, gx + col, gy + row, ink, a);
                }
            }
        }
        lv_font_glyph_release_draw_data(&g);
        pen_x += static_cast<int>(g.adv_w);
    }
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string read_cfg(const std::string& name) {
    std::ifstream in(fs::path(tools::maps_config_dir()) / name);
    if (!in) return {};
    std::string s;
    std::getline(in, s);
    return trim(s);
}

void write_cfg(const std::string& name, const std::string& v) {
    std::ofstream out(fs::path(tools::maps_config_dir()) / name, std::ios::trunc);
    if (out) out << v << '\n';
}

const char* fix_mode_str(platform::GpsFixMode m) {
    switch (m) {
    case platform::GpsFixMode::Fix2D: return "2D"; // i18n-ignore: name
    case platform::GpsFixMode::Fix3D: return "3D"; // i18n-ignore: name
    default: return N_("none");
    }
}

} // namespace

MapScreen::MapScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    ensure_dirs();
    load_settings();
    // Seed world z0–z3 (+ world.json) before loading manifests.
    resolver_.set_tiles_dir(tools::maps_tiles_dir());
    resolver_.set_packs_dir(tools::maps_packs_dir());
    resolver_.set_online_cache_dir(tools::maps_online_cache_dir());
    resolver_.set_archive_date(platform::map_limits::kPmtilesArchiveDate);
    apply_theme_to_resolver();
    apply_paint_layers();
    resolver_.reload_packs();
    places_ = tools::map_places_load(tools::maps_places_path());
    pack_names_ = tools::map_pack_names_load(tools::maps_packs_dir());
    {
        const auto bundled_names = tools::map_pack_names_load(tools::maps_bundled_packs_dir());
        pack_names_.insert(pack_names_.end(), bundled_names.begin(), bundled_names.end());
    }
    search_index_ready_ = search_index_.load(tools::maps_search_index_path());
    tools::map_layer_set_provider(&tools::map_wardrive_layers_provider);

    const std::string param = view_model.tool_param();
    const auto tool = view_model.active_tool_id();
    const bool discovery_tool = tool == model::ToolId::DiscoveredNetworks ||
                                tool == model::ToolId::DiscoveredDevices;
    if (discovery_tool && param.rfind("map:", 0) == 0) {
        discovery_mode_ = true;
        discovery_focus_wifi_ = tool == model::ToolId::DiscoveredNetworks;
        discovery_highlight_id_ = param.substr(4);
        layer_wardrive_ = false;
        layer_landmarks_ = false; // Obelisco must not steal OK under a leftover CF view
        layer_names_ = true;
        layers_ = tools::map_discovery_layers();
        for (const auto& layer : layers_) {
            const bool wifi = layer.id.rfind("wifi:", 0) == 0;
            const bool on = discovery_focus_wifi_ ? wifi : !wifi;
            discovery_layer_on_[layer.id] = on;
        }
        refresh_layers();

        auto norm_id = [](const std::string& s) {
            std::string o;
            o.reserve(s.size());
            for (unsigned char c : s) {
                if (std::isxdigit(c)) o.push_back(static_cast<char>(std::toupper(c)));
            }
            return o.empty() ? s : o;
        };
        const std::string want = norm_id(discovery_highlight_id_);

        double slat = 0, slon = 0;
        int n = 0;
        bool found_highlight = false;
        double hlat = 0, hlon = 0;
        std::string found_layer_id;
        auto consider_pt = [&](const tools::MapLayer& layer, const tools::MapLayerPoint& pt) {
            if (std::fabs(pt.lat) < 0.05 && std::fabs(pt.lon) < 0.05) return;
            slat += pt.lat;
            slon += pt.lon;
            ++n;
            if (want.empty()) return;
            if (norm_id(pt.id) != want && pt.id != discovery_highlight_id_) return;
            found_highlight = true;
            hlat = pt.lat;
            hlon = pt.lon;
            found_layer_id = layer.id;
        };
        for (const auto& layer : layers_) {
            for (const auto& pt : layer.points) consider_pt(layer, pt);
        }
        if (found_highlight && !found_layer_id.empty()) {
            discovery_layer_on_[found_layer_id] = true;
            refresh_layers();
        }
        if (found_highlight) {
            center_lat_ = hlat;
            center_lon_ = hlon;
            zoom_ = 16;
            follow_ = false;
            // Select the library row for the tooltip — do not open PointDetail.
            int flat = 0;
            for (const auto& layer : layers_) {
                if (!layer.visible) continue;
                for (size_t i = 0; i < layer.points.size(); ++i) {
                    if (norm_id(layer.points[i].id) == want ||
                        layer.points[i].id == discovery_highlight_id_) {
                        selected_layer_ = 3;
                        selected_point_ = flat;
                        break;
                    }
                    ++flat;
                }
                if (selected_layer_ == 3) break;
            }
        } else if (n > 0) {
            center_lat_ = slat / n;
            center_lon_ = slon / n;
            zoom_ = 14;
            follow_ = false;
            if (!discovery_highlight_id_.empty()) discovery_highlight_missing_ = true;
        } else if (!discovery_highlight_id_.empty()) {
            discovery_highlight_missing_ = true;
        }
    } else {
        refresh_layers();
        if (param == "wardrive") {
            double slat = 0, slon = 0;
            int n = 0;
            for (const auto& layer : layers_) {
                if (layer.id != "wardrive") continue;
                for (const auto& pt : layer.points) {
                    if (std::fabs(pt.lat) < 0.05 && std::fabs(pt.lon) < 0.05) continue;
                    slat += pt.lat;
                    slon += pt.lon;
                    ++n;
                }
            }
            if (n > 0) {
                center_lat_ = slat / n;
                center_lon_ = slon / n;
                zoom_ = 15;
                layer_wardrive_ = true;
                follow_ = false;
                refresh_layers();
            }
        }
    }
    load_sized_cache();
    rebuild_pack_rows();
    init();
}

MapScreen::~MapScreen() {
    // Stop workers before joining. A curl --max-time of 120s otherwise freezes Esc.
    fetch_stop_ = true;
    search_index_stop_ = true;
    pack_job_cancel_ = true;
    platform::map_gateway().abort_curl();
    if (fetch_thr_.joinable()) fetch_thr_.join();
    pack_job_exit_after_ = false;
    finish_pack_job_thread();
    if (search_index_thr_.joinable()) search_index_thr_.join();
    platform::map_gateway().set_pmtiles_bulk(false);
    stop_gps();
    save_last_view();
    if (timer_) lv_timer_delete(timer_);
    if (overlay_ && lv_obj_is_valid(overlay_)) lv_obj_delete(overlay_);
    if (canvas_ && lv_obj_is_valid(canvas_)) lv_obj_delete(canvas_);
    if (draw_) lv_draw_buf_destroy(draw_);
}

void MapScreen::refresh_layers() {
    if (discovery_mode_) {
        for (auto& layer : layers_) {
            auto it = discovery_layer_on_.find(layer.id);
            layer.visible = it != discovery_layer_on_.end() ? it->second : true;
        }
        return;
    }
    layers_ = tools::map_layers();
    for (auto& layer : layers_) {
        if (layer.id == "wardrive") layer.visible = layer_wardrive_;
    }
}

void MapScreen::magnet_select(bool include_overlays, bool allow_snap) {
    // Street-level only. At city/world zoom a few pixels span countries.
    if (zoom_ < 14) return;

    const int prev_l = selected_layer_;
    const int prev_p = selected_point_;
    if (!select_nearest_layer_point(!include_overlays)) {
        // Tap near a Show-on-Map row: keep its tooltip. Held free-pan: clear.
        if (allow_snap && discovery_mode_ && !discovery_highlight_id_.empty() && prev_l == 3) {
            selected_layer_ = prev_l;
            selected_point_ = prev_p;
        } else {
            selected_layer_ = selected_point_ = -1;
        }
        return;
    }
    if (!allow_snap) return; // held arrows: highlight under crosshair, map keeps moving
    const auto* pt = selected_layer_point();
    if (!pt) return;
    // Soft snap on a single tap when near the device (~120 m).
    const double dist_m = tools::map_haversine_m(center_lat_, center_lon_, pt->lat, pt->lon);
    if (dist_m <= 120.0) {
        center_lat_ = pt->lat;
        center_lon_ = pt->lon;
        follow_ = false;
    }
}

void MapScreen::open_layers_menu() {
    refresh_layers();
    std::vector<view::widgets::ContextAction> acts;
    auto add_flag = [&](const char* name, bool* flag, bool paint = false) {
        const bool on = *flag;
        // Large panel: say on/off; colour alone made "off" look like a disabled row.
        const std::string label = ui::kLarge ? sfmt("%s:  %s", name, on ? tr("on") : tr("off")) : std::string(name);
        acts.push_back({label, nullptr,
                        [this, flag, paint] {
                            *flag = !*flag;
                            if (paint) apply_paint_layers();
                            refresh_layers();
                            need_redraw_ = true;
                            open_layers_menu();
                        },
                        false, true, on});
    };
    add_flag(tr("Roads"), &layer_roads_, true);
    add_flag(tr("City labels"), &layer_place_labels_, true);
    add_flag(tr("Street labels"), &layer_road_labels_, true);
    add_flag(tr("POIs"), &layer_pois_, true);
    add_flag(tr("Parks"), &layer_parks_, true);
    add_flag(tr("Saved places"), &layer_saved_);
    add_flag(tr("Favorites"), &layer_favorites_);
    add_flag(tr("Landmarks"), &layer_landmarks_);
    add_flag(tr("Wardrive"), &layer_wardrive_);
    add_flag(tr("Track"), &layer_track_);
    add_flag("GPS", &layer_gps_);
    add_flag(tr("Names"), &layer_names_);
    if (discovery_mode_) {
        for (const auto& layer : layers_) {
            const bool on =
                discovery_layer_on_.count(layer.id) ? discovery_layer_on_[layer.id] : true;
            const std::string label =
                (layer.id.rfind("wifi:", 0) == 0 ? "WiFi " : "BLE ") + layer.name + // i18n-ignore: name
                (ui::kLarge ? std::string(":  ") + (on ? tr("on") : tr("off")) : std::string());
            const std::string id = layer.id;
            acts.push_back({label, nullptr,
                            [this, id] {
                                auto& v = discovery_layer_on_[id];
                                v = !v;
                                refresh_layers();
                                need_redraw_ = true;
                                open_layers_menu();
                            },
                            false, true, on});
        }
    }
    open_context_menu(tr("Layers"), std::move(acts));
}

bool MapScreen::pack_is_bundled(const std::string& path) const {
    const std::string bundled = tools::maps_bundled_packs_dir();
    if (bundled.empty() || path.empty()) return false;
    return path.rfind(bundled, 0) == 0;
}

void MapScreen::load_sized_cache() {
    sized_cache_.clear();
    std::ifstream in(fs::path(tools::maps_config_dir()) / "sized_sizes.txt");
    if (!in) return;
    std::string id;
    long long bytes = 0;
    int maxz = platform::map_limits::kMapSourceMaxZoom;
    while (in >> id >> bytes >> maxz) {
        if (id.empty() || bytes <= 0) continue;
        sized_cache_[id] = SizedInfo{static_cast<int64_t>(bytes), maxz};
    }
}

void MapScreen::save_sized_cache() const {
    std::ofstream out(fs::path(tools::maps_config_dir()) / "sized_sizes.txt", std::ios::trunc);
    if (!out) return;
    for (const auto& [id, info] : sized_cache_) {
        if (info.bytes <= 0) continue;
        out << id << ' ' << info.bytes << ' ' << info.max_zoom << '\n';
    }
}

void MapScreen::remember_sized(const std::string& id, int64_t bytes, int max_zoom) {
    if (id.empty() || bytes <= 0) return;
    sized_cache_[id] = SizedInfo{bytes, max_zoom};
    for (auto& row : pack_rows_) {
        if (row.entry.id != id) continue;
        row.entry.approx_bytes = bytes;
        row.entry.max_zoom = max_zoom;
        break;
    }
    save_sized_cache();
}

void MapScreen::rebuild_pack_rows() {
    pack_rows_.clear();
    const auto catalog = tools::map_catalog_entries();
    const auto& installed = resolver_.packs();
    std::vector<PackRow> have;
    std::vector<PackRow> rest;
    have.reserve(installed.size());
    rest.reserve(catalog.size());
    for (const auto& entry : catalog) {
        PackRow row;
        row.entry = entry;
        if (const auto it = sized_cache_.find(entry.id); it != sized_cache_.end()) {
            row.entry.approx_bytes = it->second.bytes;
            row.entry.max_zoom = it->second.max_zoom;
        }
        for (const auto& p : installed) {
            if (p.id == entry.id) {
                row.installed = true;
                row.installed_path = p.path;
                row.installed_bytes = p.bytes;
                break;
            }
        }
        if (row.installed) have.push_back(std::move(row));
        else rest.push_back(std::move(row));
    }
    pack_rows_ = std::move(have);
    pack_rows_.insert(pack_rows_.end(), std::make_move_iterator(rest.begin()),
                      std::make_move_iterator(rest.end()));
    if (pack_sel_ >= static_cast<int>(pack_rows_.size())) pack_sel_ = 0;
}

void MapScreen::set_pack_progress(int pct, const std::string& detail) {
    pack_prog_pct_.store(std::clamp(pct, 0, 100));
    std::lock_guard<std::mutex> lock(pack_job_mu_);
    pack_prog_detail_ = detail;
}

void MapScreen::request_pack_job_cancel() {
    if (!pack_job_thr_.joinable()) return;
    pack_job_cancel_ = true;
    set_pack_progress(pack_prog_pct_.load(), tr("Cancelling…"));
}

void MapScreen::finish_pack_job_thread() {
    if (!pack_job_thr_.joinable()) return;
    pack_job_thr_.join();
    pack_job_cancel_ = false;
    pack_job_done_ = false;
    platform::map_gateway().set_pmtiles_bulk(false);
}

void MapScreen::show_download_progress_panel() {
    if (panel_ == Panel::ConfirmDownload) pop_panel();
    if (panel_ == Panel::DownloadProgress) {
        rebuild_panel_ui();
        return;
    }
    push_panel(Panel::DownloadProgress);
}

void MapScreen::begin_region_delete(const std::string& id) {
    if (pack_job_thr_.joinable()) return;  // another pack job is running
    // Fast part on the UI thread: drop the manifest and refresh the list so the resolver's
    // manifests_ are settled before the worker reads them (no race with a later render).
    resolver_.delete_region_manifest(id);
    rebuild_pack_rows();
    pack_job_done_ = false;
    pack_job_cancel_ = false;
    pack_job_exit_after_ = false;
    delete_anim_ms_ = lv_tick_get();
    pack_job_phase_ = PackJobPhase::Deleting;
    set_pack_progress(0, tr("Deleting map…"));
    if (panel_ == Panel::ConfirmDelete) pop_panel();
    push_panel(Panel::DownloadProgress);  // swallows keys + hides the map (no resolve() races)
    pack_job_thr_ = std::thread([this] {
        resolver_.purge_uncovered_tiles();  // slow: pack compaction + legacy file cleanup
        pack_job_phase_ = PackJobPhase::Idle;
        std::lock_guard<std::mutex> lock(pack_job_mu_);
        pack_job_ok_ = true;
        pack_job_msg_ = tr("Map deleted");
        pack_job_done_ = true;
    });
}

void MapScreen::refresh_download_progress_ui() {
    if (panel_ != Panel::DownloadProgress || !overlay_) return;
    rebuild_panel_ui();
}

void MapScreen::apply_theme_to_resolver() {
    if (theme_ == Theme::Day) resolver_.set_theme(tools::map_theme_day());
    else if (theme_ == Theme::Contrast) resolver_.set_theme(tools::map_theme_contrast());
    else resolver_.set_theme(tools::map_theme_night());
}

void MapScreen::apply_paint_layers() {
    tools::MapPaintLayers p;
    p.land = true;
    p.water = true;
    p.parks = layer_parks_;
    p.roads = layer_roads_;
    p.place_labels = layer_place_labels_;
    p.road_labels = layer_road_labels_;
    p.pois = layer_pois_;
    resolver_.set_paint_layers(p);
}

const tools::MapRegionManifest* MapScreen::covering_region(const tools::MapCatalogEntry& entry) const {
    for (const auto& m : resolver_.manifests()) {
        // Low-zoom world seed (z≤3) covers the globe but is not a country pack.
        if (m.max_zoom < 10) continue;
        if (tools::map_bbox_covers(m.west, m.south, m.east, m.north, entry.west, entry.south, entry.east,
                                   entry.north))
            return &m;
    }
    return nullptr;
}

const tools::MapLayerPoint* MapScreen::selected_layer_point() const {
    if (selected_layer_ < 0 || selected_point_ < 0) return nullptr;
    // 0 saved, 1 favorites, 2 landmarks, 3 wardrive
    if (selected_layer_ == 0) {
        if (selected_point_ >= static_cast<int>(places_.size())) return nullptr;
        static thread_local tools::MapLayerPoint tmp;
        const auto& p = places_[static_cast<size_t>(selected_point_)];
        tmp.lat = p.lat;
        tmp.lon = p.lon;
        tmp.label = p.name;
        tmp.detail = p.notes.empty() ? format_coords(p.lat, p.lon) : p.notes;
        return &tmp;
    }
    if (selected_layer_ == 1) {
        int idx = 0;
        for (size_t i = 0; i < places_.size(); ++i) {
            if (!places_[i].pinned) continue;
            if (idx == selected_point_) {
                static thread_local tools::MapLayerPoint tmp;
                tmp.lat = places_[i].lat;
                tmp.lon = places_[i].lon;
                tmp.label = places_[i].name;
                tmp.detail = places_[i].notes.empty() ? tr("Favorite") : places_[i].notes;
                return &tmp;
            }
            ++idx;
        }
        return nullptr;
    }
    if (selected_layer_ == 2) {
        if (selected_point_ >= static_cast<int>(pack_names_.size())) return nullptr;
        static thread_local tools::MapLayerPoint tmp;
        const auto& p = pack_names_[static_cast<size_t>(selected_point_)];
        tmp.lat = p.lat;
        tmp.lon = p.lon;
        tmp.label = p.name;
        tmp.detail = p.klass.empty() ? tr("Landmark") : p.klass;
        return &tmp;
    }
    if (selected_layer_ == 3) {
        if (discovery_mode_) {
            int idx = 0;
            for (const auto& layer : layers_) {
                if (!layer.visible) continue;
                for (const auto& pt : layer.points) {
                    if (idx == selected_point_) return &pt;
                    ++idx;
                }
            }
            return nullptr;
        }
        for (const auto& layer : layers_) {
            if (layer.id != "wardrive") continue;
            if (selected_point_ >= static_cast<int>(layer.points.size())) return nullptr;
            return &layer.points[static_cast<size_t>(selected_point_)];
        }
    }
    return nullptr;
}

bool MapScreen::select_nearest_layer_point(bool pois_only) {
    constexpr int kMagnetPx = ui::px(40);
    if (cw_ <= 0 || ch_ <= 0) return false;
    const int cx = cw_ / 2, cy = ch_ / 2;
    double cpx = 0, cpy = 0;
    tools::lonlat_to_pixel(center_lon_, center_lat_, zoom_, cpx, cpy);
    const double origin_x = cpx - cw_ / 2.0;
    const double origin_y = cpy - ch_ / 2.0;
    auto consider = [&](int layer_kind, int point_idx, double lat, double lon) {
        double px = 0, py = 0;
        tools::lonlat_to_pixel(lon, lat, zoom_, px, py);
        // Far points (another country at z16) are millions of px away: squaring them overflowed int.
        const double dx = px - origin_x - cx, dy = py - origin_y - cy;
        if (std::abs(dx) > kMagnetPx || std::abs(dy) > kMagnetPx) return INT_MAX;
        return static_cast<int>(dx * dx + dy * dy);
    };
    int best_l = -1, best_p = -1, best_d2 = kMagnetPx * kMagnetPx;

    // Discovery map: only library overlays — never steal OK for Obelisco / saved places.
    const bool overlays_only = discovery_mode_;

    if (!overlays_only && layer_saved_) {
        for (size_t i = 0; i < places_.size(); ++i) {
            const int d2 = consider(0, static_cast<int>(i), places_[i].lat, places_[i].lon);
            if (d2 <= best_d2) {
                best_d2 = d2;
                best_l = 0;
                best_p = static_cast<int>(i);
            }
        }
    }
    if (!overlays_only && layer_favorites_) {
        int idx = 0;
        for (size_t i = 0; i < places_.size(); ++i) {
            if (!places_[i].pinned) continue;
            const int d2 = consider(1, idx, places_[i].lat, places_[i].lon);
            if (d2 <= best_d2) {
                best_d2 = d2;
                best_l = 1;
                best_p = idx;
            }
            ++idx;
        }
    }
    if (!overlays_only && layer_landmarks_) {
        for (size_t i = 0; i < pack_names_.size(); ++i) {
            const int d2 = consider(2, static_cast<int>(i), pack_names_[i].lat, pack_names_[i].lon);
            if (d2 <= best_d2) {
                best_d2 = d2;
                best_l = 2;
                best_p = static_cast<int>(i);
            }
        }
    }
    if (!pois_only && (discovery_mode_ || layer_wardrive_)) {
        int flat = 0;
        for (const auto& layer : layers_) {
            if (!layer.visible) continue;
            if (!discovery_mode_ && layer.id != "wardrive") {
                continue;
            }
            for (size_t i = 0; i < layer.points.size(); ++i) {
                const int point_idx = discovery_mode_ ? flat : static_cast<int>(i);
                const int d2 =
                    consider(3, point_idx, layer.points[i].lat, layer.points[i].lon);
                if (d2 <= best_d2) {
                    best_d2 = d2;
                    best_l = 3;
                    best_p = point_idx;
                }
                if (discovery_mode_) ++flat;
            }
        }
    }
    selected_layer_ = best_l;
    selected_point_ = best_p;
    return best_l >= 0;
}

void MapScreen::start_pack_download(const tools::MapCatalogEntry& entry) {
    if (!entry.downloadable) {
        show_toast(tr("Not downloadable"));
        return;
    }
    if (const auto* cover = covering_region(entry)) {
        show_toast(sfmt(tr("Included in %s"), cover->name.c_str()));
        return;
    }
    if (pack_job_thr_.joinable()) {
        show_download_progress_panel();
        return;
    }
    // Already sized this region before? Skip straight to confirm — walking a whole country's
    // directory tree takes minutes, and a stopped/retried download shouldn't pay it twice.
    if (const auto it = sized_cache_.find(entry.id);
        it != sized_cache_.end() && it->second.bytes > 0) {
        pending_download_ = entry;
        pending_download_.approx_bytes = it->second.bytes;
        pending_download_.max_zoom = it->second.max_zoom;
        pack_job_phase_ = PackJobPhase::Confirm;
        char msg[128];
        std::snprintf(msg, sizeof(msg), "%s · z0-%d · %.1f MB", entry.name.c_str(), it->second.max_zoom, // i18n-ignore: no words
                      it->second.bytes / (1024.0 * 1024.0));
        confirm_msg_ = msg;
        confirm_fn_ = [this] { begin_region_download(pending_download_); };
        set_pack_progress(100, confirm_msg_);
        push_panel(Panel::ConfirmDownload);
        return;
    }
    pending_download_ = entry;
    pack_job_done_ = false;
    pack_job_cancel_ = false;
    pack_job_exit_after_ = false;
    pack_job_phase_ = PackJobPhase::Sizing;
    set_pack_progress(0, tr("Opening archive…"));
    show_download_progress_panel();
    const tools::MapCatalogEntry e = entry;
    pack_job_thr_ = std::thread([this, e] {
        platform::map_gateway().set_pmtiles_bulk(true);
        tools::PmtilesArchive arch;
        arch.set_range_fn([this](uint64_t start, uint64_t end, std::vector<uint8_t>& out, std::string& error) {
            if (pack_job_cancel_.load()) {
                error = "cancelled";
                return false;
            }
            const auto resp = platform::map_gateway().fetch_pmtiles_range(static_cast<int64_t>(start),
                                                                         static_cast<int64_t>(end));
            if (resp.status != 200 && resp.status != 206) {
                error = resp.error.empty() ? ("http " + std::to_string(resp.status)) : resp.error; // i18n-ignore: error
                return false;
            }
            out.assign(resp.body.begin(), resp.body.end());
            return true;
        });
        std::string err;
        int64_t bytes = 0;
        int max_z = 0;
        bool ok = false;
        if (pack_job_cancel_.load()) {
            err = "cancelled";
        } else if (!arch.open(err)) {
            // leave ok false
        } else {
            max_z = std::min(e.max_zoom, static_cast<int>(arch.header().max_zoom));
            for (int z = 0; z <= max_z; ++z) {
                if (pack_job_cancel_.load()) {
                    err = "cancelled";
                    bytes = 0;
                    break;
                }
                set_pack_progress((z * 100) / (max_z + 1),
                                  sfmt(tr("%s  sizing z%d/%d"), e.name.c_str(), z, max_z));
                if (!arch.for_each_tile_in_bbox(
                        z, e.west, e.south, e.east, e.north,
                        [&](uint64_t, uint64_t, uint32_t length) {
                            if (pack_job_cancel_.load()) return false;
                            bytes += length;
                            return true;
                        },
                        err)) {
                    bytes = 0;
                    break;
                }
            }
            ok = bytes > 0 && err.empty() && !pack_job_cancel_.load();
        }
        platform::map_gateway().set_pmtiles_bulk(false);
        if (pack_job_cancel_.load()) {
            set_pack_progress(0, tr("Cancelled"));
            pack_job_phase_ = PackJobPhase::Idle;
            std::lock_guard<std::mutex> lock(pack_job_mu_);
            pack_job_ok_ = false;
            pack_job_msg_ = "Cancelled"; // i18n-ignore: read by on_timer()
            pack_job_done_ = true;
            return;
        }
        if (!ok) {
            set_pack_progress(0, err.empty() ? "Size failed" : err); // i18n-ignore: error
            pack_job_phase_ = PackJobPhase::Failed;
            std::lock_guard<std::mutex> lock(pack_job_mu_);
            pack_job_ok_ = false;
            pack_job_msg_ = err.empty() ? "Size failed" : err; // i18n-ignore: error
            pack_job_done_ = true;
            return;
        }
        pending_download_ = e;
        char msg[128];
        std::snprintf(msg, sizeof(msg), "%s · z0–%d · %.1f MB", e.name.c_str(), max_z, // i18n-ignore: no words
                      bytes / (1024.0 * 1024.0));
        set_pack_progress(100, msg);
        pack_job_phase_ = PackJobPhase::Confirm;
        std::lock_guard<std::mutex> lock(pack_job_mu_);
        pack_job_ok_ = true;
        pack_job_msg_ = std::string("SIZE:") + std::to_string(bytes) + ":" + std::to_string(max_z) + ":" + msg; // i18n-ignore: read by on_timer()
        pack_job_done_ = true;
    });
}

void MapScreen::begin_region_download(const tools::MapCatalogEntry& entry) {
    if (pack_job_thr_.joinable()) {
        show_download_progress_panel();
        return;
    }
    const int64_t need = entry.approx_bytes;
    const int64_t free = tools::maps_free_bytes(tools::maps_packs_dir());
    if (need > 0 && free < need + platform::map_limits::kFreeSpaceMarginBytes) {
        char buf[80];
        std::snprintf(buf, sizeof(buf), "Need %.0f MB free", // i18n-ignore: error
                      (need + platform::map_limits::kFreeSpaceMarginBytes) / (1024.0 * 1024.0));
        show_toast(buf);
        pack_job_phase_ = PackJobPhase::Idle;
        return;
    }
    pack_job_done_ = false;
    pack_job_cancel_ = false;
    pack_job_exit_after_ = false;
    pack_job_phase_ = PackJobPhase::Downloading;
    set_pack_progress(0, tr("Starting download…"));
    show_download_progress_panel();
    const tools::MapCatalogEntry e = entry;
    const int64_t total = std::max<int64_t>(1, e.approx_bytes);
    pack_job_thr_ = std::thread([this, e, total] {
        platform::map_gateway().set_pmtiles_bulk(true);
        struct TileJob {
            tools::MapTileKey key;
            uint64_t off{0};
            uint32_t len{0};
        };
        struct RangeBatch {
            uint64_t lo{0};
            uint64_t hi{0}; // exclusive
            std::vector<TileJob> jobs;
        };
        tools::PmtilesArchive arch;
        arch.set_range_fn([this](uint64_t start, uint64_t end, std::vector<uint8_t>& out, std::string& error) {
            if (pack_job_cancel_.load()) {
                error = "cancelled";
                return false;
            }
            const auto resp = platform::map_gateway().fetch_pmtiles_range(static_cast<int64_t>(start),
                                                                         static_cast<int64_t>(end));
            if (resp.status != 200 && resp.status != 206) {
                error = resp.error.empty() ? ("http " + std::to_string(resp.status)) : resp.error; // i18n-ignore: error
                return false;
            }
            out.assign(resp.body.begin(), resp.body.end());
            return true;
        });
        std::string err;
        bool ok = !pack_job_cancel_.load() && arch.open(err);
        std::atomic<int64_t> written{0};
        std::atomic<int> cur_z{0};
        std::mutex store_mu;
        const int max_z = std::min(e.max_zoom, ok ? static_cast<int>(arch.header().max_zoom)
                                                   : platform::map_limits::kMapSourceMaxZoom);
        const int64_t max_range = platform::map_limits::kPmtilesBulkMaxRangeBytes;
        const int64_t max_gap = platform::map_limits::kPmtilesCoalesceGapBytes;

        auto report = [&] {
            const int64_t w = written.load();
            const int pct = static_cast<int>(std::min<int64_t>(99, (w * 100) / total));
            char detail[96];
            std::snprintf(detail, sizeof(detail), "%s  %.1f / %.1f MB  z%d", e.name.c_str(), // i18n-ignore: no words
                          w / (1024.0 * 1024.0), total / (1024.0 * 1024.0), cur_z.load());
            set_pack_progress(pct, detail);
        };

        auto coalesce = [&](std::vector<TileJob>& jobs) {
            std::vector<RangeBatch> batches;
            std::vector<tools::PmtilesByteSpan> spans;
            spans.reserve(jobs.size());
            for (const auto& j : jobs) spans.push_back({j.off, j.len});
            for (auto& g : tools::pmtiles_coalesce_ranges(spans, max_range, max_gap)) {
                RangeBatch rb;
                rb.lo = g.lo;
                rb.hi = g.hi;
                rb.jobs.reserve(g.spans.size());
                for (const size_t idx : g.spans) rb.jobs.push_back(jobs[idx]);
                batches.push_back(std::move(rb));
            }
            return batches;
        };

        auto fetch_batch = [&](const RangeBatch& batch, std::string& local_err) -> bool {
            if (batch.jobs.empty()) return true;
            if (pack_job_cancel_.load()) {
                local_err = "cancelled";
                return false;
            }
            const auto resp = platform::map_gateway().fetch_pmtiles_range(
                static_cast<int64_t>(batch.lo), static_cast<int64_t>(batch.hi - 1));
            if (resp.status != 200 && resp.status != 206) {
                local_err = resp.error.empty() ? ("http " + std::to_string(resp.status)) : resp.error; // i18n-ignore: error
                return false;
            }
            if (resp.body.size() < static_cast<size_t>(batch.hi - batch.lo)) {
                local_err = "short range body"; // i18n-ignore: error
                return false;
            }
            for (const auto& j : batch.jobs) {
                if (pack_job_cancel_.load()) {
                    local_err = "cancelled";
                    return false;
                }
                const std::string path = resolver_.tile_disk_path(j.key, false);
                if (fs::exists(path)) {
                    written.fetch_add(j.len);
                    continue;
                }
                const size_t rel = static_cast<size_t>(j.off - batch.lo);
                if (rel + j.len > resp.body.size()) {
                    local_err = "tile outside range body"; // i18n-ignore: error
                    return false;
                }
                std::vector<uint8_t> blob(resp.body.begin() + static_cast<std::ptrdiff_t>(rel),
                                          resp.body.begin() + static_cast<std::ptrdiff_t>(rel + j.len));
                {
                    // Write bytes only. Painting + search-indexing every tile here is the real
                    // download bottleneck (heavy MVT parse per tile, serialized) and the search
                    // index is rebuilt from disk once the download finishes anyway.
                    std::lock_guard<std::mutex> lock(store_mu);
                    resolver_.store_region_tile_raw(j.key, blob);
                }
                written.fetch_add(static_cast<int64_t>(blob.size()));
            }
            report();
            return true;
        };

        // Fetch a set of coalesced batches in parallel. The download is latency-bound, so
        // parallel curl+TLS handshakes (capped at kPmtilesMaxConnections) are the throughput
        // lever. Returns false on failure/cancel (err is set).
        auto run_batches = [&](std::vector<RangeBatch>& batches) -> bool {
            if (batches.empty()) return true;
            std::atomic<size_t> next{0};
            std::atomic<bool> failed{false};
            std::mutex err_mu;
            auto worker = [&] {
                for (;;) {
                    if (failed.load() || pack_job_cancel_.load()) return;
                    const size_t i = next.fetch_add(1);
                    if (i >= batches.size()) return;
                    std::string local_err;
                    if (!fetch_batch(batches[i], local_err)) {
                        failed.store(true);
                        std::lock_guard<std::mutex> lock(err_mu);
                        if (err.empty()) err = local_err;
                        return;
                    }
                }
            };
            const int want = std::min<int>(platform::map_limits::kPmtilesMaxConnections,
                                           static_cast<int>(batches.size()));
            std::vector<std::thread> extra;
            for (int t = 1; t < want; ++t) extra.emplace_back(worker);
            worker();
            for (auto& t : extra) t.join();
            if (pack_job_cancel_.load()) {
                err = "cancelled";
                return false;
            }
            return !failed.load();
        };

        // Coalesce a chunk of tile jobs, fetch it, then free it. Critical for memory: a
        // country's z15 tile list is millions of entries, so we must never collect a whole
        // zoom at once (that OOM-crashed the firmware) — flush every kJobFlush tiles.
        auto drain = [&](std::vector<TileJob>& chunk) -> bool {
            if (chunk.empty()) return true;
            auto batches = coalesce(chunk);
            chunk.clear();
            return run_batches(batches);
        };

        if (ok) {
            constexpr size_t kJobFlush = 20000;  // ~0.5 MB of jobs before we fetch and flush
            for (int z = 0; z <= max_z && ok; ++z) {
                if (pack_job_cancel_.load()) {
                    err = "cancelled";
                    ok = false;
                    break;
                }
                cur_z.store(z);
                std::vector<TileJob> jobs;
                jobs.reserve(kJobFlush + 1024);
                bool chunk_failed = false;
                ok = arch.for_each_tile_in_bbox(
                    z, e.west, e.south, e.east, e.north,
                    [&](uint64_t tid, uint64_t abs_off, uint32_t length) {
                        if (pack_job_cancel_.load()) {
                            err = "cancelled";
                            chunk_failed = true;
                            return false;
                        }
                        int tz = 0, tx = 0, ty = 0;
                        tools::pmtiles_id_to_zxy(tid, tz, tx, ty);
                        tools::MapTileKey key{tz, tx, ty};
                        if (resolver_.has_region_tile(key)) {  // in-memory index lookup, not a disk stat
                            written.fetch_add(length);
                            return true;
                        }
                        jobs.push_back({key, abs_off, length});
                        if (jobs.size() >= kJobFlush && !drain(jobs)) {
                            chunk_failed = true;
                            return false;  // stop the walk
                        }
                        return true;
                    },
                    err);
                if (chunk_failed) ok = false;
                if (ok) ok = drain(jobs);  // flush the tail
                report();
            }
        }
        platform::map_gateway().set_pmtiles_bulk(false);
        resolver_.flush_region_pack();  // persist the pack's buffered tail to disk
        const bool cancelled = pack_job_cancel_.load() || err == "cancelled";
        if (cancelled) {
            set_pack_progress(pack_prog_pct_.load(), tr("Cancelled"));
            pack_job_phase_ = PackJobPhase::Idle;
            std::lock_guard<std::mutex> lock(pack_job_mu_);
            pack_job_ok_ = false;
            pack_job_msg_ = "Cancelled"; // i18n-ignore: read by on_timer()
            pack_job_done_ = true;
            return;
        }
        if (ok) {
            tools::MapRegionManifest m;
            m.id = e.id;
            m.name = e.name;
            m.west = e.west;
            m.south = e.south;
            m.east = e.east;
            m.north = e.north;
            m.min_zoom = 0;
            m.max_zoom = max_z;
            m.bytes = written.load();
            m.archive_date = platform::map_limits::kPmtilesArchiveDate;
            ok = resolver_.save_manifest(m, err);
            {
                // Persist whatever the download indexed, then force a full rescan so
                // Search always reflects the new region (fixes stale empty indexes).
                std::lock_guard<std::mutex> lock(search_index_mu_);
                if (search_index_.dirty()) {
                    search_index_.assign_cities();
                    const size_t tiles = tools::maps_count_indexable_tiles(
                        tools::maps_tiles_dir(), platform::map_limits::kPmtilesArchiveDate, 8, 15);
                    search_index_.set_source_tile_count(tiles);
                    if (search_index_.save(tools::maps_search_index_path()))
                        search_index_.clear_dirty();
                }
            }
            // Rebuild from disk in the background (authoritative; catches missed tiles).
            // Marker persists the "needs reindex" state in case the rebuild is interrupted.
            write_cfg("reindex_pending.txt", "1");
            search_index_ready_ = false;
        }
        set_pack_progress(ok ? 100 : pack_prog_pct_.load(),
                          ok ? tr("Download complete") : (err.empty() ? "Download failed" : err)); // i18n-ignore: error
        pack_job_phase_ = ok ? PackJobPhase::Idle : PackJobPhase::Failed;
        std::lock_guard<std::mutex> lock(pack_job_mu_);
        pack_job_ok_ = ok;
        pack_job_msg_ = ok ? tr("Region downloaded") : (err.empty() ? "Download failed" : err); // i18n-ignore: error
        pack_job_done_ = true;
    });
}

void MapScreen::ensure_search_index() {
    if (search_index_building_.load()) return;

    // Load the saved index (cheap). NEVER walk the whole tiles dir here — for a large
    // region that walk ran on the UI thread and froze the map open for seconds (which also
    // let the opening Enter slip past the 450 ms guard and pop a stray point detail). A
    // freshly downloaded region already forces a rebuild (see begin_region_download), so a
    // good saved index is all we need on a normal open.
    // Cheap staleness check: a finished download drops this marker and the background rebuild
    // clears it, so a download whose rebuild got interrupted (user left the map) is still
    // caught on the next open — without walking the tiles dir.
    const bool pending = !read_cfg("reindex_pending.txt").empty();
    bool have = false;
    {
        std::lock_guard<std::mutex> lock(search_index_mu_);
        if (!search_index_ready_) {
            if (search_index_.load(tools::maps_search_index_path())) search_index_ready_ = true;
        }
        have = search_index_ready_ && search_index_.size() > 0;
    }
    if (pending || !have) start_search_index_rebuild(true);  // rebuild (incl. disk scan) in background
}

void MapScreen::start_search_index_rebuild(bool force) {
    if (search_index_building_.load()) return;
    if (!force && search_index_ready_.load()) return;
    bool expected = false;
    if (!search_index_building_.compare_exchange_strong(expected, true)) return;
    if (force) search_index_ready_ = false;
    show_toast(tr("Indexing map…"));
    if (search_index_thr_.joinable()) search_index_thr_.join();
    search_index_stop_ = false;
    search_index_build_done_ = false;
    search_index_thr_ = std::thread([this] {
        tools::MapSearchIndex built;
        // Through z14 so streets + hospitals from region blueprints are indexed.
        built.rebuild_from_tiles(tools::maps_tiles_dir(), platform::map_limits::kPmtilesArchiveDate, 14,
                                 &search_index_stop_);
        if (search_index_stop_.load()) {
            search_index_building_ = false;
            return;
        }
        const std::string path = tools::maps_search_index_path();
        built.save(path);
        built.clear_dirty();
        {
            std::lock_guard<std::mutex> lock(search_index_mu_);
            // Full rebuild replaces memory; keep concurrent download hits via merge when non-empty built.
            if (search_index_.size() == 0 || built.size() >= search_index_.size())
                search_index_.swap_from(built);
            else
                search_index_.merge_from(built);
            if (search_index_.source_tile_count() == 0) {
                search_index_.set_source_tile_count(tools::maps_count_indexable_tiles(
                    tools::maps_tiles_dir(), platform::map_limits::kPmtilesArchiveDate, 8, 14));
            }
            search_index_.save(path);
            search_index_.clear_dirty();
            search_index_build_count_.store(search_index_.size());
            search_index_ready_ = true;
            write_cfg("reindex_pending.txt", "");  // index now covers disk; clear the marker
        }
        search_index_building_ = false;
        search_index_build_done_ = true;
    });
}

void MapScreen::refresh_search_hits() {
    search_hits_.clear();
    const std::string q = typing_buf_;
    if (q.empty()) {
        search_sel_ = 0;
        return;
    }
    const std::string needle = tools::maps_search_fold(q);
    if (needle.empty()) {
        search_sel_ = 0;
        return;
    }
    constexpr size_t kHitCap = 48;
    auto push_unique = [&](tools::MapSearchHit h) {
        for (const auto& e : search_hits_) {
            if (e.name == h.name && std::fabs(e.lat - h.lat) < 1e-4 && std::fabs(e.lon - h.lon) < 1e-4)
                return;
        }
        search_hits_.push_back(std::move(h));
    };
    std::vector<tools::MapSearchHit> indexed;
    {
        std::lock_guard<std::mutex> lock(search_index_mu_);
        for (const auto& p : places_) {
            if (tools::maps_search_fold(p.name).find(needle) == std::string::npos &&
                tools::maps_search_fold(p.notes).find(needle) == std::string::npos)
                continue;
            tools::MapSearchHit h;
            h.name = p.name;
            h.kind = p.pinned ? "favorite" : "saved";
            h.lat = p.lat;
            h.lon = p.lon;
            h.city = search_index_.city_near(h.lat, h.lon);
            push_unique(std::move(h));
            if (search_hits_.size() >= kHitCap) break;
        }
        if (search_hits_.size() < kHitCap) {
            for (const auto& n : pack_names_) {
                if (tools::maps_search_fold(n.name).find(needle) == std::string::npos) continue;
                tools::MapSearchHit h;
                h.name = n.name;
                h.kind = "landmark";
                h.lat = n.lat;
                h.lon = n.lon;
                h.city = search_index_.city_near(h.lat, h.lon);
                push_unique(std::move(h));
                if (search_hits_.size() >= kHitCap) break;
            }
        }
        if (search_hits_.size() < kHitCap)
            indexed = search_index_.query(q, static_cast<int>(kHitCap));
        for (auto& h : indexed) {
            if (h.city.empty()) h.city = search_index_.city_near(h.lat, h.lon);
            push_unique(std::move(h));
            if (search_hits_.size() >= kHitCap) break;
        }
    }
    if (search_sel_ >= static_cast<int>(search_hits_.size()))
        search_sel_ = search_hits_.empty() ? 0 : static_cast<int>(search_hits_.size()) - 1;
    if (search_sel_ < 0) search_sel_ = 0;
}

void MapScreen::go_to_search_hit(const tools::MapSearchHit& hit) {
    center_lat_ = hit.lat;
    center_lon_ = hit.lon;
    follow_ = false;
    zoom_ = std::max(zoom_, hit.kind == "road" ? 14 : 12);
    stack_.clear();
    show_panel(Panel::Map);
    need_redraw_ = true;
    show_toast(hit.name.c_str());
}

void MapScreen::open_search() {
    // Never block the UI thread on a tile scan — load from disk / start background.
    ensure_search_index();
    // Keep prior query + results so reopening after picking a hit resumes the list.
    if (!typing_buf_.empty()) refresh_search_hits();
    push_panel(Panel::Search);
}

void MapScreen::open_pack_menu() {
    if (pack_sel_ < 0 || pack_sel_ >= static_cast<int>(pack_rows_.size())) return;
    const size_t idx = static_cast<size_t>(pack_sel_);
    const auto row = pack_rows_[idx];
    std::vector<view::widgets::ContextAction> acts;
    // i18n: max 168 px at 14
    acts.push_back({tr("Open map"), nullptr, [this, idx] {
                        if (idx >= pack_rows_.size()) return;
                        const auto& e = pack_rows_[idx].entry;
                        center_lat_ = (e.south + e.north) / 2.0;
                        center_lon_ = (e.west + e.east) / 2.0;
                        zoom_ = std::min(12, e.max_zoom);
                        follow_ = false;
                        stack_.clear();
                        show_panel(Panel::Map);
                        need_redraw_ = true;
                    }});
    if (row.installed) {
        if (!pack_is_bundled(row.installed_path)) {
            // i18n: max 150 px at 14
            acts.push_back({tr("Delete map"), nullptr, [this, idx] {
                                delete_pack_idx_ = idx;
                                confirm_msg_ = tr("Delete map? Enter");
                                confirm_fn_ = [this] {
                                    if (delete_pack_idx_ >= pack_rows_.size()) return;
                                    const auto& r = pack_rows_[delete_pack_idx_];
                                    if (r.installed_path.empty() || pack_is_bundled(r.installed_path)) return;
                                    begin_region_delete(r.entry.id);  // backgrounded, with a progress panel
                                };
                                push_panel(Panel::ConfirmDelete);
                            }});
        }
    } else if (const auto* cover = covering_region(row.entry)) {
        show_toast(sfmt(tr("Included in %s"), cover->name.c_str()));
        return;
    } else {
        start_pack_download(row.entry);
        return;
    }
    if (!acts.empty()) open_context_menu(row.entry.name.c_str(), std::move(acts));
}

void MapScreen::ensure_dirs() {
    (void)tools::maps_data_dir();
    (void)tools::maps_config_dir();
    (void)tools::maps_packs_dir();
    (void)tools::maps_online_cache_dir();
    (void)tools::maps_tracks_dir();
}

void MapScreen::load_settings() {
    const auto th = read_cfg("theme.txt");
    if (th == "day") theme_ = Theme::Day;
    else if (th == "contrast") theme_ = Theme::Contrast;
    else theme_ = Theme::Night;
    const auto u = read_cfg("units.txt");
    units_ = (u == "imperial") ? Units::Imperial : Units::Metric;
    const auto c = read_cfg("coord.txt");
    coord_fmt_ = (c == "dms") ? CoordFmt::Dms : CoordFmt::Decimal;
    const auto o = read_cfg("online.txt");
    if (o == "off") online_ = OnlineMode::Off;
    else if (o == "always") online_ = OnlineMode::Always;
    else online_ = OnlineMode::Wifi;
    const auto lv = read_cfg("last_view.txt");
    double lat = 0, lon = 0;
    int z = 12;
    if (std::sscanf(lv.c_str(), "%lf %lf %d", &lat, &lon, &z) == 3) {
        center_lat_ = lat;
        center_lon_ = lon;
        zoom_ = std::clamp(z, 0, platform::map_limits::kMapMaxZoom);
    }
    const auto lf = read_cfg("last_fix.txt");
    {
        double a = 0, b = 0;
        long long t = 0;
        if (std::sscanf(lf.c_str(), "%lf %lf %lld", &a, &b, &t) >= 2) {
            last_fix_lat_ = a;
            last_fix_lon_ = b;
            last_fix_unix_ = t;
            have_last_fix_ = true;
        }
    }
}

void MapScreen::save_settings() {
    write_cfg("theme.txt", theme_ == Theme::Day ? "day" : theme_ == Theme::Contrast ? "contrast" : "night");
    write_cfg("units.txt", units_ == Units::Imperial ? "imperial" : "metric");
    write_cfg("coord.txt", coord_fmt_ == CoordFmt::Dms ? "dms" : "decimal");
    write_cfg("online.txt", online_ == OnlineMode::Off ? "off" : online_ == OnlineMode::Always ? "always" : "wifi");
}

void MapScreen::save_last_view() {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%.6f %.6f %d", center_lat_, center_lon_, zoom_);
    write_cfg("last_view.txt", buf);
    if (have_last_fix_) {
        std::snprintf(buf, sizeof(buf), "%.6f %.6f %lld", last_fix_lat_, last_fix_lon_,
                      static_cast<long long>(last_fix_unix_));
        write_cfg("last_fix.txt", buf);
    }
    save_settings();
}

void MapScreen::build() {
    auto* root = content();
    font_ = assets().load_standard_font(12);
    small_font_ = assets().load_standard_font(10);
    if (ui::kLarge) big_label_font_ = assets().load_standard_font(14);
    icon_font_ = assets().load_font("Phosphor-Fill.ttf", 12);
    apply_theme_colors();

    cw_ = view::kScreenWidth;
    ch_ = view::kContentHeight;
    draw_ = lv_draw_buf_create(cw_, ch_, LV_COLOR_FORMAT_RGB565, 0);
    if (draw_) lv_draw_buf_clear(draw_, nullptr); // new buffers hold old pixels until the first draw
    if (draw_ && draw_->data) {
        stride_ = static_cast<int>(draw_->header.stride);
        canvas_ = lv_canvas_create(root);
        lv_canvas_set_draw_buf(canvas_, draw_);
        lv_obj_set_pos(canvas_, 0, 0);
        lv_obj_remove_flag(canvas_, LV_OBJ_FLAG_SCROLLABLE);
        if (ui::kLarge) {
            lv_obj_add_flag(canvas_, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_flag(canvas_, LV_OBJ_FLAG_USER_1); // owns its drags: no swipe-to-arrows, pinch zooms
            lv_obj_remove_flag(canvas_, LV_OBJ_FLAG_SCROLL_CHAIN); // keep drags here, not on a scrollable parent
            lv_obj_add_event_cb(canvas_, on_canvas_touch, LV_EVENT_PRESSING, this);
            lv_obj_add_event_cb(canvas_, on_canvas_touch, LV_EVENT_DOUBLE_CLICKED, this);
        }
    }

    status_lbl_ = lv_label_create(root);
    lv_obj_set_style_text_font(status_lbl_, small_font_ ? small_font_ : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(status_lbl_, lv_color_hex(0xe6e6e6), 0);
    lv_obj_align(status_lbl_, LV_ALIGN_TOP_RIGHT, -ui::px(4), ui::px(2));
    lv_label_set_text(status_lbl_, "");

    overlay_ = lv_obj_create(root);
    lv_obj_remove_style_all(overlay_);
    lv_obj_set_size(overlay_, cw_, ch_);
    lv_obj_set_pos(overlay_, 0, 0);
    lv_obj_add_flag(overlay_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(overlay_, lv_color_hex(0x101014), 0);
    lv_obj_set_style_bg_opa(overlay_, LV_OPA_COVER, 0);

    timer_ = lv_timer_create(timer_cb, 200, this);
    platform::map_gateway().clear_curl_abort();
    fetch_stop_ = false;
    fetch_thr_ = std::thread([this] { fetch_loop(); });

    panel_ = Panel::Map;
    show_panel(panel_);
    need_redraw_ = true;
}

void MapScreen::on_shown() {
    // Opening Offline Map is usually done with Enter on the GPS menu. That same
    // key (or its repeat) must not select the Obelisco landmark under the default
    // crosshair and jump straight into PointDetail / Save place.
    shown_ms_ = lv_tick_get();
    start_gps();
    // Warm the offline search index in the background so Search opens instantly.
    ensure_search_index();
    if (discovery_highlight_missing_) {
        discovery_highlight_missing_ = false;
        show_toast(tr("No GPS fix for selection"));
    }
}

void MapScreen::timer_cb(lv_timer_t* t) {
    auto* self = static_cast<MapScreen*>(lv_timer_get_user_data(t));
    if (self) self->on_timer();
}

void MapScreen::on_timer() {
    if (search_index_build_done_.exchange(false)) {
        if (search_index_thr_.joinable()) search_index_thr_.join();
        const size_t n = search_index_build_count_.load();
        show_toast(n > 0 ? sfmt(tr("Search ready (%zu)"), n) : tr("Search ready"));
        if (panel_ == Panel::Search && !typing_buf_.empty()) {
            refresh_search_hits();
            rebuild_panel_ui();
        }
    }

    // GPS poll
    if (gps_ && gps_->running()) {
        const auto st = gps_->state();
        if (st.valid) {
            last_fix_lat_ = st.lat;
            last_fix_lon_ = st.lon;
            last_fix_unix_ = static_cast<int64_t>(std::time(nullptr));
            have_last_fix_ = true;
            if (follow_) {
                center_lat_ = st.lat;
                center_lon_ = st.lon;
                need_redraw_ = true;
            }
            if (tracking_ && (track_.empty() ||
                              tools::map_haversine_m(track_.back().lat, track_.back().lon, st.lat, st.lon) > 3.0)) {
                tools::MapTrackPoint pt;
                pt.lat = st.lat;
                pt.lon = st.lon;
                pt.alt_m = st.alt_m;
                pt.time = last_fix_unix_;
                track_.push_back(pt);
                need_redraw_ = true;
            }
        }
    }
    const auto bat = platform::read_device_status();
    low_battery_slow_ = bat.battery_present && bat.battery_percent >= 0 && bat.battery_percent <= 15;

    // Online mode → resolver. Keep gateway online during pack jobs (range fetches),
    // but pause peek tiles so sizing/download get the rate budget.
    bool allow = false;
    if (platform::map_limits::kOnlineMapAccess && online_ != OnlineMode::Off &&
        !platform::map_gateway().online_tiles_blocked()) {
        if (online_ == OnlineMode::Always) allow = true;
        else if (online_ == OnlineMode::Wifi && bat.wifi_connected) allow = true;
    }
    const bool pack_busy = pack_job_thr_.joinable();
    platform::map_gateway().set_user_online(allow || pack_busy);
    resolver_.set_online_fetch(allow && !pack_busy);

    const uint32_t period = low_battery_slow_ ? 500 : 200;
    if (timer_) lv_timer_set_period(timer_, period);

    if (panel_ == Panel::DownloadProgress &&
        (pack_job_phase_ == PackJobPhase::Sizing || pack_job_phase_ == PackJobPhase::Downloading ||
         pack_job_phase_ == PackJobPhase::Deleting)) {
        refresh_download_progress_ui();
    }

    if (pack_job_done_) {
        std::string msg;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(pack_job_mu_);
            msg = pack_job_msg_;
            ok = pack_job_ok_;
            pack_job_done_ = false;
        }
        finish_pack_job_thread();
        const bool leave = pack_job_exit_after_;
        pack_job_exit_after_ = false;
        if (msg == "Cancelled") { // i18n-ignore: read by on_timer()
            pack_job_phase_ = PackJobPhase::Idle;
            pack_job_cancel_ = false;
            if (panel_ == Panel::DownloadProgress) {
                while (panel_ == Panel::DownloadProgress && !stack_.empty()) pop_panel();
            }
            if (leave) {
                save_last_view();
                view_model().go_back();
                return;
            }
            show_toast(tr("Cancelled"));
            if (panel_ == Panel::Packs) rebuild_panel_ui();
        } else if (ok && msg.rfind("SIZE:", 0) == 0) { // i18n-ignore: read by on_timer()
            // SIZE:<bytes>:<maxz>:<display>
            long long bytes = 0;
            int maxz = platform::map_limits::kMapSourceMaxZoom;
            char display[128] = {};
            if (std::sscanf(msg.c_str(), "SIZE:%lld:%d:%127[^\n]", &bytes, &maxz, display) >= 2) { // i18n-ignore: read by on_timer()
                pending_download_.approx_bytes = static_cast<int64_t>(bytes);
                pending_download_.max_zoom = maxz;
                remember_sized(pending_download_.id, static_cast<int64_t>(bytes), maxz);
                confirm_msg_ = display[0] ? display : msg.substr(msg.rfind(':') + 1);
                pack_job_phase_ = PackJobPhase::Confirm;
                set_pack_progress(100, confirm_msg_);
                confirm_fn_ = [this] { begin_region_download(pending_download_); };
                // Replace progress with confirm so Esc does not land on a stale bar.
                if (panel_ == Panel::DownloadProgress) pop_panel();
                push_panel(Panel::ConfirmDownload);
            } else {
                pack_job_phase_ = PackJobPhase::Failed;
                show_toast("Bad size result"); // i18n-ignore: error
                if (panel_ == Panel::DownloadProgress) rebuild_panel_ui();
            }
        } else if (ok) {
            pack_job_phase_ = PackJobPhase::Idle;
            resolver_.reload_packs();
            rebuild_pack_rows();
            need_redraw_ = true;
            // Region tiles landed on disk — rebuild offline Search from them.
            start_search_index_rebuild(true);
            if (panel_ == Panel::DownloadProgress) {
                pop_panel();
                if (panel_ != Panel::Packs) push_panel(Panel::Packs);
                else rebuild_panel_ui();
            } else if (panel_ == Panel::Packs || panel_ == Panel::Onboarding) {
                rebuild_panel_ui();
            }
            show_toast(msg);
        } else {
            pack_job_phase_ = PackJobPhase::Failed;
            if (panel_ == Panel::DownloadProgress) rebuild_panel_ui();
            show_toast(msg);
            if (leave) {
                save_last_view();
                view_model().go_back();
                return;
            }
        }
    }

    if (panel_ == Panel::Map && need_redraw_) {
        draw_map();
        need_redraw_ = false;
    }
    if (panel_ == Panel::Map && allow) {
        const uint32_t idle = lv_tick_elaps(last_move_ms_);
        if (idle >= static_cast<uint32_t>(platform::map_limits::kPmtilesIdleDebounceMs))
            request_visible_tiles();
    }
    if (panel_ == Panel::Gps) rebuild_panel_ui();
}

void MapScreen::apply_theme_colors() {
    // Canvas themes are painted in draw_map; overlay uses dark card.
}

void MapScreen::start_gps() {
    if (gps_started_) return;
    gps_ = std::make_unique<platform::GpsSession>();
    std::string err;
    // Prefer existing GPS config files.
    const std::string src = trim([&] {
        std::ifstream in(fs::path(tools::config_dir()) / "gps" / "source.txt");
        std::string s;
        if (in) std::getline(in, s);
        return s;
    }());
    const std::string tty = trim([&] {
        std::ifstream in(fs::path(tools::config_dir()) / "gps" / "nmea_tty.txt");
        std::string s;
        if (in) std::getline(in, s);
        return s.empty() ? platform::default_serial_tty() : s;
    }());
    int baud = 115200;
    {
        std::ifstream in(fs::path(tools::config_dir()) / "gps" / "baud.txt");
        std::string s;
        if (in && std::getline(in, s)) baud = std::atoi(s.c_str());
        if (baud <= 0) baud = 115200;
    }
    const auto hardware = platform::gps_hardware_from_string(trim([&] {
        std::ifstream in(fs::path(tools::config_dir()) / "gps" / "hardware.txt");
        std::string s;
        if (in) std::getline(in, s);
        return s.empty() ? std::string("unit_v11") : s;
    }()));
    const auto source = platform::gps_source_from_string(src.empty() ? "auto" : src);
    if (gps_->start(source, tty, baud, err, hardware)) gps_started_ = true;
}

void MapScreen::stop_gps() {
    if (gps_) {
        gps_->stop();
        gps_.reset();
    }
    gps_started_ = false;
}

void MapScreen::push_panel(Panel p) {
    if (panel_ != p) stack_.push_back(panel_);
    show_panel(p);
}

void MapScreen::pop_panel() {
    if (stack_.empty()) {
        // Leaving the map while a size/download runs: cancel first so the
        // worker cannot touch a destroyed MapScreen (hold-Esc crash).
        if (pack_job_thr_.joinable()) {
            pack_job_exit_after_ = true;
            request_pack_job_cancel();
            if (panel_ != Panel::DownloadProgress) show_download_progress_panel();
            else rebuild_panel_ui();
            show_toast(tr("Cancelling download…"));
            return;
        }
        save_last_view();
        view_model().go_back();
        return;
    }
    const Panel p = stack_.back();
    stack_.pop_back();
    show_panel(p);
}

void MapScreen::show_panel(Panel p) {
    panel_ = p;
    typing_ = (p == Panel::Goto || p == Panel::SavePlace || p == Panel::Search ||
               (p == Panel::Places && !place_filter_.empty()) || p == Panel::Packs);
    if (p == Panel::Map) {
        if (overlay_) lv_obj_add_flag(overlay_, LV_OBJ_FLAG_HIDDEN);
        if (canvas_) lv_obj_clear_flag(canvas_, LV_OBJ_FLAG_HIDDEN);
        need_redraw_ = true;
    } else {
        if (canvas_) lv_obj_add_flag(canvas_, LV_OBJ_FLAG_HIDDEN);
        if (overlay_) lv_obj_clear_flag(overlay_, LV_OBJ_FLAG_HIDDEN);
        if (coord_lbl_) lv_obj_add_flag(coord_lbl_, LV_OBJ_FLAG_HIDDEN);
        if (attr_lbl_) lv_obj_add_flag(attr_lbl_, LV_OBJ_FLAG_HIDDEN);
        if (status_lbl_) lv_obj_add_flag(status_lbl_, LV_OBJ_FLAG_HIDDEN);
        rebuild_panel_ui();
    }
    rebuild_action_bar();
}

std::string MapScreen::format_coords(double lat, double lon) const {
    return i18n::ltr(coord_fmt_ == CoordFmt::Dms ? tools::format_coord_dms(lat, lon)
                                                 : tools::format_coord_decimal(lat, lon));
}

std::string MapScreen::format_distance(double m) const {
    char buf[48];
    if (units_ == Units::Imperial) {
        const double mi = m / 1609.344;
        if (mi < 0.1)
            std::snprintf(buf, sizeof(buf), "%.0f ft", m * 3.28084);
        else
            std::snprintf(buf, sizeof(buf), "%.2f mi", mi);
    } else {
        if (m < 1000)
            std::snprintf(buf, sizeof(buf), "%.0f m", m);
        else
            std::snprintf(buf, sizeof(buf), "%.2f km", m / 1000.0);
    }
    return buf;
}

void MapScreen::draw_map() {
    if (!draw_ || !draw_->data) return;
    auto* data = draw_->data;
    resolver_.clear_online_flag();

    uint8_t bg_r = 40, bg_g = 44, bg_b = 52;
    uint8_t fg_r = 230, fg_g = 230, fg_b = 230;
    uint8_t acc_r = 99, acc_g = 226, acc_b = 183;
    if (theme_ == Theme::Day) {
        bg_r = 220;
        bg_g = 224;
        bg_b = 230;
        fg_r = 20;
        fg_g = 24;
        fg_b = 28;
        acc_r = 24;
        acc_g = 160;
        acc_b = 88;
    } else if (theme_ == Theme::Contrast) {
        bg_r = 0;
        bg_g = 0;
        bg_b = 0;
        fg_r = 255;
        fg_g = 255;
        fg_b = 0;
        acc_r = 255;
        acc_g = 255;
        acc_b = 255;
    }
    const uint16_t bg = pack565(bg_r, bg_g, bg_b);
    const uint16_t fg = pack565(fg_r, fg_g, fg_b);
    const uint16_t acc = pack565(acc_r, acc_g, acc_b);

    double cpx = 0, cpy = 0;
    tools::lonlat_to_pixel(center_lon_, center_lat_, zoom_, cpx, cpy);
    const double origin_x = cpx - cw_ / 2.0;
    const double origin_y = cpy - ch_ / 2.0;

    const int z = zoom_;
    const int tx0 = static_cast<int>(std::floor(origin_x / kTile));
    const int ty0 = static_cast<int>(std::floor(origin_y / kTile));
    const int tx1 = static_cast<int>(std::floor((origin_x + cw_) / kTile));
    const int ty1 = static_cast<int>(std::floor((origin_y + ch_) / kTile));

    bool any_missing = false;
    struct ScreenLabel {
        int x, y;
        std::string name;
        std::string kind;
    };
    std::vector<ScreenLabel> screen_labels;
    for (int ty = ty0; ty <= ty1; ++ty) {
        for (int tx = tx0; tx <= tx1; ++tx) {
            tools::MapTileKey key{z, tx, ty};
            bool need = false;
            auto tile = resolver_.resolve(key, &need);
            if (need) any_missing = true;
            const int dx = static_cast<int>(std::floor(tx * kTile - origin_x));
            const int dy = static_cast<int>(std::floor(ty * kTile - origin_y));
            for (int py = 0; py < kTile; ++py) {
                const int sy = dy + py;
                if (sy < 0 || sy >= ch_) continue;
                for (int px = 0; px < kTile; ++px) {
                    const int sx = dx + px;
                    if (sx < 0 || sx >= cw_) continue;
                    const uint16_t c =
                        tile.rgb565.empty() ? bg : tile.rgb565[static_cast<size_t>(py * kTile + px)];
                    put_px(data, stride_, cw_, ch_, sx, sy, c);
                }
            }
            for (const auto& L : tile.labels) {
                const int sx = dx + L.tile_x;
                const int sy = dy + L.tile_y;
                if (sx < 4 || sy < 4 || sx >= cw_ - 4 || sy >= ch_ - 4) continue;
                screen_labels.push_back({sx, sy, L.name, L.kind});
            }
        }
    }

    // Place / road / POI names via Noto Sans (covers Slovak/Latin diacritics).
    {
        const uint16_t ink_base = theme_ == Theme::Day ? pack565(20, 24, 28) : pack565(245, 245, 245);
        const uint16_t halo = theme_ == Theme::Day ? pack565(240, 240, 240) : pack565(10, 12, 16);
        const lv_font_t* lab_font_base = font_ ? font_ : KVX_FONT(12);
        const int max_label_w = std::max(40, cw_ - 16);
        struct Box { int x0, y0, x1, y1; };
        std::vector<Box> boxes; // large UI: labels must not overlap as text, not just as points
        if (ui::kLarge) { // keep names out from under the coordinates box and the attribution
            for (lv_obj_t* o : {coord_lbl_, attr_lbl_}) {
                if (!o || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) continue;
                const int ox = lv_obj_get_x(o), oy = lv_obj_get_y(o);
                boxes.push_back({ox, oy, ox + lv_obj_get_width(o), oy + lv_obj_get_height(o)});
            }
            if (!coord_lbl_) boxes.push_back({0, 0, cw_ / 2, ui::px(30)}); // first frame: box not built yet
        }
        auto draw_label = [&](int x, int y, const std::string& raw, const std::string& kind) {
            if (raw.empty()) return;
            // Large UI: country / region names bigger and tinted like their borders.
            const bool country = big_label_font_ && kind == "place:country";
            const bool region = big_label_font_ && kind == "place:region";
            const lv_font_t* lab_font = (country || region) ? big_label_font_ : small_font_ ? small_font_ : lab_font_base;
            const uint16_t ink = country ? (theme_ == Theme::Day ? pack565(170, 20, 110) : pack565(255, 130, 200))
                               : region  ? (theme_ == Theme::Day ? pack565(70, 80, 170) : pack565(170, 185, 255))
                                         : ink_base;
            const int line_h = static_cast<int>(lv_font_get_line_height(lab_font));
            const std::string s = utf8_ellipsis(lab_font, raw, max_label_w);
            const int tw = utf8_text_width(lab_font, s);
            if (tw <= 0) return;
            const int tx = std::clamp(x - tw / 2, 1, std::max(1, cw_ - tw - 1));
            const int ty = std::clamp(y - line_h / 2, 1, std::max(1, ch_ - line_h - 1));
            if (ui::kLarge) {
                const Box b{tx - 6, ty - 2, tx + tw + 6, ty + line_h + 2};
                for (const auto& o : boxes)
                    if (b.x0 < o.x1 && o.x0 < b.x1 && b.y0 < o.y1 && o.y0 < b.y1) return;
                boxes.push_back(b);
            }
            draw_utf8_text(data, stride_, cw_, ch_, tx + 1, ty + 1, s, lab_font, halo);
            draw_utf8_text(data, stride_, cw_, ch_, tx, ty, s, lab_font, ink);
        };
        // Prefer places, then POIs, then roads; cap total for readability.
        auto rank = [](const std::string& k) {
            if (k == "place:country") return 0;
            if (k == "place:region") return 1;
            if (k.rfind("place", 0) == 0) return 2;
            if (k == "poi") return 3;
            return 4;
        };
        std::sort(screen_labels.begin(), screen_labels.end(),
                  [&](const ScreenLabel& a, const ScreenLabel& b) { return rank(a.kind) < rank(b.kind); });
        std::vector<std::pair<int, int>> drawn_xy;
        std::vector<const ScreenLabel*> drawn_names; // large UI: one "Main Street" per area, not four
        for (const auto& L : screen_labels) {
            if (ui::kLarge) {
                if (boxes.size() >= 32) break;
                bool repeat = false;
                for (const auto* d : drawn_names)
                    if (d->name == L.name && std::abs(d->x - L.x) < cw_ / 3 && std::abs(d->y - L.y) < ch_ / 3) {
                        repeat = true;
                        break;
                    }
                if (repeat) continue;
                const size_t before = boxes.size();
                draw_label(L.x, L.y, L.name, L.kind);
                if (boxes.size() > before) drawn_names.push_back(&L);
                continue;
            }
            if (static_cast<int>(drawn_xy.size()) >= 14) break;
            bool clash = false;
            for (const auto& p : drawn_xy) {
                const int dx = p.first - L.x;
                const int dy = p.second - L.y;
                if (dx * dx + dy * dy < 44 * 44) {
                    clash = true;
                    break;
                }
            }
            if (clash) continue;
            draw_label(L.x, L.y, L.name, L.kind);
            drawn_xy.push_back({L.x, L.y});
        }
    }

    auto world_to_screen = [&](double lat, double lon, int& sx, int& sy) {
        double px = 0, py = 0;
        tools::lonlat_to_pixel(lon, lat, z, px, py);
        sx = static_cast<int>(std::lround(px - origin_x));
        sy = static_cast<int>(std::lround(py - origin_y));
    };

    // Track
    if (layer_track_ && track_.size() >= 2) {
        for (size_t i = 1; i < track_.size(); ++i) {
            int x0, y0, x1, y1;
            world_to_screen(track_[i - 1].lat, track_[i - 1].lon, x0, y0);
            world_to_screen(track_[i].lat, track_[i].lon, x1, y1);
            line(data, stride_, cw_, ch_, x0, y0, x1, y1, pack565(255, 120, 40));
        }
    }

    // Navigate line
    if (navigate_place_ >= 0 && navigate_place_ < static_cast<int>(places_.size()) && have_last_fix_) {
        int x0, y0, x1, y1;
        world_to_screen(last_fix_lat_, last_fix_lon_, x0, y0);
        world_to_screen(places_[static_cast<size_t>(navigate_place_)].lat,
                        places_[static_cast<size_t>(navigate_place_)].lon, x1, y1);
        line(data, stride_, cw_, ch_, x0, y0, x1, y1, pack565(80, 160, 255));
    }

    // Measure
    if (measure_have_a_) {
        int x0, y0;
        world_to_screen(measure_alat_, measure_alon_, x0, y0);
        disc(data, stride_, cw_, ch_, x0, y0, 3, acc);
        if (measure_armed_ || (measure_blat_ != 0 || measure_blon_ != 0)) {
            int x1, y1;
            const double blat = measure_armed_ ? center_lat_ : measure_blat_;
            const double blon = measure_armed_ ? center_lon_ : measure_blon_;
            world_to_screen(blat, blon, x1, y1);
            line(data, stride_, cw_, ch_, x0, y0, x1, y1, fg);
            disc(data, stride_, cw_, ch_, x1, y1, 3, fg);
        }
    }

    auto draw_magnet = [&](int sx, int sy, uint16_t fill, bool sel) {
        ring(data, stride_, cw_, ch_, sx, sy, sel ? 8 : 5, sel ? pack565(255, 255, 255) : fill);
        disc(data, stride_, cw_, ch_, sx, sy, sel ? 4 : 3, fill);
        line(data, stride_, cw_, ch_, sx, sy + (sel ? 4 : 3), sx, sy + (sel ? 10 : 8), fill);
    };

    // Landmarks
    if (layer_landmarks_) {
        for (size_t i = 0; i < pack_names_.size(); ++i) {
            int sx, sy;
            world_to_screen(pack_names_[i].lat, pack_names_[i].lon, sx, sy);
            const bool sel = selected_layer_ == 2 && selected_point_ == static_cast<int>(i);
            draw_magnet(sx, sy, pack565(180, 180, 255), sel);
        }
    }

    // Saved places
    if (layer_saved_) {
        for (size_t i = 0; i < places_.size(); ++i) {
            if (places_[i].pinned && layer_favorites_) continue; // favorites draw separately
            int sx, sy;
            world_to_screen(places_[i].lat, places_[i].lon, sx, sy);
            const bool sel = selected_layer_ == 0 && selected_point_ == static_cast<int>(i);
            draw_magnet(sx, sy, pack565(255, 200, 40), sel);
        }
    }

    // Favorites (pinned)
    if (layer_favorites_) {
        int idx = 0;
        for (size_t i = 0; i < places_.size(); ++i) {
            if (!places_[i].pinned) continue;
            int sx, sy;
            world_to_screen(places_[i].lat, places_[i].lon, sx, sy);
            const bool sel = selected_layer_ == 1 && selected_point_ == idx;
            draw_magnet(sx, sy, pack565(255, 80, 160), sel);
            ++idx;
        }
    }

    // Wardrive / Discovery library points
    if (discovery_mode_ || layer_wardrive_) {
        const lv_font_t* mark_font = icon_font_ ? icon_font_ : (small_font_ ? small_font_ : font_);
        int flat = 0;
        for (const auto& layer : layers_) {
            if (!layer.visible) continue;
            if (!discovery_mode_ && layer.id != "wardrive") continue;
            for (size_t pi = 0; pi < layer.points.size(); ++pi) {
                const auto& pt = layer.points[pi];
                int sx, sy;
                world_to_screen(pt.lat, pt.lon, sx, sy);
                const bool highlight =
                    discovery_mode_ && !discovery_highlight_id_.empty() && pt.id == discovery_highlight_id_;
                const bool sel =
                    selected_layer_ == 3 &&
                    selected_point_ == (discovery_mode_ ? flat : static_cast<int>(pi));
                uint32_t rgb = pt.color_rgb;
                if (highlight) rgb = 0xFFD60A; // yellow — selected library row
                const uint8_t r = static_cast<uint8_t>((rgb >> 16) & 0xff);
                const uint8_t g = static_cast<uint8_t>((rgb >> 8) & 0xff);
                const uint8_t b = static_cast<uint8_t>(rgb & 0xff);
                const uint16_t fill = pack565(r, g, b);
                if (discovery_mode_ && !pt.icon.empty() && mark_font) {
                    if (highlight || sel) ring(data, stride_, cw_, ch_, sx, sy, 9, pack565(255, 255, 255));
                    disc(data, stride_, cw_, ch_, sx, sy, 6, fill);
                    const int iw = utf8_text_width(mark_font, pt.icon);
                    const int ih = static_cast<int>(lv_font_get_line_height(mark_font));
                    draw_utf8_text(data, stride_, cw_, ch_, sx - iw / 2, sy - ih / 2, pt.icon, mark_font,
                                   pack565(255, 255, 255));
                } else {
                    draw_magnet(sx, sy, fill, highlight || sel);
                }
                if (discovery_mode_) ++flat;
            }
        }
    }

    // One name tooltip for the magnetized / selected point (never every marker).
    if (layer_names_) {
        const auto* tip = selected_layer_point();
        if (tip && !tip->label.empty()) {
            int sx = 0, sy = 0;
            world_to_screen(tip->lat, tip->lon, sx, sy);
            const lv_font_t* name_font = small_font_ ? small_font_ : font_;
            if (name_font && sx > 0 && sy > 0 && sx < cw_ && sy < ch_) {
                const uint16_t ink =
                    theme_ == Theme::Day ? pack565(20, 24, 28) : pack565(245, 245, 245);
                const uint16_t halo =
                    theme_ == Theme::Day ? pack565(240, 240, 240) : pack565(10, 12, 16);
                const std::string clipped =
                    utf8_ellipsis(name_font, tip->label, std::max(40, cw_ / 3));
                draw_utf8_text(data, stride_, cw_, ch_, sx + 8, sy - 4, clipped, name_font, halo);
                draw_utf8_text(data, stride_, cw_, ch_, sx + 7, sy - 5, clipped, name_font, ink);
            }
        }
    }

    // GPS marker (never plot a 0,0 "fix")
    const bool fix_real = have_last_fix_ &&
                          !(std::fabs(last_fix_lat_) < 0.05 && std::fabs(last_fix_lon_) < 0.05);
    if (fix_real && layer_gps_) {
        int sx, sy;
        world_to_screen(last_fix_lat_, last_fix_lon_, sx, sy);
        bool live = false;
        double hdop = -1, course = -1, speed = 0;
        if (gps_ && gps_->running()) {
            const auto st = gps_->state();
            live = st.valid && st.age_ms < 5000;
            hdop = st.hdop;
            course = st.course_deg;
            speed = st.speed_mps;
        }
        const uint16_t mc = live ? pack565(0, 220, 80) : pack565(140, 140, 140);
        if (hdop > 0) {
            const double mpp = tools::meters_per_pixel(last_fix_lat_, z);
            const int rad = std::clamp(static_cast<int>((hdop * 5.0) / mpp), 4, 40);
            ring(data, stride_, cw_, ch_, sx, sy, rad, pack565(0, 180, 100));
        }
        disc(data, stride_, cw_, ch_, sx, sy, 4, mc);
        if (live && speed >= 1.0 && course >= 0) {
            constexpr float kPi = 3.14159265f;
            const float rad = static_cast<float>(course) * kPi / 180.f;
            const int ax = sx + static_cast<int>(10 * std::sin(rad));
            const int ay = sy - static_cast<int>(10 * std::cos(rad));
            line(data, stride_, cw_, ch_, sx, sy, ax, ay, mc);
        }
    }

    // Crosshair — larger with outline for contrast on busy tiles
    const int cx = cw_ / 2, cy = ch_ / 2;
    constexpr int kCross = ui::px(12);
    const uint16_t outline = pack565(0, 0, 0);
    for (int t = -1; t <= 1; ++t) {
        line(data, stride_, cw_, ch_, cx - kCross, cy + t, cx + kCross, cy + t, outline);
        line(data, stride_, cw_, ch_, cx + t, cy - kCross, cx + t, cy + kCross, outline);
    }
    line(data, stride_, cw_, ch_, cx - kCross, cy, cx + kCross, cy, fg);
    line(data, stride_, cw_, ch_, cx, cy - kCross, cx, cy + kCross, fg);
    disc(data, stride_, cw_, ch_, cx, cy, 2, acc);

    // Scale bar: compact ruler (~20% of the view width).
    const double mpp = tools::meters_per_pixel(center_lat_, z);
    static constexpr double kNiceM[] = {5,    10,   20,   50,    100,   200,   500,   1000,
                                        2000, 5000, 10000, 20000, 50000, 100000};
    const double prefer_m = (cw_ * 0.20) * mpp;
    const double max_m = (cw_ - 28) * mpp * 0.45;
    double target = kNiceM[0];
    for (double n : kNiceM) {
        if (n > max_m) break;
        target = n;
        if (n >= prefer_m) break;
    }
    const int bar_w = std::clamp(static_cast<int>(std::lround(target / mpp)), 24, cw_ / 2);
    constexpr int kGlyphScale = 1;
    constexpr int kTextH = 7 * kGlyphScale;
    constexpr int kBarH = ui::px(3);
    constexpr int kTickH = ui::px(5);
    const std::string dist = format_distance(target);
    const int text_w = scale_text_width(dist.c_str(), kGlyphScale);
    const int plate_w = std::max(bar_w, text_w) + 6;
    const int plate_h = kTextH + kTickH + ui::px(5);
    const int px0 = 4;
    const int py0 = ch_ - plate_h - 2;
    const uint16_t plate = pack565(16, 18, 22);
    const uint16_t plate_edge = pack565(230, 230, 230);
    const uint16_t bar_fill = pack565(245, 245, 245);
    const uint16_t bar_ink = pack565(20, 22, 26);
    const uint16_t text_ink = pack565(245, 245, 245);
    fill_rect(data, stride_, cw_, ch_, px0, py0, px0 + plate_w, py0 + plate_h, plate);
    line(data, stride_, cw_, ch_, px0, py0, px0 + plate_w, py0, plate_edge);
    line(data, stride_, cw_, ch_, px0, py0 + plate_h, px0 + plate_w, py0 + plate_h, plate_edge);
    line(data, stride_, cw_, ch_, px0, py0, px0, py0 + plate_h, plate_edge);
    line(data, stride_, cw_, ch_, px0 + plate_w, py0, px0 + plate_w, py0 + plate_h, plate_edge);
    const int tx = px0 + 3;
    const int ty = py0 + 2;
    draw_scale_text(data, stride_, cw_, ch_, tx, ty, dist.c_str(), text_ink, kGlyphScale);
    const int bx = px0 + 3;
    const int by = py0 + plate_h - 3 - kBarH / 2;
    fill_rect(data, stride_, cw_, ch_, bx - 1, by - kBarH / 2 - 1, bx + bar_w + 1, by + kBarH / 2 + 1,
              bar_ink);
    fill_rect(data, stride_, cw_, ch_, bx, by - kBarH / 2, bx + bar_w, by + kBarH / 2, bar_fill);
    fill_rect(data, stride_, cw_, ch_, bx - 1, by - kTickH / 2, bx + 1, by + kTickH / 2, bar_fill);
    fill_rect(data, stride_, cw_, ch_, bx + bar_w - 1, by - kTickH / 2, bx + bar_w + 1, by + kTickH / 2,
              bar_fill);
    fill_rect(data, stride_, cw_, ch_, bx, by - kTickH / 2 + 1, bx, by + kTickH / 2 - 1, bar_ink);
    fill_rect(data, stride_, cw_, ch_, bx + bar_w, by - kTickH / 2 + 1, bx + bar_w, by + kTickH / 2 - 1,
              bar_ink);

    auto ensure_lbl = [&](lv_obj_t*& lbl, lv_align_t al, int xoff, int yoff) {
        if (!lbl || !lv_obj_is_valid(lbl)) {
            lbl = lv_label_create(content());
            lv_obj_set_style_text_font(lbl, small_font_ ? small_font_ : KVX_FONT(12), 0);
            lv_obj_set_style_bg_opa(lbl, LV_OPA_50, 0);
            lv_obj_set_style_bg_color(lbl, lv_color_hex(0x000000), 0);
            lv_obj_set_style_pad_hor(lbl, ui::px(2), 0);
        }
        lv_obj_set_style_text_color(lbl, lv_color_make(fg_r, fg_g, fg_b), 0);
        lv_obj_align(lbl, al, xoff, yoff);
        if (panel_ == Panel::Map) lv_obj_clear_flag(lbl, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(lbl, LV_OBJ_FLAG_HIDDEN);
    };
    ensure_lbl(coord_lbl_, LV_ALIGN_TOP_LEFT, 4, 2);
    {
        char buf[96];
        const char* net = resolver_.any_online_on_screen() ? " NET" : ""; // i18n-ignore: name
        std::snprintf(buf, sizeof(buf), "z%d%s  %s", zoom_, net, // i18n-ignore: no words
                      format_coords(center_lat_, center_lon_).c_str());
        std::string text = buf;
        if (ui::kLarge) { // where am I: recomputed only after the centre moves ~200 m
            if (std::fabs(center_lat_ - where_lat_) + std::fabs(center_lon_ - where_lon_) > 0.002) {
                where_text_ = where_from_tiles();
                where_lat_ = center_lat_;
                where_lon_ = center_lon_;
            }
            if (!where_text_.empty()) text += "\n" + where_text_;
        }
        if (measure_have_a_) {
            const double blat = measure_armed_ ? center_lat_ : measure_blat_;
            const double blon = measure_armed_ ? center_lon_ : measure_blon_;
            text += "\n" + sfmt(tr("Distance: %s"),
                                format_distance(tools::map_haversine_m(measure_alat_, measure_alon_, blat, blon)).c_str());
        }
        lv_label_set_text(coord_lbl_, text.c_str());
    }
    if (status_lbl_) lv_obj_add_flag(status_lbl_, LV_OBJ_FLAG_HIDDEN);
    ensure_lbl(attr_lbl_, LV_ALIGN_BOTTOM_RIGHT, -4, -2);
    lv_label_set_text(attr_lbl_, "© OpenStreetMap © Protomaps"); // i18n-ignore: name

    if (any_missing && !resolver_.has_packs()) {
        // message already in onboarding
    } else if (any_missing && !resolver_.online_enabled()) {
        // leave checker tiles; toast once would be noisy
    }

    lv_obj_invalidate(canvas_);
    (void)any_missing;
}

void MapScreen::request_visible_tiles() {
    if (!resolver_.online_enabled()) return;
    double cpx = 0, cpy = 0;
    tools::lonlat_to_pixel(center_lon_, center_lat_, zoom_, cpx, cpy);
    const double origin_x = cpx - cw_ / 2.0;
    const double origin_y = cpy - ch_ / 2.0;
    const int tx0 = static_cast<int>(std::floor(origin_x / kTile));
    const int ty0 = static_cast<int>(std::floor(origin_y / kTile));
    const int tx1 = static_cast<int>(std::floor((origin_x + cw_) / kTile));
    const int ty1 = static_cast<int>(std::floor((origin_y + ch_) / kTile));
    std::lock_guard<std::mutex> lock(fetch_mu_);
    fetch_queue_.clear();
    for (int ty = ty0; ty <= ty1; ++ty) {
        for (int tx = tx0; tx <= tx1; ++tx) {
            tools::MapTileKey key{zoom_, tx, ty};
            bool need = false;
            (void)resolver_.resolve(key, &need);
            if (need) fetch_queue_.push_back(key);
        }
    }
}

void MapScreen::fetch_loop() {
    tools::PmtilesArchive arch;
    arch.set_range_fn([this](uint64_t start, uint64_t end, std::vector<uint8_t>& out, std::string& error) {
        if (fetch_stop_.load()) {
            error = "stopped";
            return false;
        }
        const auto resp = platform::map_gateway().fetch_pmtiles_range(static_cast<int64_t>(start),
                                                                     static_cast<int64_t>(end));
        if (resp.status != 200 && resp.status != 206) {
            error = resp.error.empty() ? ("http " + std::to_string(resp.status)) : resp.error; // i18n-ignore: error
            return false;
        }
        out.assign(resp.body.begin(), resp.body.end());
        return true;
    });
    bool arch_ok = false;
    while (!fetch_stop_) {
        tools::MapTileKey key{};
        bool have = false;
        {
            std::lock_guard<std::mutex> lock(fetch_mu_);
            if (!fetch_queue_.empty()) {
                key = fetch_queue_.front();
                fetch_queue_.erase(fetch_queue_.begin());
                have = true;
            }
        }
        if (!have) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }
        bool need = false;
        (void)resolver_.resolve(key, &need);
        if (!need) continue;
        if (!arch_ok) {
            std::string err;
            arch_ok = arch.open(err);
            if (!arch_ok) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                continue;
            }
        }
        std::vector<uint8_t> mvt;
        std::string err;
        // Store compressed blob for peek cache: locate + raw range.
        uint64_t off = 0;
        uint32_t len = 0;
        if (!arch.locate_tile(key.z, key.x, key.y, off, len, err)) continue;
        if (fetch_stop_.load()) continue;
        const auto resp = platform::map_gateway().fetch_pmtiles_range(static_cast<int64_t>(off),
                                                                     static_cast<int64_t>(off + len - 1));
        if ((resp.status == 200 || resp.status == 206) && !resp.body.empty()) {
            std::vector<uint8_t> blob(resp.body.begin(), resp.body.end());
            resolver_.store_online_tile(key, blob);
            need_redraw_ = true;
        } else if (platform::map_gateway().online_tiles_blocked()) {
            need_redraw_ = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

void MapScreen::on_canvas_touch(lv_event_t* e) {
    auto* self = static_cast<MapScreen*>(lv_event_get_user_data(e));
    auto* indev = lv_indev_active();
    if (!self || !indev || self->context_menu_open()) return;
    lv_point_t p{};
    double px = 0, py = 0;
    tools::lonlat_to_pixel(self->center_lon_, self->center_lat_, self->zoom_, px, py);
    if (lv_event_get_code(e) == LV_EVENT_DOUBLE_CLICKED) {
        // Centre on the tapped point, then zoom in.
        lv_indev_get_point(indev, &p);
        lv_area_t a;
        lv_obj_get_coords(self->canvas_, &a);
        px += p.x - a.x1 - self->cw_ / 2.0;
        py += p.y - a.y1 - self->ch_ / 2.0;
    } else {
        lv_indev_get_vect(indev, &p);
        if (p.x == 0 && p.y == 0) return;
        px -= p.x; // the map follows the finger
        py -= p.y;
    }
    tools::pixel_to_lonlat(px, py, self->zoom_, self->center_lon_, self->center_lat_);
    self->center_lat_ = std::clamp(self->center_lat_, -85.0, 85.0);
    self->follow_ = false;
    self->shown_ms_ = 0;
    self->last_move_ms_ = lv_tick_get();
    self->need_redraw_ = true;
    if (lv_event_get_code(e) == LV_EVENT_DOUBLE_CLICKED) self->zoom_by(1);
}

void MapScreen::pan(int dx, int dy, bool accelerate) {
    follow_ = false;
    shown_ms_ = 0; // user moved — opening Enter is no longer pending
    last_move_ms_ = lv_tick_get();
    // Held / key-repeat pans arrive <320 ms apart — free move, no snap lock.
    const bool holding = accelerate && last_pan_ms_ != 0 && lv_tick_elaps(last_pan_ms_) < 320;
    // A tap is one short step. Arrow hold repeats (~55 ms after 280 ms); that ramps once.
    if (holding) pan_accel_ = std::min(pan_accel_ + 1, 2);
    else pan_accel_ = 1;
    last_pan_ms_ = lv_tick_get();
    const double mpp = tools::meters_per_pixel(center_lat_, zoom_);
    // 6 px was 2% of the 320 px Cardputer map; on the 720 px panel use the same share of the width.
    const double step = (ui::kLarge ? cw_ / 36.0 : 6.0) * pan_accel_ * mpp;
    // Approximate: x = lon, y = lat inverted
    const double dlon = (dx * step) / (111320.0 * std::cos(center_lat_ * 3.14159265 / 180.0));
    const double dlat = -(dy * step) / 110540.0;
    center_lon_ = std::clamp(center_lon_ + dlon, -180.0, 180.0);
    center_lat_ = std::clamp(center_lat_ + dlat, -85.0, 85.0);
    magnet_select(true, /*allow_snap=*/!holding);
    need_redraw_ = true;
}

void MapScreen::zoom_by(int delta) {
    shown_ms_ = 0;
    last_move_ms_ = lv_tick_get();
    // z16–z17 overzoom from z15 tiles (Protomaps source max is kMapSourceMaxZoom).
    int next = std::clamp(zoom_ + delta, 0, platform::map_limits::kMapMaxZoom);
    if (next == zoom_) return;
    zoom_ = next;
    magnet_select(true, /*allow_snap=*/false);
    need_redraw_ = true;
}

void MapScreen::start_measure() {
    measure_armed_ = true;
    measure_have_a_ = false;
    measure_blat_ = measure_blon_ = 0;
    need_redraw_ = true;
    show_toast(tr("Measure: Enter marks point A"));
}

void MapScreen::recenter_follow() {
    if (have_last_fix_) {
        center_lat_ = last_fix_lat_;
        center_lon_ = last_fix_lon_;
        follow_ = true;
        need_redraw_ = true;
        show_toast(tr("Follow on"));
    } else {
        show_toast(tr("No GPS fix"));
    }
}

void MapScreen::save_place_at_crosshair() {
    save_name_.clear();
    save_notes_.clear();
    save_cat_ = 5;
    save_field_ = 0;
    double lat = center_lat_, lon = center_lon_;
    if (follow_ && have_last_fix_) {
        lat = last_fix_lat_;
        lon = last_fix_lon_;
    }
    const auto nearest = tools::map_nearest_place_name(pack_names_, lat, lon);
    if (!nearest.empty()) save_name_ = nearest;
    typing_buf_ = save_name_;
    push_panel(Panel::SavePlace);
}

std::array<view::widgets::ActionSlot, 5> MapScreen::nav_actions() {
    using Slot = view::widgets::ActionSlot;
    if (panel_ == Panel::Settings) {
        return {Slot{view::ICON_ARROW_BACK, [this] { pop_panel(); }, trc("action bar", "Back")},
                Slot{view::ICON_CARET_UP,
                     [this] {
                         settings_sel_ = (settings_sel_ + 3) % 4;
                         rebuild_panel_ui();
                     }},
                Slot{view::ICON_CHECK,
                     [this] {
                         // Same as Enter / C: cycle the selected setting.
                         handle_key(LV_KEY_ENTER);
                     }},
                Slot{view::ICON_CARET_DOWN,
                     [this] {
                         settings_sel_ = (settings_sel_ + 1) % 4;
                         rebuild_panel_ui();
                     }},
                Slot{nullptr, nullptr, nullptr}};
    }
    if (panel_ != Panel::Map) {
        return {Slot{view::ICON_ARROW_BACK, [this] { pop_panel(); }, trc("action bar", "Back")},
                Slot{nullptr, nullptr, nullptr},
                Slot{nullptr, nullptr, nullptr},
                Slot{nullptr, nullptr, nullptr},
                Slot{nullptr, nullptr, nullptr}};
    }
    return {Slot{view::ICON_ARROW_BACK, [this] { pop_panel(); }, trc("action bar", "Back")},
            Slot{view::ICON_MAGNIFYING_GLASS, [this] { zoom_by(-1); }, ui::kLarge ? "-" : nullptr}, // i18n-ignore: symbol
            Slot{view::ICON_COMPASS, [this] { recenter_follow(); }, follow_ ? trc("action bar", "Free") : trc("action bar", "Fol")},
            Slot{view::ICON_MAGNIFYING_GLASS, [this] { zoom_by(1); }, ui::kLarge ? "+" : nullptr}, // i18n-ignore: symbol
            Slot{view::ICON_OPTION, [this] { open_context(); }, trc("action bar", "Menu")}};
}

const char* MapScreen::typing_hint() const {
    // i18n: max 264 px at 11
    if (panel_ == Panel::Search) return tr("type  arrows=pick  Enter");
    if (panel_ == Panel::Goto || panel_ == Panel::SavePlace) return tr("type + Enter");
    if (panel_ == Panel::Places || panel_ == Panel::Packs) return tr("filter");
    // i18n: max 264 px at 11
    if (panel_ == Panel::Settings) return ui::kLarge ? tr("arrows: row / change") : tr("F/X row  Z/C change");
    return nullptr;
}

bool MapScreen::handle_long_key(uint32_t key) {
    if (panel_ != Panel::Map) return false;
    if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
        pan(0, -1, true);
        return true;
    }
    if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
        pan(0, 1, true);
        return true;
    }
    if (key == LV_KEY_LEFT || ui::cp_arrow(key, 'z')) {
        pan(-1, 0, true);
        return true;
    }
    if (key == LV_KEY_RIGHT || ui::cp_arrow(key, 'c')) {
        pan(1, 0, true);
        return true;
    }
    return false;
}

// Nearest neighbourhood (z13 tiles) and city (z10 tiles) to the crosshair, from the basemap's own
// place labels, so the name is known even when the label itself is off screen.
std::string MapScreen::where_from_tiles() {
    // hood: nearest neighbourhood. City: the most important locality (lowest min_zoom) within
    // ~1.5 tiles, nearest first on ties, so a suburb label next to the crosshair loses to the city.
    auto nearest = [this](int z, bool hood) {
        double px = 0, py = 0;
        tools::lonlat_to_pixel(center_lon_, center_lat_, z, px, py);
        const int tx = static_cast<int>(std::floor(px / kTile));
        const int ty = static_cast<int>(std::floor(py / kTile));
        std::string best;
        double best_d = 1e18;
        int best_mz = 1 << 20;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                bool need = false;
                const auto tile = resolver_.resolve({z, tx + dx, ty + dy}, &need);
                for (const auto& L : tile.labels) {
                    const bool ok = hood ? (L.kind == "place:neighbourhood" || L.kind == "place:macrohood")
                                         : L.kind == "place:locality";
                    if (!ok) continue;
                    const double ex = (tx + dx) * kTile + L.tile_x - px;
                    const double ey = (ty + dy) * kTile + L.tile_y - py;
                    const double d = ex * ex + ey * ey;
                    const int mz = hood ? 0 : L.min_zoom;
                    if (!hood && d > 1.5 * kTile * 1.5 * kTile) continue;
                    if (mz < best_mz || (mz == best_mz && d < best_d)) {
                        best_mz = mz;
                        best_d = d;
                        best = L.name;
                    }
                }
            }
        }
        return best;
    };
    const std::string city = nearest(10, false);
    const std::string hood = zoom_ >= 12 ? nearest(13, true) : std::string{};
    if (hood.empty() || hood == city) return city;
    return city.empty() ? hood : hood + " \xC2\xB7 " + city; // middle dot
}

void MapScreen::open_context() {
    std::vector<view::widgets::ContextAction> acts;
    // i18n: max 168 px at 14
    acts.push_back({tr("Search location"), nullptr, [this] { open_search(); }});
    // i18n: max 168 px at 14
    acts.push_back({tr("Saved places"), nullptr, [this] { push_panel(Panel::Places); }});
    if (ui::kLarge) { // S is WASD panning there
        // i18n: max 168 px at 14
        acts.push_back({tr("Save place here"), nullptr, [this] { save_place_at_crosshair(); }});
    }
    // i18n: max 168 px at 14
    acts.push_back({tr("Map packs"), nullptr, [this] {
                        typing_buf_.clear();
                        rebuild_pack_rows();
                        push_panel(Panel::Packs);
                    }});
    // i18n: max 168 px at 14
    acts.push_back({tr("GPS status"), nullptr, [this] { push_panel(Panel::Gps); }});
    // i18n: max 168 px at 14
    acts.push_back({tr("Go to coords"), nullptr, [this] {
                        typing_buf_.clear();
                        push_panel(Panel::Goto);
                    }});
    // i18n: max 168 px at 14
    acts.push_back({tr("Measure"), nullptr, [this] {
                        start_measure();
                    }});
    // i18n: max 168 px at 14
    acts.push_back({tracking_ ? tr("Stop track") : tr("Start track"), nullptr, [this] {
                        tracking_ = !tracking_;
                        if (tracking_) track_.clear();
                        if (!tracking_ && track_.size() >= 2) {
                            char name[64];
                            std::snprintf(name, sizeof(name), "%lld_map_track.gpx",
                                          static_cast<long long>(std::time(nullptr)));
                            const auto path = (fs::path(tools::maps_tracks_dir()) / name).string();
                            // One toast: a second one replaced "saved", and a failed save was never reported.
                            show_toast(tools::map_track_save_gpx(path, track_) ? tr("Track saved")
                                                                               : tr("Track save failed"));
                            return;
                        }
                        show_toast(tracking_ ? tr("Recording track") : tr("Track stopped"));
                    }});
    // i18n: max 168 px at 14
    acts.push_back({layer_wardrive_ ? tr("Hide wardrive") : tr("Show wardrive"), nullptr, [this] {
                        layer_wardrive_ = !layer_wardrive_;
                        refresh_layers();
                        selected_layer_ = selected_point_ = -1;
                        need_redraw_ = true;
                        show_toast(layer_wardrive_ ? tr("Wardrive on") : tr("Wardrive off"));
                    }});
    // i18n: max 168 px at 14
    acts.push_back({tr("Layers"), nullptr, [this] { open_layers_menu(); }});
    if (!platform::kDevice.has_cap_power_rails) { // USB GPS boards: pick the receiver here
        // i18n: max 168 px at 14
        acts.push_back({tr("GPS source"), view::ICON_CH_GPS, [this] {
                            open_context_menu(tr("GPS source"), view::widgets::gps_source_actions([this] {
                                                  stop_gps();
                                                  start_gps();
                                                  show_toast(tr("GPS reconnecting…"));
                                              }));
                        }});
    }
    // i18n: max 168 px at 14
    acts.push_back({tr("Settings"), nullptr, [this] { push_panel(Panel::Settings); }});
    // i18n: max 168 px at 14
    acts.push_back({tr("Storage"), nullptr, [this] { push_panel(Panel::Storage); }});
    open_context_menu(tr("Map"), std::move(acts));
}

void MapScreen::rebuild_panel_ui() {
    if (!overlay_) return;
    lv_obj_clean(overlay_);
    auto* font = font_ ? font_ : KVX_FONT(12);
    auto* small = small_font_ ? small_font_ : font;
    auto add_line = [&](const std::string& t, int y, bool large = false) {
        auto* l = lv_label_create(overlay_);
        lv_obj_set_style_text_font(l, large || ui::kLarge ? font : small, 0); // large panel: readable size
        lv_obj_set_style_text_color(l, lv_color_hex(0xe6e6e6), 0);
        if (i18n::is_rtl()) lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
        view::set_label_text(l, t.c_str());
        lv_obj_set_pos(l, ui::px(6), y);
        lv_obj_set_width(l, cw_ - ui::px(12));
        lv_label_set_long_mode(l, large ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_CLIP);
        return l;
    };

    if (panel_ == Panel::Onboarding) {
        add_line(tr("Offline Map"), ui::px(8));
        // D pans (WASD) on the large keyboard: the packs list is in the Tab menu there.
        add_line(ui::kLarge ? tr("Tab > Map packs: continents/countries") : tr("D opens continents/countries"), ui::px(28));
        add_line(tr("Enter downloads a region"), ui::px(48));
        add_line(tr("Online peeks fill as you pan"), ui::px(66));
        add_line(tr("Esc back"), ui::px(100));
        return;
    }
    if (panel_ == Panel::Packs) {
        const auto tk = tokens();
        std::vector<int> vis;
        vis.reserve(pack_rows_.size());
        for (size_t i = 0; i < pack_rows_.size(); ++i)
            if (tools::map_catalog_match(pack_rows_[i].entry, typing_buf_)) vis.push_back(static_cast<int>(i));
        if (vis.empty())
            pack_sel_ = 0;
        else if (std::find(vis.begin(), vis.end(), pack_sel_) == vis.end())
            pack_sel_ = vis.front();
        int vis_i = 0;
        for (size_t i = 0; i < vis.size(); ++i)
            if (vis[i] == pack_sel_) vis_i = static_cast<int>(i);

        constexpr int kRowH = ui::px(16);
        const int list_top = ui::px(16);
        const int list_bottom = ch_ - ui::px(16);
        const int rows_fit = std::max(1, (list_bottom - list_top) / kRowH);
        int start = 0;
        if (static_cast<int>(vis.size()) > rows_fit) {
            start = vis_i - rows_fit / 2;
            if (start < 0) start = 0;
            if (start + rows_fit > static_cast<int>(vis.size())) start = static_cast<int>(vis.size()) - rows_fit;
        }

        const int name_w = std::max(ui::px(80), cw_ - ui::px(168)); // columns scale with the font
        auto place = [&](const char* text, int x, int y, int w, lv_color_t color, lv_text_align_t align) {
            auto* l = lv_label_create(overlay_);
            lv_obj_set_style_text_font(l, small, 0);
            lv_obj_set_style_text_color(l, color, 0);
            lv_obj_set_style_text_align(l, align, 0);
            lv_obj_set_width(l, w);
            lv_obj_set_height(l, lv_font_get_line_height(small)); // one line: without it long text wraps over the next row
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
            view::set_label_text(l, text);
            lv_obj_set_pos(l, x, y);
        };
        place(tr("Name"), 6, 0, name_w, tk.ink_dim, LV_TEXT_ALIGN_LEFT);
        place("MB", 6 + name_w, 0, ui::px(36), tk.ink_dim, LV_TEXT_ALIGN_RIGHT); // i18n-ignore: name
        place(tr("Lat"), 6 + name_w + ui::px(38), 0, ui::px(52), tk.ink_dim, LV_TEXT_ALIGN_RIGHT);
        place(tr("Lon"), 6 + name_w + ui::px(92), 0, ui::px(58), tk.ink_dim, LV_TEXT_ALIGN_RIGHT);

        for (int r = 0; r < rows_fit && start + r < static_cast<int>(vis.size()); ++r) {
            const int idx = vis[static_cast<size_t>(start + r)];
            const auto& row = pack_rows_[static_cast<size_t>(idx)];
            const bool sel = idx == pack_sel_;
            const int y = list_top + r * kRowH;
            if (sel) {
                auto* bar = lv_obj_create(overlay_);
                lv_obj_set_size(bar, cw_ - ui::px(4), kRowH);
                lv_obj_set_pos(bar, ui::px(2), y);
                lv_obj_set_style_bg_color(bar, tk.surface_sel, 0);
                lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
                lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_LEFT, 0);
                lv_obj_set_style_border_width(bar, ui::px(2), 0);
                lv_obj_set_style_border_color(bar, tk.accent, 0);
                lv_obj_set_style_pad_all(bar, 0, 0);
                lv_obj_set_style_radius(bar, 0, 0);
                lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
            }
            const double lat = (row.entry.south + row.entry.north) / 2.0;
            const double lon = (row.entry.west + row.entry.east) / 2.0;
            const int64_t bytes =
                row.installed ? row.installed_bytes : row.entry.approx_bytes;
            const double mb = bytes / (1024.0 * 1024.0);
            const lv_color_t ink = sel && !ui::kLarge ? tk.accent : tk.ink; // green on grey is unreadable
            std::string name = (row.installed ? "* " : "") + row.entry.name;
            char mb_s[12], lat_s[12], lon_s[12];
            if (bytes <= 0)
                std::snprintf(mb_s, sizeof(mb_s), "-");
            else if (mb < 10.0)
                std::snprintf(mb_s, sizeof(mb_s), "%.1f", mb);
            else
                std::snprintf(mb_s, sizeof(mb_s), "%.0f", mb);
            std::snprintf(lat_s, sizeof(lat_s), "%.1f", lat);
            std::snprintf(lon_s, sizeof(lon_s), "%.1f", lon);
            place(name.c_str(), 6, y, name_w, ink, LV_TEXT_ALIGN_LEFT);
            place(mb_s, 6 + name_w, y, ui::px(36), ink, LV_TEXT_ALIGN_RIGHT);
            place(lat_s, 6 + name_w + ui::px(38), y, ui::px(52), ink, LV_TEXT_ALIGN_RIGHT);
            place(lon_s, 6 + name_w + ui::px(92), y, ui::px(58), ink, LV_TEXT_ALIGN_RIGHT);
        }
        if (vis.empty()) add_line(tr("No maps match"), list_top);
        auto* foot = lv_label_create(overlay_);
        lv_obj_set_style_text_font(foot, small, 0);
        lv_obj_set_style_text_color(foot, tk.ink, 0);
        std::string filter;
        if (pack_job_thr_.joinable()) {
            const PackJobPhase ph = pack_job_phase_.load();
            if (ph == PackJobPhase::Sizing) filter = tr("Sizing… Enter opens progress");
            else if (ph == PackJobPhase::Downloading) filter = tr("Downloading… Enter opens progress");
            else filter = tr("Job running… Enter opens progress");
        } else {
            filter = typing_buf_.empty() ? tr("Type to filter  * = installed") : ("> " + typing_buf_);
        }
        lv_obj_set_width(foot, cw_ - ui::px(8));
        lv_label_set_long_mode(foot, LV_LABEL_LONG_DOT);
        view::set_label_text(foot, filter.c_str());
        lv_obj_set_pos(foot, ui::px(4), ch_ - ui::px(14));
        return;
    }
    if (panel_ == Panel::Places) {
        add_line(tr("Places  Enter=detail  Del=rm"), ui::px(4));
        std::vector<size_t> order;
        for (size_t i = 0; i < places_.size(); ++i) {
            if (!place_filter_.empty()) {
                std::string n = places_[i].name;
                for (char& c : n)
                    if (c >= 'A' && c <= 'Z') c += 32;
                std::string f = place_filter_;
                for (char& c : f)
                    if (c >= 'A' && c <= 'Z') c += 32;
                if (n.find(f) == std::string::npos) continue;
            }
            order.push_back(i);
        }
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            if (place_sort_ == 1 && have_last_fix_) {
                return tools::map_haversine_m(last_fix_lat_, last_fix_lon_, places_[a].lat, places_[a].lon) <
                       tools::map_haversine_m(last_fix_lat_, last_fix_lon_, places_[b].lat, places_[b].lon);
            }
            if (place_sort_ == 2) return places_[a].updated > places_[b].updated;
            return places_[a].name < places_[b].name;
        });
        if (place_sel_ >= static_cast<int>(order.size())) place_sel_ = 0;
        int y = ui::px(22);
        for (size_t oi = 0; oi < order.size() && y < ch_ - 20; ++oi) {
            const auto& p = places_[order[oi]];
            char buf[96];
            std::snprintf(buf, sizeof(buf), "%s%s%s", (int)oi == place_sel_ ? "> " : "  ",
                          p.pinned ? "*" : "", p.name.c_str());
            add_line(buf, y);
            y += ui::px(16);
        }
        if (order.empty()) add_line(ui::kLarge ? tr("(no places — Tab on map: Save place here)") : tr("(no places — S on map)"), ui::px(22));
        return;
    }
    if (panel_ == Panel::PlaceDetail && detail_place_ >= 0 &&
        detail_place_ < static_cast<int>(places_.size())) {
        const auto& p = places_[static_cast<size_t>(detail_place_)];
        add_line(p.name, ui::px(4));
        add_line(std::string(trc("map place", tools::map_place_category_name(p.category))) + "  " + format_coords(p.lat, p.lon),
                 ui::px(22));
        if (have_last_fix_) {
            const double d = tools::map_haversine_m(last_fix_lat_, last_fix_lon_, p.lat, p.lon);
            const double b = tools::map_bearing_deg(last_fix_lat_, last_fix_lon_, p.lat, p.lon);
            add_line(sfmt(tr("%s  bearing %.0f°"), format_distance(d).c_str(), b), ui::px(40));
        }
        add_line(p.notes.empty() ? tr("(no notes)") : p.notes, ui::px(58));
        add_line(tr("Enter=show  P=pin  Del=delete"), ui::px(100));
        return;
    }
    if (panel_ == Panel::Gps) {
        add_line(tr("GPS status"), ui::px(4));
        if (!gps_started_ || !gps_) {
            add_line(tr("No GPS / desktop"), ui::px(24));
            add_line(tr("Port/baud: GPS > Config"), ui::px(44));
        } else {
            const auto st = gps_->state();
            // HDOP below 0 means "no value yet"; showing -1.0 looked like a reading.
            const std::string hdop = st.hdop < 0 ? std::string("-") : sfmt("%.1f", st.hdop);
            add_line(sfmt(tr("Fix %s  sats %d/%d  HDOP %s"), tr(fix_mode_str(st.fix_mode)), st.sats,
                          st.sats_in_view, hdop.c_str()),
                     ui::px(22));
            if (st.valid) {
                add_line(format_coords(st.lat, st.lon), ui::px(40));
                add_line(sfmt(tr("alt %.0fm  %.1f m/s  course %.0f"), st.alt_m, st.speed_mps, st.course_deg), ui::px(58));
                add_line(sfmt(tr("UTC %s  age %u ms"), st.time_utc.c_str(), st.age_ms), ui::px(76));
            } else if (have_last_fix_) {
                add_line(tr("Last known (grey on map):"), ui::px(40));
                add_line(format_coords(last_fix_lat_, last_fix_lon_), ui::px(58));
            } else {
                add_line(st.last_error.empty() ? tr("Waiting for fix…") : st.last_error, ui::px(40));
            }
            add_line(tr("Port/baud: GPS > Config"), ui::px(100));
        }
        return;
    }
    if (panel_ == Panel::Settings) {
        const auto tok = tokens();
        auto* list = view::make_list(overlay_, 0);
        lv_obj_set_size(list, cw_, ch_);
        lv_obj_set_pos(list, 0, 0);
        lv_obj_set_style_base_dir(list, view::language_dir(), 0);
        const lv_font_t* f = font_ ? font_ : KVX_FONT(12);
        const char* theme_s =
            theme_ == Theme::Day ? tr("day") : theme_ == Theme::Contrast ? tr("contrast") : tr("night");
        const char* units_s = units_ == Units::Imperial ? tr("imperial") : tr("metric");
        const char* coord_s = coord_fmt_ == CoordFmt::Dms ? tr("dms") : tr("decimal");
        const char* online_s =
            online_ == OnlineMode::Off ? tr("off") : online_ == OnlineMode::Always ? tr("always") : "wifi";
        std::vector<lv_obj_t*> rows;
        rows.push_back(view::make_list_row(list, sfmt(tr("Theme:  %s"), theme_s).c_str(), nullptr, f, nullptr, tok));
        rows.push_back(view::make_list_row(list, sfmt(tr("Units:  %s"), units_s).c_str(), nullptr, f, nullptr, tok));
        rows.push_back(view::make_list_row(list, sfmt(tr("Coords:  %s"), coord_s).c_str(), nullptr, f, nullptr, tok));
        rows.push_back(view::make_list_row(list, sfmt(tr("Online:  %s"), online_s).c_str(), nullptr, f, nullptr, tok));
        if (settings_sel_ < 0) settings_sel_ = 0;
        if (settings_sel_ >= static_cast<int>(rows.size()))
            settings_sel_ = static_cast<int>(rows.size()) - 1;
        for (size_t i = 0; i < rows.size(); ++i)
            view::apply_row_state(rows[i], static_cast<int>(i) == settings_sel_, tok);
        if (!rows.empty()) lv_obj_scroll_to_view(rows[static_cast<size_t>(settings_sel_)], LV_ANIM_OFF);
        return;
    }
    if (panel_ == Panel::Goto) {
        add_line(tr("Go to coordinates"), ui::px(8));
        add_line(tr("decimal or DMS, Enter"), ui::px(28));
        add_line(typing_buf_.empty() ? "_" : typing_buf_, ui::px(52));
        return;
    }
    if (panel_ == Panel::Search) {
        // Packs/wardrive-style table: columns + windowed scroll around selection.
        const auto tk = tokens();
        constexpr int kRowH = ui::px(16);
        const int list_top = ui::px(16);
        const int list_bottom = ch_ - ui::px(16);
        const int rows_fit = std::max(1, (list_bottom - list_top) / kRowH);
        int start = 0;
        if (static_cast<int>(search_hits_.size()) > rows_fit) {
            start = search_sel_ - rows_fit / 2;
            if (start < 0) start = 0;
            if (start + rows_fit > static_cast<int>(search_hits_.size()))
                start = static_cast<int>(search_hits_.size()) - rows_fit;
        }

        constexpr int kKindW = ui::px(44);
        constexpr int kCityW = ui::px(96);
        const int name_w = std::max(64, cw_ - 12 - kKindW - kCityW - 8);
        const int kind_x = ui::px(6) + name_w + ui::px(2);
        const int city_x = kind_x + kKindW + ui::px(2);
        auto place = [&](const char* text, int x, int y, int w, lv_color_t color, lv_text_align_t align) {
            auto* l = lv_label_create(overlay_);
            lv_obj_set_style_text_font(l, small, 0);
            lv_obj_set_style_text_color(l, color, 0);
            lv_obj_set_style_text_align(l, align, 0);
            lv_obj_set_width(l, w);
            lv_obj_set_height(l, lv_font_get_line_height(small)); // one line: without it long text wraps over the next row
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
            view::set_label_text(l, text);
            lv_obj_set_pos(l, x, y);
        };
        place(tr("Name"), 6, 0, name_w, tk.ink_dim, LV_TEXT_ALIGN_LEFT);
        place(tr("Kind"), kind_x, 0, kKindW, tk.ink_dim, LV_TEXT_ALIGN_LEFT);
        place(tr("City"), city_x, 0, kCityW, tk.ink_dim, LV_TEXT_ALIGN_LEFT);

        if (search_hits_.empty()) {
            const char* empty =
                typing_buf_.empty()
                    ? tr("city, street, saved…")
                    : (typing_buf_.size() >= 3 && online_ != OnlineMode::Off ? tr("Enter = online search")
                                                                            : tr("(no matches)"));
            place(empty, 6, list_top, cw_ - 12, tk.ink, LV_TEXT_ALIGN_LEFT);
        } else {
            for (int r = 0; r < rows_fit && start + r < static_cast<int>(search_hits_.size()); ++r) {
                const int idx = start + r;
                const auto& h = search_hits_[static_cast<size_t>(idx)];
                const bool sel = idx == search_sel_;
                const int y = list_top + r * kRowH;
                if (sel) {
                    auto* bar = lv_obj_create(overlay_);
                    lv_obj_set_size(bar, cw_ - ui::px(4), kRowH);
                    lv_obj_set_pos(bar, ui::px(2), y);
                    lv_obj_set_style_bg_color(bar, tk.surface_sel, 0);
                    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
                    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_LEFT, 0);
                    lv_obj_set_style_border_width(bar, ui::px(2), 0);
                    lv_obj_set_style_border_color(bar, tk.accent, 0);
                    lv_obj_set_style_pad_all(bar, 0, 0);
                    lv_obj_set_style_radius(bar, 0, 0);
                    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
                }
                const lv_color_t ink = sel && !ui::kLarge ? tk.accent : tk.ink; // green on grey is unreadable
                // Shorten poi:hospital → hospital for the Kind column.
                std::string kind = h.kind;
                if (kind.rfind("poi:", 0) == 0) kind = kind.substr(4);
                place(h.name.c_str(), 6, y, name_w, ink, LV_TEXT_ALIGN_LEFT);
                // Words of the app and place types of the map. Other types show as they are in the map data.
                for (const char* known :
                     {NC_("map place", "favorite"), NC_("map place", "saved"), NC_("map place", "landmark"),
                      NC_("map place", "online"), NC_("map place", "road"), NC_("map place", "place"),
                      NC_("map place", "country"), NC_("map place", "region"), NC_("map place", "locality"),
                      NC_("map place", "neighbourhood")}) {
                    if (kind == known) kind = trc("map place", known);
                }
                place(kind.c_str(), kind_x, y, kKindW, ink, LV_TEXT_ALIGN_LEFT);
                place(h.city.empty() ? "-" : h.city.c_str(), city_x, y, kCityW, ink, LV_TEXT_ALIGN_LEFT);
            }
        }

        auto* foot = lv_label_create(overlay_);
        lv_obj_set_style_text_font(foot, small, 0);
        lv_obj_set_style_text_color(foot, tk.ink, 0);
        lv_obj_set_width(foot, cw_ - ui::px(8));
        lv_label_set_long_mode(foot, LV_LABEL_LONG_DOT);
        const std::string filter =
            typing_buf_.empty() ? tr("Type to search  arrows=pick  Enter") : ("> " + typing_buf_);
        view::set_label_text(foot, filter.c_str());
        lv_obj_set_pos(foot, ui::px(4), ch_ - ui::px(14));
        return;
    }
    if (panel_ == Panel::Layers) {
        // Layers now uses the shared context menu (open_layers_menu).
        add_line(tr("Opening layers…"), ui::px(20));
        return;
    }
    if (panel_ == Panel::PointDetail) {
        const auto* pt = selected_layer_point();
        if (!pt) {
            add_line(tr("No point selected"), ui::px(20));
            return;
        }
        add_line(pt->label.empty() ? tr("Capture") : pt->label, ui::px(4));
        int y = ui::px(22);
        std::string rest = pt->detail;
        while (!rest.empty() && y < ch_ - 20) {
            const auto nl = rest.find('\n');
            std::string line = nl == std::string::npos ? rest : rest.substr(0, nl);
            // Discovery and wardrive points: "Vendor: x". The label is translated here, the value stays.
            const auto colon = line.find(": ");
            if (selected_layer_ == 3 && colon != std::string::npos)
                line = view::detail_label(line.substr(0, colon)) + line.substr(colon);
            add_line(line, y);
            y += ui::px(14);
            if (nl == std::string::npos) break;
            rest = rest.substr(nl + 1);
        }
        add_line(tr("Esc back"), ch_ - ui::px(16));
        return;
    }
    if (panel_ == Panel::Storage) {
        add_line(sfmt(tr("Regions: %.1f MB"), resolver_.packs_bytes() / (1024.0 * 1024.0)), ui::px(8));
        add_line(sfmt(tr("Peek cache: %.1f MB"), resolver_.online_cache_bytes() / (1024.0 * 1024.0)), ui::px(28));
        const double free_mb = tools::maps_free_bytes(tools::maps_packs_dir()) / (1024.0 * 1024.0);
        add_line(sfmt(tr("Free disk: %.0f MB"), free_mb), ui::px(48));
        add_line(sfmt(tr("Places: %zu"), places_.size()), ui::px(68));
        return;
    }
    if (panel_ == Panel::ConfirmDelete || panel_ == Panel::ConfirmDownload) {
        if (panel_ == Panel::ConfirmDownload) {
            add_line(tr("Download region?"), ui::px(4));
            add_line(confirm_msg_, ui::px(24), true);
            add_line(tr("Enter starts download"), ui::px(88));
            add_line(tr("Esc cancels"), ui::px(106));
        } else {
            add_line(tr("Confirm delete"), ui::px(12));
            add_line(confirm_msg_, ui::px(40));
            add_line(tr("Enter=yes  Esc=no"), ui::px(80));
        }
        return;
    }
    if (panel_ == Panel::DownloadProgress) {
        const auto tok = tokens();
        const PackJobPhase phase = pack_job_phase_.load();
        const bool deleting = phase == PackJobPhase::Deleting;
        const char* title = tr("Download");
        if (phase == PackJobPhase::Sizing) title = tr("Sizing region…");
        else if (phase == PackJobPhase::Downloading) title = tr("Downloading…");
        else if (phase == PackJobPhase::Deleting) title = tr("Deleting map…");
        else if (phase == PackJobPhase::Failed) title = "Download failed"; // i18n-ignore: error
        else if (phase == PackJobPhase::Confirm) title = tr("Ready to download");
        add_line(title, ui::px(4));
        add_line(pending_download_.name.empty() ? tr("Region") : pending_download_.name, ui::px(22));
        std::string detail;
        {
            std::lock_guard<std::mutex> lock(pack_job_mu_);
            detail = pack_prog_detail_;
        }
        // Deletion has no true percentage; show a live elapsed counter so it never looks frozen.
        if (deleting) detail = sfmt(tr("Removing tiles… %us"), static_cast<unsigned>(lv_tick_elaps(delete_anim_ms_) / 1000));
        if (detail.empty()) detail = tr("Working…");
        auto* det = add_line(detail, ui::px(42), true);
        lv_obj_set_width(det, cw_ - ui::px(12));
        // A back-and-forth sweep for delete (indeterminate); the real % otherwise.
        const int pct = deleting ? static_cast<int>((lv_tick_elaps(delete_anim_ms_) / 15) % 100)
                                 : pack_prog_pct_.load();
        auto* bar = lv_bar_create(overlay_);
        lv_obj_set_size(bar, cw_ - ui::px(16), ui::px(14));
        lv_obj_set_pos(bar, ui::px(8), ui::px(78));
        lv_bar_set_range(bar, 0, 100);
        lv_bar_set_value(bar, pct, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(bar, tok.surface, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(bar, ui::px(2), LV_PART_MAIN);
        lv_obj_set_style_bg_color(bar, tok.accent, LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);
        lv_obj_set_style_radius(bar, ui::px(2), LV_PART_INDICATOR);
        if (!deleting) {  // a moving % number would be misleading for an indeterminate delete
            char pct_s[16];
            std::snprintf(pct_s, sizeof(pct_s), "%d%%", pct);
            auto* pct_l = add_line(pct_s, ui::px(98));
            lv_obj_set_style_text_color(pct_l, tok.accent, 0);
        }
        if (phase == PackJobPhase::Failed)
            add_line(tr("Esc back"), ui::px(116));
        else if (pack_job_cancel_.load())
            add_line(tr("Cancelling…"), ui::px(116));
        else if (deleting)
            add_line(tr("Please wait…"), ui::px(116));
        else if (phase == PackJobPhase::Sizing || phase == PackJobPhase::Downloading)
            add_line(tr("Esc hides · hold Esc cancels"), ui::px(116));
        return;
    }
    if (panel_ == Panel::SavePlace) {
        static const char* cats[] = {NC_("map place", "home"), NC_("map place", "work"), NC_("map place", "food"),
                                     NC_("map place", "camp"), "wifi",                  NC_("map place", "custom")};
        auto cursor = [this](int field) { return std::string(save_field_ == field ? "> " : "  "); };
        add_line(tr("Save place  Tab field"), ui::px(4));
        add_line(cursor(0) + sfmt(tr("Name: %s"), (save_field_ == 0 ? typing_buf_ : save_name_).c_str()), ui::px(24));
        add_line(cursor(1) + sfmt(tr("Notes: %s"), (save_field_ == 1 ? typing_buf_ : save_notes_).c_str()), ui::px(44));
        add_line(cursor(2) + sfmt(tr("Cat: %s"), trc("map place", cats[save_cat_ % 6])), ui::px(64));
        add_line(tr("Enter saves"), ui::px(100));
        return;
    }
}

bool MapScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ESC) {
        if (panel_ == Panel::Map && chrome_hidden_) {
            chrome_hidden_ = false;
            set_chrome_visible(true);
            return true;
        }
        if (panel_ == Panel::Map && (measure_armed_ || measure_have_a_)) {
            measure_armed_ = measure_have_a_ = false;
            need_redraw_ = true;
            show_toast(tr("Measure off"));
            return true;
        }
        pop_panel();
        return true;
    }

    if (panel_ == Panel::ConfirmDelete || panel_ == Panel::ConfirmDownload) {
        if (key == LV_KEY_ENTER || key == '\n') {
            auto fn = std::move(confirm_fn_);
            confirm_fn_ = nullptr;
            // Pop confirm first so begin_region_download can push the progress panel.
            pop_panel();
            if (fn) fn();
            return true;
        }
        return true;
    }
    if (panel_ == Panel::DownloadProgress) {
        // Esc hides progress; sizing/download continue in the background.
        return true;
    }

    if (panel_ == Panel::Search) {
        // Arrow keys only for result selection — F/X/Z/C must type as letters.
        if (key == LV_KEY_UP) {
            if (search_sel_ > 0) --search_sel_;
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_DOWN) {
            if (search_sel_ + 1 < static_cast<int>(search_hits_.size())) ++search_sel_;
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            if (!search_hits_.empty() && search_sel_ >= 0 &&
                search_sel_ < static_cast<int>(search_hits_.size())) {
                go_to_search_hit(search_hits_[static_cast<size_t>(search_sel_)]);
                return true;
            }
            if (typing_buf_.size() >= 3 && resolver_.online_enabled() && !search_online_tried_) {
                search_online_tried_ = true;
                show_toast(tr("Searching online…"));
                const auto resp = platform::map_gateway().nominatim_search(typing_buf_);
                if (resp.status == 200) {
                    for (auto& h : tools::map_search_parse_nominatim(resp.body, 5))
                        search_hits_.push_back(std::move(h));
                    search_sel_ = 0;
                    if (search_hits_.empty()) show_toast(tr("No online results"));
                } else {
                    show_toast(resp.error.empty() ? "Online search failed" : resp.error.c_str()); // i18n-ignore: error
                }
                rebuild_panel_ui();
                return true;
            }
            show_toast(typing_buf_.empty() ? tr("Type a name") : tr("No matches"));
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
            if (!typing_buf_.empty()) typing_buf_.pop_back();
            search_online_tried_ = false;
            refresh_search_hits();
            rebuild_panel_ui();
            return true;
        }
        if (key >= 32 && key < 127) {
            typing_buf_.push_back(static_cast<char>(key));
            search_online_tried_ = false;
            refresh_search_hits();
            rebuild_panel_ui();
            return true;
        }
        return true;
    }

    if (panel_ == Panel::Goto) {
        if (key == LV_KEY_ENTER || key == '\n') {
            double lat = 0, lon = 0;
            if (tools::parse_coord(typing_buf_, lat, lon)) {
                center_lat_ = lat;
                center_lon_ = lon;
                follow_ = false;
                pop_panel();
                need_redraw_ = true;
                show_toast(tr("Moved"));
            } else
                show_toast("Bad coordinates"); // i18n-ignore: error
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
            if (!typing_buf_.empty()) typing_buf_.pop_back();
            rebuild_panel_ui();
            return true;
        }
        if (key >= 32 && key < 127) {
            typing_buf_.push_back(static_cast<char>(key));
            rebuild_panel_ui();
            return true;
        }
        return true;
    }

    if (panel_ == Panel::SavePlace) {
        if (key == '\t' || key == LV_KEY_NEXT) {
            if (save_field_ == 0) save_name_ = typing_buf_;
            else if (save_field_ == 1) save_notes_ = typing_buf_;
            save_field_ = (save_field_ + 1) % 3;
            typing_buf_ = save_field_ == 0 ? save_name_ : save_field_ == 1 ? save_notes_ : "";
            rebuild_panel_ui();
            return true;
        }
        if (save_field_ == 2 && (key == LV_KEY_LEFT || key == LV_KEY_RIGHT || ui::cp_arrow(key, 'z') || ui::cp_arrow(key, 'c'))) {
            save_cat_ = (save_cat_ + (key == LV_KEY_RIGHT || ui::cp_arrow(key, 'c') ? 1 : 5)) % 6;
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            if (save_field_ == 0) save_name_ = typing_buf_;
            if (save_field_ == 1) save_notes_ = typing_buf_;
            tools::MapPlace p;
            p.id = std::to_string(std::time(nullptr));
            p.name = save_name_.empty() ? "Place" : save_name_; // i18n-ignore: stored name
            p.notes = save_notes_;
            p.category = static_cast<tools::MapPlaceCategory>(save_cat_ % 6);
            p.lat = (follow_ && have_last_fix_) ? last_fix_lat_ : center_lat_;
            p.lon = (follow_ && have_last_fix_) ? last_fix_lon_ : center_lon_;
            p.created = p.updated = static_cast<int64_t>(std::time(nullptr));
            places_.push_back(p);
            tools::map_places_save(tools::maps_places_path(), places_);
            pop_panel();
            show_toast(tr("Place saved"));
            return true;
        }
        if (save_field_ < 2) {
            if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
                if (!typing_buf_.empty()) typing_buf_.pop_back();
                rebuild_panel_ui();
                return true;
            }
            if (key >= 32 && key < 127) {
                typing_buf_.push_back(static_cast<char>(key));
                rebuild_panel_ui();
                return true;
            }
        }
        return true;
    }

    if (panel_ == Panel::Map) {
        if (cp_digit(key, '1')) {
            chrome_hidden_ = !chrome_hidden_;
            set_chrome_visible(!chrome_hidden_);
            return true;
        }
        if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
            pan(0, -1, true);
            return true;
        }
        if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
            pan(0, 1, true);
            return true;
        }
        if (key == LV_KEY_LEFT || ui::cp_arrow(key, 'z')) {
            pan(-1, 0, true);
            return true;
        }
        if (key == LV_KEY_RIGHT || ui::cp_arrow(key, 'c')) {
            pan(1, 0, true);
            return true;
        }
        if (cp_digit(key, '5') || key == '-') {
            zoom_by(-1);
            return true;
        }
        if (cp_digit(key, '7') || key == '=' || key == '+') {
            zoom_by(1);
            return true;
        }
        if (cp_digit(key, '6')) {
            if (follow_) {
                follow_ = false;
                show_toast(tr("Free mode"));
            } else
                recenter_follow();
            rebuild_action_bar();
            return true;
        }
        if (!ui::kLarge && (key == 's' || key == 'S')) {
            save_place_at_crosshair();
            return true;
        }
        if (!ui::kLarge && (key == 'd' || key == 'D')) {
            typing_buf_.clear();
            rebuild_pack_rows();
            push_panel(Panel::Packs);
            return true;
        }
        if (key == 'p' || key == 'P') {
            push_panel(Panel::Places);
            return true;
        }
        if (key == 'g' || key == 'G') {
            push_panel(Panel::Gps);
            return true;
        }
        if (key == 'l' || key == 'L') {
            open_layers_menu();
            return true;
        }
        if (!ui::kLarge && (key == 'w' || key == 'W')) {
            layer_wardrive_ = !layer_wardrive_;
            refresh_layers();
            show_toast(layer_wardrive_ ? tr("Wardrive on") : tr("Wardrive off"));
            selected_layer_ = selected_point_ = -1;
            need_redraw_ = true;
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            // Swallow leftover Enter / key-repeat from the menu that opened this map.
            // Repeat often starts ~400–500 ms; keep the window past that.
            if (shown_ms_ != 0 && lv_tick_elaps(shown_ms_) < 1200) return true;
            shown_ms_ = 0;
            if (measure_armed_) { // measuring on the map: Enter marks A, then B
                if (!measure_have_a_) {
                    measure_alat_ = center_lat_;
                    measure_alon_ = center_lon_;
                    measure_have_a_ = true;
                    show_toast(tr("Point A: move, Enter marks B"));
                } else {
                    measure_blat_ = center_lat_;
                    measure_blon_ = center_lon_;
                    measure_armed_ = false;
                    show_toast(format_distance(
                        tools::map_haversine_m(measure_alat_, measure_alon_, measure_blat_, measure_blon_)));
                }
                need_redraw_ = true;
                return true;
            }
            refresh_layers();
            if (discovery_mode_) {
                // Re-select the Show-on-Map row if nothing is magnetized yet.
                if (selected_layer_ != 3 && !discovery_highlight_id_.empty()) {
                    auto norm_id = [](const std::string& s) {
                        std::string o;
                        for (unsigned char c : s) {
                            if (std::isxdigit(c)) o.push_back(static_cast<char>(std::toupper(c)));
                        }
                        return o.empty() ? s : o;
                    };
                    const std::string want = norm_id(discovery_highlight_id_);
                    int flat = 0;
                    for (const auto& layer : layers_) {
                        if (!layer.visible) continue;
                        for (const auto& pt : layer.points) {
                            if (norm_id(pt.id) == want || pt.id == discovery_highlight_id_) {
                                selected_layer_ = 3;
                                selected_point_ = flat;
                                center_lat_ = pt.lat;
                                center_lon_ = pt.lon;
                                break;
                            }
                            ++flat;
                        }
                        if (selected_layer_ == 3) break;
                    }
                }
                if (selected_layer_ != 3) select_nearest_layer_point(false);
                if (selected_layer_ == 3 && selected_point_ >= 0) {
                    const auto* pt = selected_layer_point();
                    if (pt && !pt->id.empty()) {
                        // Same InfoScreen as Enter on the Discovered list row.
                        view_model().open_tool(view_model().active_tool_id(),
                                               "mapdetail:" + pt->id);
                    }
                }
                return true;
            }
            // Normal map: magnetized place, else nearest POI, else save.
            if (selected_layer_ >= 0 && selected_point_ >= 0) {
                push_panel(Panel::PointDetail);
                need_redraw_ = true;
            } else if (select_nearest_layer_point(true)) {
                push_panel(Panel::PointDetail);
                need_redraw_ = true;
            } else {
                save_place_at_crosshair();
            }
            return true;
        }
        if (key == 'm' || key == 'M') {
            start_measure();
            return true;
        }
        if (key == 'n' || key == 'N') {
            typing_buf_.clear();
            push_panel(Panel::Goto);
            return true;
        }
        if (key == '/' || key == ' ') {
            open_search();
            return true;
        }
        if (key == '\t') {
            open_context();
            return true;
        }
        if (cp_digit(key, '8')) {
            open_context();
            return true;
        }
        return KvxScreen::handle_key(key);
    }

    // List panels
    if (panel_ == Panel::Packs) {
        auto filtered = [this] {
            std::vector<size_t> idx;
            for (size_t i = 0; i < pack_rows_.size(); ++i)
                if (tools::map_catalog_match(pack_rows_[i].entry, typing_buf_)) idx.push_back(i);
            return idx;
        };
        if (key == LV_KEY_UP || ui::cp_arrow(key, 'f') || cp_digit(key, '5')) {
            const auto idx = filtered();
            if (!idx.empty()) {
                int pos = 0;
                for (size_t i = 0; i < idx.size(); ++i)
                    if (static_cast<int>(idx[i]) == pack_sel_) pos = static_cast<int>(i);
                pos = std::max(0, pos - 1);
                pack_sel_ = static_cast<int>(idx[static_cast<size_t>(pos)]);
            }
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x') || cp_digit(key, '7')) {
            const auto idx = filtered();
            if (!idx.empty()) {
                int pos = 0;
                for (size_t i = 0; i < idx.size(); ++i)
                    if (static_cast<int>(idx[i]) == pack_sel_) pos = static_cast<int>(i);
                pos = std::min(static_cast<int>(idx.size()) - 1, pos + 1);
                pack_sel_ = static_cast<int>(idx[static_cast<size_t>(pos)]);
            }
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
            if (!typing_buf_.empty()) {
                typing_buf_.pop_back();
                rebuild_panel_ui();
            }
            return true;
        }
        if (ui::kLarge && key >= 32 && key < 127) { // full keyboard: letters always filter
            typing_buf_.push_back(static_cast<char>(key));
            rebuild_panel_ui();
            return true;
        }
        if ((key == 'd' || key == 'D' || key == 'r' || key == 'R') && !typing_buf_.empty()) {
            typing_buf_.push_back(static_cast<char>(key));
            rebuild_panel_ui();
            return true;
        }
        if ((key == 'd' || key == 'D') && typing_buf_.empty()) {
            if (pack_sel_ >= 0 && pack_sel_ < static_cast<int>(pack_rows_.size())) {
                const auto& row = pack_rows_[static_cast<size_t>(pack_sel_)];
                if (!row.installed) {
                    show_toast(tr("Not installed"));
                    return true;
                }
                if (pack_is_bundled(row.installed_path)) {
                    show_toast(tr("Bundled pack"));
                    return true;
                }
                delete_pack_idx_ = static_cast<size_t>(pack_sel_);
                confirm_msg_ = tr("Delete region? Enter");
                confirm_fn_ = [this] {
                    if (delete_pack_idx_ >= pack_rows_.size()) return;
                    const auto& row = pack_rows_[delete_pack_idx_];
                    if (row.installed_path.empty() || pack_is_bundled(row.installed_path)) return;
                    begin_region_delete(row.entry.id);  // backgrounded, with a progress panel
                };
                push_panel(Panel::ConfirmDelete);
            }
            return true;
        }
        if (key == 'r' || key == 'R') {
            resolver_.reload_packs();
            pack_names_ = tools::map_pack_names_load(tools::maps_packs_dir());
            {
                const auto bundled_names = tools::map_pack_names_load(tools::maps_bundled_packs_dir());
                pack_names_.insert(pack_names_.end(), bundled_names.begin(), bundled_names.end());
            }
            rebuild_pack_rows();
            show_toast(tr("Reloaded"));
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            if (pack_job_thr_.joinable()) {
                show_download_progress_panel();
                return true;
            }
            open_pack_menu();
            return true;
        }
        if (key >= 32 && key < 127) {
            typing_buf_.push_back(static_cast<char>(key));
            rebuild_panel_ui();
            return true;
        }
        return true;
    }

    if (panel_ == Panel::Places) {
        if (key == LV_KEY_UP || ui::cp_arrow(key, 'f') || cp_digit(key, '5')) {
            place_sel_ = std::max(0, place_sel_ - 1);
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x') || cp_digit(key, '7')) {
            place_sel_++;
            rebuild_panel_ui();
            return true;
        }
        if (key == 'o' || key == 'O') {
            place_sort_ = (place_sort_ + 1) % 3;
            show_toast(place_sort_ == 0 ? tr("Sort name") : place_sort_ == 1 ? tr("Sort distance") : tr("Sort date"));
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            // resolve filtered index
            std::vector<size_t> order;
            for (size_t i = 0; i < places_.size(); ++i) order.push_back(i);
            if (place_sel_ < static_cast<int>(order.size())) {
                detail_place_ = static_cast<int>(order[static_cast<size_t>(place_sel_)]);
                // re-filter properly
                order.clear();
                for (size_t i = 0; i < places_.size(); ++i) {
                    if (!place_filter_.empty()) {
                        std::string n = places_[i].name;
                        for (char& c : n)
                            if (c >= 'A' && c <= 'Z') c += 32;
                        std::string f = place_filter_;
                        for (char& c : f)
                            if (c >= 'A' && c <= 'Z') c += 32;
                        if (n.find(f) == std::string::npos) continue;
                    }
                    order.push_back(i);
                }
                std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
                    if (place_sort_ == 1 && have_last_fix_)
                        return tools::map_haversine_m(last_fix_lat_, last_fix_lon_, places_[a].lat,
                                                      places_[a].lon) <
                               tools::map_haversine_m(last_fix_lat_, last_fix_lon_, places_[b].lat,
                                                      places_[b].lon);
                    if (place_sort_ == 2) return places_[a].updated > places_[b].updated;
                    return places_[a].name < places_[b].name;
                });
                if (place_sel_ < static_cast<int>(order.size())) {
                    detail_place_ = static_cast<int>(order[static_cast<size_t>(place_sel_)]);
                    push_panel(Panel::PlaceDetail);
                }
            }
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
            if (!place_filter_.empty()) {
                place_filter_.pop_back();
                rebuild_panel_ui();
                return true;
            }
        }
        if (key >= 'a' && key <= 'z') {
            place_filter_.push_back(static_cast<char>(key));
            rebuild_panel_ui();
            return true;
        }
        return true;
    }

    if (panel_ == Panel::PlaceDetail) {
        if (key == LV_KEY_ENTER || key == '\n') {
            if (detail_place_ >= 0 && detail_place_ < static_cast<int>(places_.size())) {
                center_lat_ = places_[static_cast<size_t>(detail_place_)].lat;
                center_lon_ = places_[static_cast<size_t>(detail_place_)].lon;
                navigate_place_ = detail_place_;
                follow_ = false;
                stack_.clear();
                show_panel(Panel::Map);
                need_redraw_ = true;
            }
            return true;
        }
        if (key == 'p' || key == 'P') {
            if (detail_place_ >= 0 && detail_place_ < static_cast<int>(places_.size())) {
                places_[static_cast<size_t>(detail_place_)].pinned =
                    !places_[static_cast<size_t>(detail_place_)].pinned;
                tools::map_places_save(tools::maps_places_path(), places_);
                rebuild_panel_ui();
            }
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8 || key == 127 || key == 'd' || key == 'D') {
            delete_place_idx_ = static_cast<size_t>(detail_place_);
            confirm_msg_ = tr("Delete place? Enter");
            confirm_fn_ = [this] {
                if (delete_place_idx_ < places_.size()) {
                    places_.erase(places_.begin() + static_cast<std::ptrdiff_t>(delete_place_idx_));
                    tools::map_places_save(tools::maps_places_path(), places_);
                    show_toast(tr("Deleted"));
                }
            };
            push_panel(Panel::ConfirmDelete);
            return true;
        }
        // Export shortcuts
        if (key == 'e' || key == 'E') {
            const auto dir = tools::maps_data_dir();
            tools::map_places_export_gpx((fs::path(dir) / "places_export.gpx").string(), places_);
            tools::map_places_export_geojson((fs::path(dir) / "places_export.geojson").string(), places_);
            tools::map_places_export_csv((fs::path(dir) / "places_export.csv").string(), places_);
            show_toast(tr("Exported places"));
            return true;
        }
        return true;
    }

    if (panel_ == Panel::Settings) {
        constexpr int kSettingsRows = 4;
        auto cycle = [this](int delta) {
            if (settings_sel_ == 0) {
                if (delta >= 0) {
                    theme_ = theme_ == Theme::Day      ? Theme::Night
                             : theme_ == Theme::Night ? Theme::Contrast
                                                      : Theme::Day;
                } else {
                    theme_ = theme_ == Theme::Day        ? Theme::Contrast
                             : theme_ == Theme::Contrast ? Theme::Night
                                                        : Theme::Day;
                }
                apply_theme_to_resolver();
                resolver_.reload_packs();
                need_redraw_ = true;
            } else if (settings_sel_ == 1) {
                units_ = units_ == Units::Metric ? Units::Imperial : Units::Metric;
            } else if (settings_sel_ == 2) {
                coord_fmt_ = coord_fmt_ == CoordFmt::Decimal ? CoordFmt::Dms : CoordFmt::Decimal;
            } else {
                if (delta >= 0) {
                    online_ = online_ == OnlineMode::Off      ? OnlineMode::Wifi
                              : online_ == OnlineMode::Wifi ? OnlineMode::Always
                                                            : OnlineMode::Off;
                } else {
                    online_ = online_ == OnlineMode::Off      ? OnlineMode::Always
                              : online_ == OnlineMode::Always ? OnlineMode::Wifi
                                                              : OnlineMode::Off;
                }
            }
            save_settings();
            rebuild_panel_ui();
        };
        if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
            settings_sel_ = (settings_sel_ + kSettingsRows - 1) % kSettingsRows;
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
            settings_sel_ = (settings_sel_ + 1) % kSettingsRows;
            rebuild_panel_ui();
            return true;
        }
        if (key == LV_KEY_LEFT || ui::cp_arrow(key, 'z')) {
            cycle(-1);
            return true;
        }
        if (key == LV_KEY_RIGHT || ui::cp_arrow(key, 'c') || key == LV_KEY_ENTER || key == '\n') {
            cycle(1);
            return true;
        }
        return true;
    }

    if (panel_ == Panel::Layers) {
        pop_panel();
        open_layers_menu();
        return true;
    }

    if (panel_ == Panel::PointDetail) {
        // Esc handled above; any other key stays on detail.
        return true;
    }

    if (panel_ == Panel::Onboarding) {
        if (!ui::kLarge && (key == 'd' || key == 'D')) {
            typing_buf_.clear();
            rebuild_pack_rows();
            push_panel(Panel::Packs);
            return true;
        }
        return true;
    }

    return KvxScreen::handle_key(key);
}

} // namespace screen

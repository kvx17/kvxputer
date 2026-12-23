#include "camera_filter.h"

#include "i18n.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace tools::camfilter {
namespace {

uint8_t clamp_u8(int value) {
    return static_cast<uint8_t>(std::max(0, std::min(255, value)));
}

uint16_t pack_rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3));
}

void unpack_rgb565(uint16_t pixel, uint8_t& r, uint8_t& g, uint8_t& b) {
    r = static_cast<uint8_t>(((pixel >> 11) & 0x1f) * 255 / 31);
    g = static_cast<uint8_t>(((pixel >> 5) & 0x3f) * 255 / 63);
    b = static_cast<uint8_t>((pixel & 0x1f) * 255 / 31);
}

int luminance(uint8_t r, uint8_t g, uint8_t b) {
    return (77 * r + 150 * g + 29 * b) >> 8;
}

uint8_t quantize_comic_channel(int value) {
    if (value < 48) return 0;
    if (value < 112) return 85;
    if (value < 192) return 170;
    return 255;
}

uint8_t mix_channel(int from, int to, int amount, int range) {
    return clamp_u8(from + (to - from) * amount / range);
}

void thermal_color(int luma, uint8_t& r, uint8_t& g, uint8_t& b) {
    const int segment = std::min(3, luma / 64);
    const int amount = luma - segment * 64;
    constexpr std::array<std::array<uint8_t, 3>, 5> palette{{
        {{4, 0, 18}},
        {{55, 0, 150}},
        {{245, 20, 35}},
        {{255, 220, 0}},
        {{255, 255, 245}},
    }};
    r = mix_channel(palette[segment][0], palette[segment + 1][0], amount, 64);
    g = mix_channel(palette[segment][1], palette[segment + 1][1], amount, 64);
    b = mix_channel(palette[segment][2], palette[segment + 1][2], amount, 64);
}

void apply_vivid(int sr, int sg, int sb, uint8_t& r, uint8_t& g, uint8_t& b) {
    const int gray = luminance(sr, sg, sb);
    r = clamp_u8((gray + (sr - gray) * 135 / 100 - 128) * 118 / 100 + 128);
    g = clamp_u8((gray + (sg - gray) * 135 / 100 - 128) * 118 / 100 + 128);
    b = clamp_u8((gray + (sb - gray) * 135 / 100 - 128) * 118 / 100 + 128);
}

void apply_dramatic(int sr, int sg, int sb, uint8_t& r, uint8_t& g, uint8_t& b) {
    const int gray = luminance(sr, sg, sb);
    const int contrasted = (gray - 128) * 145 / 100 + 128;
    r = clamp_u8(contrasted + (sr - gray) * 88 / 100);
    g = clamp_u8(contrasted + (sg - gray) * 88 / 100);
    b = clamp_u8(contrasted + (sb - gray) * 88 / 100);
}

void nearest_palette(uint8_t& r, uint8_t& g, uint8_t& b, const std::array<std::array<uint8_t, 3>, 4>& pal) {
    const int luma = luminance(r, g, b);
    const int idx = std::min(3, luma * 4 / 256);
    r = pal[idx][0];
    g = pal[idx][1];
    b = pal[idx][2];
}

constexpr std::array<std::array<uint8_t, 3>, 4> kGameBoy{{
    {{15, 56, 15}},
    {{48, 98, 48}},
    {{139, 172, 15}},
    {{155, 188, 15}},
}};
constexpr std::array<std::array<uint8_t, 3>, 4> kRetroGreen{{
    {{8, 24, 8}},
    {{24, 72, 24}},
    {{72, 160, 48}},
    {{180, 232, 120}},
}};
constexpr std::array<std::array<uint8_t, 3>, 4> kRetroAmber{{
    {{24, 8, 0}},
    {{80, 32, 0}},
    {{180, 100, 16}},
    {{255, 200, 80}},
}};
constexpr std::array<std::array<uint8_t, 3>, 4> kRetroIce{{
    {{8, 16, 32}},
    {{24, 48, 88}},
    {{72, 140, 200}},
    {{200, 236, 255}},
}};
constexpr std::array<std::array<uint8_t, 3>, 4> kRetroCandy{{
    {{40, 8, 40}},
    {{160, 40, 120}},
    {{255, 120, 180}},
    {{255, 220, 240}},
}};

struct HalftoneInk {
    uint8_t ir, ig, ib;
    uint8_t pr, pg, pb;
};

const HalftoneInk* halftone_ink(Filter filter) {
    switch (filter) {
    case Filter::Halftone: {
        static constexpr HalftoneInk ink{0, 0, 0, 255, 255, 255};
        return &ink;
    }
    case Filter::HalftoneGreen: {
        static constexpr HalftoneInk ink{0, 0, 0, 32, 220, 64};
        return &ink;
    }
    case Filter::HalftoneRed: {
        static constexpr HalftoneInk ink{0, 0, 0, 230, 32, 36};
        return &ink;
    }
    case Filter::HalftoneAmber: {
        static constexpr HalftoneInk ink{0, 0, 0, 255, 176, 24};
        return &ink;
    }
    case Filter::HalftoneBlue: {
        static constexpr HalftoneInk ink{0, 0, 0, 48, 120, 255};
        return &ink;
    }
    case Filter::HalftonePink: {
        static constexpr HalftoneInk ink{0, 0, 0, 255, 80, 160};
        return &ink;
    }
    case Filter::HalftonePurpleGreen: {
        static constexpr HalftoneInk ink{72, 16, 120, 48, 230, 90};
        return &ink;
    }
    case Filter::HalftoneRedBlue: {
        static constexpr HalftoneInk ink{180, 16, 32, 40, 90, 255};
        return &ink;
    }
    case Filter::HalftoneOrangeTeal: {
        static constexpr HalftoneInk ink{210, 80, 12, 16, 180, 170};
        return &ink;
    }
    default:
        return nullptr;
    }
}

void apply_halftone(int x, int y, int gray, const HalftoneInk& ink, uint8_t& r, uint8_t& g, uint8_t& b) {
    constexpr int bayer[4][4] = {
        {0, 8, 2, 10},
        {12, 4, 14, 6},
        {3, 11, 1, 9},
        {15, 7, 13, 5},
    };
    const int thresh = bayer[y & 3][x & 3] * 16;
    if (gray > thresh) {
        r = ink.pr;
        g = ink.pg;
        b = ink.pb;
    } else {
        r = ink.ir;
        g = ink.ig;
        b = ink.ib;
    }
}

// A film-stock look expressed as a small set of color-grading operations.
// Applied in order: contrast -> saturation -> per-channel gain/lift ->
// shadow/highlight split-tone -> grain -> vignette. Percent fields are x100
// (100 = unity); lift/tint fields are 8-bit offsets and may be negative.
struct FilmLook {
    int16_t rg, gg, bg;       // channel gain (percent)
    int16_t rl, gl, bl;       // channel lift (added)
    int16_t sat;              // saturation (percent; 0 = monochrome)
    int16_t con;              // contrast (percent)
    int16_t sh_r, sh_g, sh_b; // shadow tint (added, weighted by 255-luma)
    int16_t hi_r, hi_g, hi_b; // highlight tint (added, weighted by luma)
    uint8_t grain;            // grain amplitude (0 = none)
    uint8_t vignette;         // corner falloff strength (0 = none)
};

void apply_film(const FilmLook& f, int x, int y, int width, int height, int sr, int sg, int sb,
                uint8_t& r, uint8_t& g, uint8_t& b) {
    int R = sr, G = sg, B = sb;
    if (f.con != 100) {
        R = (R - 128) * f.con / 100 + 128;
        G = (G - 128) * f.con / 100 + 128;
        B = (B - 128) * f.con / 100 + 128;
    }
    if (f.sat != 100) {
        const int l = luminance(clamp_u8(R), clamp_u8(G), clamp_u8(B));
        R = l + (R - l) * f.sat / 100;
        G = l + (G - l) * f.sat / 100;
        B = l + (B - l) * f.sat / 100;
    }
    R = R * f.rg / 100 + f.rl;
    G = G * f.gg / 100 + f.gl;
    B = B * f.bg / 100 + f.bl;
    if (f.sh_r || f.sh_g || f.sh_b || f.hi_r || f.hi_g || f.hi_b) {
        const int hi = luminance(clamp_u8(R), clamp_u8(G), clamp_u8(B)); // 0..255
        const int sh = 255 - hi;
        R += (f.sh_r * sh + f.hi_r * hi) / 255;
        G += (f.sh_g * sh + f.hi_g * hi) / 255;
        B += (f.sh_b * sh + f.hi_b * hi) / 255;
    }
    if (f.grain) {
        const int n = (((x * 37 + y * 101 + (x ^ y) * 17) & 31) - 16) * f.grain / 16;
        R += n;
        G += n;
        B += n;
    }
    r = clamp_u8(R);
    g = clamp_u8(G);
    b = clamp_u8(B);
    if (f.vignette) {
        const int dx = width > 1 ? std::abs(2 * x - width + 1) * 256 / width : 0;
        const int dy = height > 1 ? std::abs(2 * y - height + 1) * 256 / height : 0;
        int v = 256 - (dx * dx + dy * dy) / 700;
        const int lo = 256 - f.vignette;
        if (v < lo) v = lo;
        if (v > 256) v = 256;
        r = static_cast<uint8_t>(r * v / 256);
        g = static_cast<uint8_t>(g * v / 256);
        b = static_cast<uint8_t>(b * v / 256);
    }
}

const FilmLook* film_look(Filter filter) {
    switch (filter) {
    case Filter::KodakGold: {
        static constexpr FilmLook f{110, 102, 90, 6, 3, 0, 112, 108, 0, 0, 0, 10, 4, -6, 3, 0};
        return &f;
    }
    case Filter::Portra400: {
        static constexpr FilmLook f{106, 101, 98, 8, 8, 6, 92, 98, 0, 0, 0, 8, 3, -4, 4, 0};
        return &f;
    }
    case Filter::Ektar100: {
        static constexpr FilmLook f{108, 102, 102, 0, 0, 0, 132, 116, 0, 0, 0, 0, 0, 0, 2, 0};
        return &f;
    }
    case Filter::Kodachrome: {
        static constexpr FilmLook f{112, 98, 94, 0, 0, 2, 118, 122, -6, 0, 12, 8, 2, -8, 2, 0};
        return &f;
    }
    case Filter::Superia400: {
        static constexpr FilmLook f{100, 108, 104, 0, 2, 2, 116, 108, 0, 6, 4, 0, 4, 0, 3, 0};
        return &f;
    }
    case Filter::Velvia50: {
        static constexpr FilmLook f{108, 106, 110, 0, 0, 0, 148, 122, 0, 0, 0, 0, 0, 0, 1, 0};
        return &f;
    }
    case Filter::Pro400H: {
        static constexpr FilmLook f{100, 104, 102, 8, 10, 8, 90, 94, 0, 6, 2, 2, 6, 0, 3, 0};
        return &f;
    }
    case Filter::AgfaVista: {
        static constexpr FilmLook f{115, 100, 95, 2, 0, 0, 122, 110, 0, 0, 0, 12, 2, -6, 3, 0};
        return &f;
    }
    case Filter::CrossProcess: {
        static constexpr FilmLook f{108, 106, 96, 0, 0, 0, 126, 126, -12, 14, 16, 16, 10, -22, 3, 0};
        return &f;
    }
    case Filter::Lomo: {
        static constexpr FilmLook f{110, 104, 108, 0, 0, 0, 132, 118, 0, 0, 0, 0, 0, 0, 5, 95};
        return &f;
    }
    case Filter::ExpiredFilm: {
        static constexpr FilmLook f{104, 100, 92, 14, 16, 10, 80, 86, 8, 14, -6, 6, 4, -10, 8, 30};
        return &f;
    }
    case Filter::FadedMatte: {
        static constexpr FilmLook f{100, 100, 102, 20, 20, 22, 84, 82, 0, 0, 0, 0, 0, 0, 4, 0};
        return &f;
    }
    case Filter::Sepia: {
        static constexpr FilmLook f{112, 96, 70, 18, 8, 0, 0, 105, 10, 4, -10, 18, 8, -18, 3, 0};
        return &f;
    }
    case Filter::Technicolor: {
        static constexpr FilmLook f{115, 100, 110, 0, 0, 0, 136, 122, -10, 6, 10, 14, 2, -12, 2, 0};
        return &f;
    }
    case Filter::BleachBypass: {
        static constexpr FilmLook f{104, 104, 104, 2, 2, 6, 55, 130, 0, 0, 6, 0, 0, 0, 4, 20};
        return &f;
    }
    case Filter::Sunburn: {
        static constexpr FilmLook f{132, 108, 85, 8, 0, 0, 110, 118, 0, 0, 0, 26, 8, -28, 3, 20};
        return &f;
    }
    case Filter::Super8: {
        static constexpr FilmLook f{110, 104, 92, 6, 6, 4, 108, 112, 2, 4, -4, 10, 4, -6, 9, 70};
        return &f;
    }
    default:
        return nullptr;
    }
}

void transform_pixel(Filter filter, int x, int y, int width, int height, uint8_t& r, uint8_t& g, uint8_t& b) {
    const int sr = r;
    const int sg = g;
    const int sb = b;

    if (const HalftoneInk* ink = halftone_ink(filter)) {
        apply_halftone(x, y, luminance(r, g, b), *ink, r, g, b);
        return;
    }

    switch (filter) {
    case Filter::Polaroid: {
        const int grain = ((x * 17 + y * 31) & 7) - 3;
        r = clamp_u8((sr * 92 + 2550) / 100 + 8 + grain);
        g = clamp_u8((sg * 91 + 2295) / 100 + 4 + grain);
        b = clamp_u8((sb * 84 + 2040) / 100 + grain);
        const int dx = width > 1 ? std::abs(2 * x - width + 1) * 256 / width : 0;
        const int dy = height > 1 ? std::abs(2 * y - height + 1) * 256 / height : 0;
        const int vignette = std::max(205, 256 - (dx * dx + dy * dy) / 900);
        r = static_cast<uint8_t>(r * vignette / 256);
        g = static_cast<uint8_t>(g * vignette / 256);
        b = static_cast<uint8_t>(b * vignette / 256);
        break;
    }
    case Filter::Mono: {
        const uint8_t gray = static_cast<uint8_t>(luminance(r, g, b));
        r = g = b = gray;
        break;
    }
    case Filter::Vintage: {
        r = clamp_u8((393 * sr + 769 * sg + 189 * sb) / 1351 * 82 / 100 + 25);
        g = clamp_u8((349 * sr + 686 * sg + 168 * sb) / 1203 * 78 / 100 + 22);
        b = clamp_u8((272 * sr + 534 * sg + 131 * sb) / 1080 * 70 / 100 + 17);
        break;
    }
    case Filter::Vivid:
        apply_vivid(sr, sg, sb, r, g, b);
        break;
    case Filter::Dramatic:
        apply_dramatic(sr, sg, sb, r, g, b);
        break;
    case Filter::Silvertone: {
        const uint8_t gray = clamp_u8((luminance(r, g, b) - 128) * 125 / 100 + 136);
        r = g = b = gray;
        break;
    }
    case Filter::Comic: {
        const int gray = luminance(r, g, b);
        if (gray < 42) {
            r = 8;
            g = 8;
            b = 12;
            break;
        }
        r = quantize_comic_channel(gray + (sr - gray) * 165 / 100);
        g = quantize_comic_channel(gray + (sg - gray) * 165 / 100);
        b = quantize_comic_channel(gray + (sb - gray) * 165 / 100);
        break;
    }
    case Filter::Neon: {
        r = clamp_u8(((sr * 135 + sb * 55) / 100 - 24 - 128) * 125 / 100 + 128);
        g = clamp_u8(((sg * 120 + sb * 28) / 100 - 22 - 128) * 125 / 100 + 128);
        b = clamp_u8(((sb * 140 + sr * 45) / 100 + 18 - 128) * 125 / 100 + 128);
        break;
    }
    case Filter::Thermal:
        thermal_color(luminance(r, g, b), r, g, b);
        break;
    case Filter::Crt: {
        int crt_r = (sr - 128) * 110 / 100 + 128;
        int crt_g = (sg - 128) * 110 / 100 + 128;
        int crt_b = (sb - 128) * 110 / 100 + 128;
        if (x % 3 == 0) {
            crt_r = crt_r * 112 / 100;
            crt_g = crt_g * 90 / 100;
            crt_b = crt_b * 90 / 100;
        } else if (x % 3 == 1) {
            crt_r = crt_r * 90 / 100;
            crt_g = crt_g * 112 / 100;
            crt_b = crt_b * 90 / 100;
        } else {
            crt_r = crt_r * 90 / 100;
            crt_g = crt_g * 90 / 100;
            crt_b = crt_b * 112 / 100;
        }
        const int scanline = (y & 1) ? 70 : 100;
        r = clamp_u8(crt_r * scanline / 100);
        g = clamp_u8(crt_g * scanline / 100);
        b = clamp_u8(crt_b * scanline / 100);
        break;
    }
    case Filter::Noir: {
        const int grain = ((x * 13 + y * 29) & 15) - 7;
        const uint8_t gray = clamp_u8((luminance(r, g, b) - 128) * 160 / 100 + 128 + grain);
        r = g = b = gray;
        break;
    }
    case Filter::Solarize:
        r = clamp_u8(sr < 128 ? sr * 2 : (255 - sr) * 2);
        g = clamp_u8(sg < 128 ? sg * 2 : (255 - sg) * 2);
        b = clamp_u8(sb < 128 ? sb * 2 : (255 - sb) * 2);
        break;
    case Filter::GameBoy:
        nearest_palette(r, g, b, kGameBoy);
        break;
    case Filter::RetroGreen:
        nearest_palette(r, g, b, kRetroGreen);
        break;
    case Filter::RetroAmber:
        nearest_palette(r, g, b, kRetroAmber);
        break;
    case Filter::RetroIce:
        nearest_palette(r, g, b, kRetroIce);
        break;
    case Filter::RetroCandy:
        nearest_palette(r, g, b, kRetroCandy);
        break;
    case Filter::Blueprint: {
        const int gray = luminance(r, g, b);
        r = clamp_u8(20 + gray / 8);
        g = clamp_u8(40 + gray * 90 / 100);
        b = clamp_u8(80 + gray * 110 / 100);
        break;
    }
    case Filter::Duotone: {
        const int t = luminance(r, g, b);
        // Shadow indigo -> highlight peach
        r = mix_channel(24, 255, t, 255);
        g = mix_channel(16, 180, t, 255);
        b = mix_channel(64, 120, t, 255);
        break;
    }
    case Filter::Bloom: {
        r = clamp_u8(sr + (255 - sr) * 28 / 100);
        g = clamp_u8(sg + (255 - sg) * 28 / 100);
        b = clamp_u8(sb + (255 - sb) * 28 / 100);
        break;
    }
    case Filter::Vignette: {
        const int dx = width > 1 ? std::abs(2 * x - width + 1) * 256 / width : 0;
        const int dy = height > 1 ? std::abs(2 * y - height + 1) * 256 / height : 0;
        const int vignette = std::max(80, 256 - (dx * dx + dy * dy) / 700);
        r = static_cast<uint8_t>(sr * vignette / 256);
        g = static_cast<uint8_t>(sg * vignette / 256);
        b = static_cast<uint8_t>(sb * vignette / 256);
        break;
    }
    case Filter::Glitch: {
        const int shift = ((y / 3) & 1) ? 12 : -8;
        const int nx = std::clamp(x + shift, 0, width - 1);
        // Channel split approximation from position noise
        r = clamp_u8(sr + ((nx * 3) & 31) - 8);
        g = clamp_u8(sg);
        b = clamp_u8(sb + ((y * 5) & 31) - 8);
        if ((y % 17) == 0) {
            r = clamp_u8(r + 40);
            b = clamp_u8(b + 20);
        }
        break;
    }
    case Filter::HighKey: {
        r = clamp_u8(sr * 70 / 100 + 90);
        g = clamp_u8(sg * 70 / 100 + 90);
        b = clamp_u8(sb * 70 / 100 + 90);
        break;
    }
    case Filter::LowKey: {
        r = clamp_u8((sr - 40) * 85 / 100);
        g = clamp_u8((sg - 40) * 85 / 100);
        b = clamp_u8((sb - 40) * 85 / 100);
        break;
    }
    case Filter::KodakGold:
    case Filter::Portra400:
    case Filter::Ektar100:
    case Filter::Kodachrome:
    case Filter::Superia400:
    case Filter::Velvia50:
    case Filter::Pro400H:
    case Filter::AgfaVista:
    case Filter::CrossProcess:
    case Filter::Lomo:
    case Filter::ExpiredFilm:
    case Filter::FadedMatte:
    case Filter::Sepia:
    case Filter::Technicolor:
    case Filter::BleachBypass:
    case Filter::Sunburn:
    case Filter::Super8:
        if (const FilmLook* look = film_look(filter)) {
            apply_film(*look, x, y, width, height, sr, sg, sb, r, g, b);
        }
        break;
    case Filter::Aerochrome: {
        // False-color infrared: rotate channels so foliage (green) turns red/magenta.
        const int nr = sg * 115 / 100 + sr * 20 / 100;
        const int ng = sb * 105 / 100;
        const int nb = sr * 70 / 100 + sb * 20 / 100;
        r = clamp_u8((nr - 128) * 115 / 100 + 128);
        g = clamp_u8((ng - 128) * 110 / 100 + 128);
        b = clamp_u8((nb - 128) * 110 / 100 + 128);
        break;
    }
    case Filter::Original:
    case Filter::Count:
        break;
    }
}

} // namespace

const char* filter_name(Filter filter) {
    switch (filter) {
    case Filter::Original: return "ORIGINAL";
    case Filter::Polaroid: return "POLAROID";
    case Filter::GameBoy: return "GAME BOY";
    case Filter::Mono: return "MONO";
    case Filter::Vintage: return "VINTAGE";
    case Filter::Vivid: return "VIVID";
    case Filter::Dramatic: return "DRAMATIC";
    case Filter::Silvertone: return "SILVERTONE";
    case Filter::Comic: return "COMIC";
    case Filter::Neon: return "NEON";
    case Filter::Thermal: return "THERMAL";
    case Filter::Crt: return "CRT";
    case Filter::Noir: return "NOIR";
    case Filter::Solarize: return "SOLARIZE";
    case Filter::RetroGreen: return "RETRO GREEN";
    case Filter::RetroAmber: return "RETRO AMBER";
    case Filter::RetroIce: return "RETRO ICE";
    case Filter::RetroCandy: return "RETRO CANDY";
    case Filter::Blueprint: return "BLUEPRINT";
    case Filter::Duotone: return "DUOTONE";
    case Filter::Bloom: return "BLOOM";
    case Filter::Halftone: return "HALFTONE";
    case Filter::HalftoneGreen: return "HT GREEN";
    case Filter::HalftoneRed: return "HT RED";
    case Filter::HalftoneAmber: return "HT AMBER";
    case Filter::HalftoneBlue: return "HT BLUE";
    case Filter::HalftonePink: return "HT PINK";
    case Filter::HalftonePurpleGreen: return "HT PUR/GRN";
    case Filter::HalftoneRedBlue: return "HT RED/BLU";
    case Filter::HalftoneOrangeTeal: return "HT ORG/TEA";
    case Filter::Vignette: return "VIGNETTE";
    case Filter::Glitch: return "GLITCH";
    case Filter::HighKey: return "HIGH KEY";
    case Filter::LowKey: return "LOW KEY";
    case Filter::KodakGold: return "KODAK GOLD";
    case Filter::Portra400: return "PORTRA 400";
    case Filter::Ektar100: return "EKTAR 100";
    case Filter::Kodachrome: return "KODACHROME";
    case Filter::Superia400: return "SUPERIA 400";
    case Filter::Velvia50: return "VELVIA 50";
    case Filter::Pro400H: return "PRO 400H";
    case Filter::AgfaVista: return "AGFA VISTA";
    case Filter::CrossProcess: return "CROSS PROC";
    case Filter::Lomo: return "LOMO";
    case Filter::ExpiredFilm: return "EXPIRED";
    case Filter::FadedMatte: return "FADED";
    case Filter::Sepia: return "SEPIA";
    case Filter::Technicolor: return "TECHNICLR";
    case Filter::Aerochrome: return "AEROCHROME";
    case Filter::BleachBypass: return "BLEACH";
    case Filter::Sunburn: return "SUNBURN";
    case Filter::Super8: return "SUPER 8";
    case Filter::Count: return "ORIGINAL";
    }
    return "ORIGINAL";
}

Filter step_filter(Filter filter, int direction) {
    const int count = static_cast<int>(Filter::Count);
    int value = static_cast<int>(filter);
    value = (value + (direction < 0 ? -1 : 1) + count) % count;
    return static_cast<Filter>(value);
}

void apply_gain_rgb565(std::vector<uint16_t>& pixels, float gain) {
    if (gain <= 0.01f || std::fabs(gain - 1.0f) < 0.01f) return;
    for (auto& px : pixels) {
        uint8_t r, g, b;
        unpack_rgb565(px, r, g, b);
        r = clamp_u8(static_cast<int>(r * gain + 0.5f));
        g = clamp_u8(static_cast<int>(g * gain + 0.5f));
        b = clamp_u8(static_cast<int>(b * gain + 0.5f));
        px = pack_rgb565(r, g, b);
    }
}

void apply_gain_rgb888(std::vector<uint8_t>& pixels, float gain) {
    if (gain <= 0.01f || std::fabs(gain - 1.0f) < 0.01f) return;
    for (auto& ch : pixels) {
        ch = clamp_u8(static_cast<int>(ch * gain + 0.5f));
    }
}

void apply_white_balance_rgb565(std::vector<uint16_t>& pixels, float r_gain, float b_gain) {
    if (std::fabs(r_gain - 1.0f) < 0.01f && std::fabs(b_gain - 1.0f) < 0.01f) return;
    for (auto& px : pixels) {
        uint8_t r, g, b;
        unpack_rgb565(px, r, g, b);
        r = clamp_u8(static_cast<int>(r * r_gain + 0.5f));
        b = clamp_u8(static_cast<int>(b * b_gain + 0.5f));
        px = pack_rgb565(r, g, b);
    }
}

void apply_white_balance_rgb888(std::vector<uint8_t>& pixels, float r_gain, float b_gain) {
    if (std::fabs(r_gain - 1.0f) < 0.01f && std::fabs(b_gain - 1.0f) < 0.01f) return;
    for (size_t i = 0; i + 2 < pixels.size(); i += 3) {
        pixels[i] = clamp_u8(static_cast<int>(pixels[i] * r_gain + 0.5f));
        pixels[i + 2] = clamp_u8(static_cast<int>(pixels[i + 2] * b_gain + 0.5f));
    }
}

void apply_rgb565(std::vector<uint16_t>& pixels, int width, int height, Filter filter) {
    if (filter == Filter::Original || filter == Filter::Count || width <= 0 || height <= 0 ||
        pixels.size() < static_cast<size_t>(width * height)) {
        return;
    }
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const size_t index = static_cast<size_t>(y * width + x);
            uint8_t r = 0, g = 0, b = 0;
            unpack_rgb565(pixels[index], r, g, b);
            transform_pixel(filter, x, y, width, height, r, g, b);
            pixels[index] = pack_rgb565(r, g, b);
        }
    }
}

void apply_rgb888(std::vector<uint8_t>& pixels, int width, int height, Filter filter) {
    if (filter == Filter::Original || filter == Filter::Count || width <= 0 || height <= 0 ||
        pixels.size() < static_cast<size_t>(width * height * 3)) {
        return;
    }
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const size_t index = static_cast<size_t>(y * width + x) * 3;
            transform_pixel(filter, x, y, width, height, pixels[index], pixels[index + 1], pixels[index + 2]);
        }
    }
}

namespace {

// 8-bit sRGB -> linear-light lookup (built once).
const float* srgb_to_linear_lut() {
    static float lut[256];
    static bool init = false;
    if (!init) {
        for (int i = 0; i < 256; ++i) {
            const float c = i / 255.0f;
            lut[i] = (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        init = true;
    }
    return lut;
}

uint8_t linear_to_srgb_u8(float v) {
    if (v <= 0.0f) return 0;
    if (v >= 1.0f) return 255;
    const float s = (v <= 0.0031308f) ? (v * 12.92f) : (1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f);
    return clamp_u8(static_cast<int>(s * 255.0f + 0.5f));
}

// Separable box blur of a single-channel float buffer (radius r), in place.
void box_blur(std::vector<float>& buf, int w, int h, int r) {
    if (r < 1 || w <= 0 || h <= 0) return;
    std::vector<float> tmp(buf.size());
    const float norm = 1.0f / (2 * r + 1);
    for (int y = 0; y < h; ++y) {  // horizontal
        const int row = y * w;
        for (int x = 0; x < w; ++x) {
            float sum = 0.0f;
            for (int d = -r; d <= r; ++d) {
                int sx = x + d;
                if (sx < 0) sx = 0;
                if (sx >= w) sx = w - 1;
                sum += buf[row + sx];
            }
            tmp[row + x] = sum * norm;
        }
    }
    for (int x = 0; x < w; ++x) {  // vertical
        for (int y = 0; y < h; ++y) {
            float sum = 0.0f;
            for (int d = -r; d <= r; ++d) {
                int sy = y + d;
                if (sy < 0) sy = 0;
                if (sy >= h) sy = h - 1;
                sum += tmp[sy * w + x];
            }
            buf[y * w + x] = sum * norm;
        }
    }
}

} // namespace

namespace {
// Boundary radius of a 5-point star (outer points reach `r`, valleys ~0.42 r) at the
// angle of (dx,dy). Used for the star masks.
float star_radius(float dx, float dy, float r) {
    constexpr float kInner = 0.42f;
    constexpr float kSector = 6.2831853f / 5.0f;  // 72 degrees per point
    float t = std::atan2(dy, dx) / kSector;
    t -= std::floor(t);                      // fraction within one sector [0,1)
    const float frac = std::fabs(t - 0.5f) * 2.0f;  // 0 at a valley, 1 at a point
    return r * (kInner + (1.0f - kInner) * frac);
}

// Per-pixel weight of this frame's contribution: 1 = full, 0 = fully masked, with a
// soft `band`-pixel ramp at the mask border so exposures fuse without a hard seam.
// Halves/filled shapes fade into the black side; the inverted shapes keep the centre.
float me_mask_weight(int x, int y, int w, int h, MeMask mask, float band, int r, int cx, int cy) {
    if (band < 1.0f) band = 1.0f;
    switch (mask) {
    case MeMask::LeftHalf: return std::clamp((x - (w / 2.0f - band)) / band, 0.0f, 1.0f);
    case MeMask::RightHalf: return std::clamp(((w / 2.0f + band) - x) / band, 0.0f, 1.0f);
    case MeMask::TopHalf: return std::clamp((y - (h / 2.0f - band)) / band, 0.0f, 1.0f);
    case MeMask::BottomHalf: return std::clamp(((h / 2.0f + band) - y) / band, 0.0f, 1.0f);
    default: break;
    }
    const float dx = static_cast<float>(x - cx);
    const float dy = static_cast<float>(y - cy);
    switch (mask) {
    case MeMask::Circle: {
        const float dist = std::sqrt(dx * dx + dy * dy);
        return std::clamp((dist - r) / band, 0.0f, 1.0f);  // masked inside, fade outward
    }
    case MeMask::CircleInv: {
        const float dist = std::sqrt(dx * dx + dy * dy);
        return std::clamp((r - dist) / band, 0.0f, 1.0f);  // keep inside, mask surround
    }
    case MeMask::Square: {
        const float d = std::max(std::fabs(dx), std::fabs(dy));
        return std::clamp((d - r) / band, 0.0f, 1.0f);
    }
    case MeMask::SquareInv: {
        const float d = std::max(std::fabs(dx), std::fabs(dy));
        return std::clamp((r - d) / band, 0.0f, 1.0f);
    }
    case MeMask::Star: {
        const float dist = std::sqrt(dx * dx + dy * dy);
        return std::clamp((dist - star_radius(dx, dy, r)) / band, 0.0f, 1.0f);
    }
    case MeMask::StarInv: {
        const float dist = std::sqrt(dx * dx + dy * dy);
        return std::clamp((star_radius(dx, dy, r) - dist) / band, 0.0f, 1.0f);
    }
    default: return 1.0f;
    }
}

// Feather band (px) and shape radius for an (w x h) frame, from circle_pct / fade_pct.
void me_band_radius(int w, int h, int circle_pct, int fade_pct, float& band, int& r) {
    const int pct = circle_pct < 10 ? 10 : (circle_pct > 90 ? 90 : circle_pct);
    const int fade = fade_pct < 0 ? 0 : (fade_pct > 100 ? 100 : fade_pct);
    const int shorter = w < h ? w : h;
    r = shorter * pct / 200;                             // shape "radius" = pct% of shorter / 2
    band = std::max(1.0f, shorter * fade / 500.0f);      // 0 => hard edge, 100 => very soft
}
}  // namespace

float me_mask_coverage(int x, int y, int width, int height, MeMask mask, int circle_pct,
                       int fade_pct) {
    if (mask == MeMask::None || width <= 0 || height <= 0) return 1.0f;
    float band;
    int r;
    me_band_radius(width, height, circle_pct, fade_pct, band, r);
    return me_mask_weight(x, y, width, height, mask, band, r, width / 2, height / 2);
}

void me_accumulate(const std::vector<uint8_t>& rgb888, int width, int height, MeMask mask,
                   int circle_pct, int fade_pct, std::vector<float>& acc, std::vector<float>& cov) {
    const int n = width * height;
    if (width <= 0 || height <= 0 || acc.size() != rgb888.size() ||
        cov.size() != static_cast<size_t>(n)) {
        return;  // caller must size/zero acc and cov to match
    }
    const float* lut = srgb_to_linear_lut();
    float band;
    int r;
    me_band_radius(width, height, circle_pct, fade_pct, band, r);
    const int cx = width / 2;
    const int cy = height / 2;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const float wgt =
                mask == MeMask::None ? 1.0f : me_mask_weight(x, y, width, height, mask, band, r, cx, cy);
            if (wgt <= 0.0f) continue;  // fully masked here; coverage unchanged
            const int p = y * width + x;
            const size_t i = static_cast<size_t>(p) * 3;
            acc[i] += lut[rgb888[i]] * wgt;
            acc[i + 1] += lut[rgb888[i + 1]] * wgt;
            acc[i + 2] += lut[rgb888[i + 2]] * wgt;
            cov[p] += wgt;
        }
    }
}

void me_finish(const std::vector<float>& acc, const std::vector<float>& cov, int width,
               int height, float k, int grain, std::vector<uint8_t>& out) {
    const int n = width * height;
    if (width <= 0 || height <= 0 || acc.size() < static_cast<size_t>(n) * 3 ||
        cov.size() != static_cast<size_t>(n)) {
        out.clear();
        return;
    }
    if (k < 0.1f) k = 0.1f;
    out.resize(static_cast<size_t>(n) * 3);
    // Average each pixel over the (fractional) frame coverage it got, then film shoulder.
    // Coverage ~0 (masked in every frame) stays black.
    for (int p = 0; p < n; ++p) {
        const size_t i = static_cast<size_t>(p) * 3;
        const float c = cov[p];
        if (c <= 0.0001f) {
            out[i] = out[i + 1] = out[i + 2] = 0;
            continue;
        }
        const float inv = 1.0f / c;
        out[i] = linear_to_srgb_u8(1.0f - std::exp(-k * acc[i] * inv));
        out[i + 1] = linear_to_srgb_u8(1.0f - std::exp(-k * acc[i + 1] * inv));
        out[i + 2] = linear_to_srgb_u8(1.0f - std::exp(-k * acc[i + 2] * inv));
    }
    // Faint red halation: blur the highlight mask and bleed red into neighbours.
    std::vector<float> hi(static_cast<size_t>(n), 0.0f);
    for (int p = 0; p < n; ++p) {
        const int luma = luminance(out[p * 3], out[p * 3 + 1], out[p * 3 + 2]);
        if (luma > 200) hi[p] = (luma - 200) / 55.0f;  // 0..1
    }
    box_blur(hi, width, height, 3);
    for (int p = 0; p < n; ++p) {
        if (hi[p] > 0.01f) out[p * 3] = clamp_u8(out[p * 3] + static_cast<int>(hi[p] * 110.0f));
    }
    // Grain once over the combined image (same offset on all channels = luminance grain).
    if (grain > 0) {
        const float amp = grain * 0.25f;  // 0..25
        uint32_t rng = 0x1234567u;
        for (int p = 0; p < n; ++p) {
            rng = rng * 1664525u + 1013904223u;
            const float nz = (static_cast<float>((rng >> 9) & 0xffff) / 65535.0f * 2.0f - 1.0f) * amp;
            out[p * 3] = clamp_u8(out[p * 3] + static_cast<int>(nz));
            out[p * 3 + 1] = clamp_u8(out[p * 3 + 1] + static_cast<int>(nz));
            out[p * 3 + 2] = clamp_u8(out[p * 3 + 2] + static_cast<int>(nz));
        }
    }
}

const char* me_mask_name(MeMask m) {
    switch (m) {
    case MeMask::None: return N_("none");
    case MeMask::LeftHalf: return N_("left half");
    case MeMask::RightHalf: return N_("right half");
    case MeMask::TopHalf: return N_("top half");
    case MeMask::BottomHalf: return N_("bottom half");
    case MeMask::Circle: return N_("circle");
    case MeMask::CircleInv: return N_("circle (inv)");
    case MeMask::Square: return N_("square");
    case MeMask::SquareInv: return N_("square (inv)");
    case MeMask::Star: return N_("star");
    case MeMask::StarInv: return N_("star (inv)");
    default: return N_("none");
    }
}

} // namespace tools::camfilter

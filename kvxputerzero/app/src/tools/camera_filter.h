// Creative camera filters for kvxputerzero.
// Filter math adapted from FXCam (imliubo/fxcam-cp0, MIT) with additional filters.

#pragma once

#include <cstdint>
#include <vector>

namespace tools::camfilter {

enum class Filter : uint8_t {
    Original = 0,
    Polaroid,
    GameBoy,
    Mono,
    Vintage,
    Vivid,
    Dramatic,
    Silvertone,
    Comic,
    Neon,
    Thermal,
    Crt,
    Noir,
    Solarize,
    // Small retro-palette sample (not all 88 FXCam variants)
    RetroGreen,
    RetroAmber,
    RetroIce,
    RetroCandy,
    // New vs FXCam named set
    Blueprint,
    Duotone,
    Bloom,
    Halftone,
    HalftoneGreen,
    HalftoneRed,
    HalftoneAmber,
    HalftoneBlue,
    HalftonePink,
    HalftonePurpleGreen,
    HalftoneRedBlue,
    HalftoneOrangeTeal,
    Vignette,
    Glitch,
    HighKey,
    LowKey,
    // Analog film emulations (color-science looks of classic film stocks / processes)
    KodakGold,
    Portra400,
    Ektar100,
    Kodachrome,
    Superia400,
    Velvia50,
    Pro400H,
    AgfaVista,
    CrossProcess,
    Lomo,
    ExpiredFilm,
    FadedMatte,
    Sepia,
    Technicolor,
    Aerochrome,
    BleachBypass,
    Sunburn,
    Super8,
    Count,
};

const char* filter_name(Filter filter);
Filter step_filter(Filter filter, int direction);

void apply_rgb565(std::vector<uint16_t>& pixels, int width, int height, Filter filter);
void apply_rgb888(std::vector<uint8_t>& pixels, int width, int height, Filter filter);

// Software brightness gain (1.0 = unchanged). Applied before filters.
void apply_gain_rgb565(std::vector<uint16_t>& pixels, float gain);
void apply_gain_rgb888(std::vector<uint8_t>& pixels, float gain);

// Software white balance: per-channel red/blue gain (green fixed at 1.0).
// 1.0/1.0 is neutral. Applied after exposure gain, before filters.
void apply_white_balance_rgb565(std::vector<uint16_t>& pixels, float r_gain, float b_gain);
void apply_white_balance_rgb888(std::vector<uint8_t>& pixels, float r_gain, float b_gain);

// Multi-exposure coverage masks: skip part of a frame so the sensor contributes
// nothing there and other exposures fill it cleanly. Only used in multi-exposure mode.
enum class MeMask : uint8_t {
    None,
    LeftHalf,
    RightHalf,
    TopHalf,
    BottomHalf,
    Circle,
    CircleInv,  // keep the centre, mask the surround
    Square,
    SquareInv,
    Star,
    StarInv,
    Count,
};
const char* me_mask_name(MeMask m);

// Kept-weight in [0,1] for one pixel of a (width x height) frame under `mask`: 1 = the
// image is kept here, 0 = fully masked (black), with a soft border whose width grows
// with `fade_pct` (0 = hard edge .. 100 = very soft). `circle_pct` is the shape size
// (10..90) as a percent of the shorter side. Shared by the blend and the live preview
// so what you see is what gets recorded.
float me_mask_coverage(int x, int y, int width, int height, MeMask mask, int circle_pct,
                       int fade_pct);

// Analog multiple-exposure. Add one sRGB888 frame into a linear-light accumulator
// `acc` (same element count as `rgb888`) weighted by per-pixel coverage, and add the
// same weight into `cov` (width*height). `mask` fades each frame's contribution to
// zero across a soft border (halves fade inward, the circle fades outward) so the
// masked region hands off smoothly to whatever other frames cover it instead of
// leaving a hard seam. `circle_pct` is the circle diameter as a percent (10..90) of
// the shorter side. Caller zero-fills acc and cov before the first frame.
void me_accumulate(const std::vector<uint8_t>& rgb888, int width, int height, MeMask mask,
                   int circle_pct, int fade_pct, std::vector<float>& acc, std::vector<float>& cov);
// Resolve the accumulator to an sRGB888 image: average each pixel over its coverage
// (so a region caught by fewer frames keeps full brightness; coverage 0 stays black),
// film shoulder out = 1 - exp(-k*avg), then grain (0..100) and faint red halation.
void me_finish(const std::vector<float>& acc, const std::vector<float>& cov, int width,
               int height, float k, int grain, std::vector<uint8_t>& out);

} // namespace tools::camfilter

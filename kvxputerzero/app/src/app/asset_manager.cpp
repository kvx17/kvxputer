/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "asset_manager.h"

#include "i18n.h"
#include "logger.h"
#include "ui_profile.h"

#if LV_USE_FREETYPE
#include "src/libs/freetype/lv_freetype.h"
#endif

#include <algorithm>
#include <utility>

#ifndef APP_NAME
#define APP_NAME "kvxputerzero"
#endif

#ifndef APP_CMAKE_ASSETS_ROOT
#define APP_CMAKE_ASSETS_ROOT ""
#endif

#ifndef APP_SOURCE_ASSETS_ROOT
#define APP_SOURCE_ASSETS_ROOT "assets"
#endif

namespace app {
namespace {

#if !USE_DESKTOP
constexpr const char* kNotoSansCjkRegular =
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc";
constexpr const char* kNotoSansCjkBold =
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Medium.ttc";
#endif

// Latin + Latin Extended-A (Slovak, Spanish, …). Bundled under assets/fonts/.
constexpr const char* kNotoSansRegular = "NotoSans-Regular.ttf";
constexpr const char* kNotoSansBold = "NotoSans-Bold.ttf";
// Made by scripts/i18n.py fonts.
constexpr const char* kLanguageNamesFonts[] = {"i18n/names.otf", "i18n/names-ar.otf", "i18n/names-hi.otf"};
// Chinese strokes, Arabic dots and Hindi vowel signs merge below this size, so 8-11 px text draws them at 12.
constexpr uint32_t kMinScriptPx = ui::font_px(12);

bool is_script_font(const std::filesystem::path& file) { return file.parent_path().filename() == "i18n"; }
bool is_text_font(const std::filesystem::path& file) { return file.filename().string().starts_with("NotoSans"); }

bool path_exists(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec);
}

std::filesystem::path weakly_canonical_path(const std::filesystem::path& path) {
    std::error_code ec;
    auto canonical = std::filesystem::weakly_canonical(path, ec);
    return ec ? path.lexically_normal() : canonical;
}

#if !USE_DESKTOP
const lv_font_t* fallback_font(uint32_t size) {
    if (size <= 10) {
        return &lv_font_montserrat_10;
    }
    if (size <= 12) {
        return &lv_font_montserrat_12;
    }
    if (size <= 14) {
        return &lv_font_montserrat_14;
    }
    if (size <= 16) {
        return &lv_font_montserrat_16;
    }
    if (size <= 18) {
        return &lv_font_montserrat_18;
    }
    if (size <= 20) {
        return &lv_font_montserrat_20;
    }
    if (size <= 24) {
        return &lv_font_montserrat_24;
    }
#if KVX_UI_LARGE
    if (size <= 28) {
        return &lv_font_montserrat_28;
    }
    if (size <= 32) {
        return &lv_font_montserrat_32;
    }
    if (size <= 36) {
        return &lv_font_montserrat_36;
    }
    if (size <= 40) {
        return &lv_font_montserrat_40;
    }
    return &lv_font_montserrat_48;
#else
    return &lv_font_montserrat_28;
#endif
}
#endif

} // namespace

struct AssetManager::LoadedFont {
    std::filesystem::path path;
    uint32_t size;
    lv_font_t* font;
};

AssetManager::AssetManager(std::string app_name, std::filesystem::path cmake_assets_root) {
    add_root_if_valid(std::move(cmake_assets_root));
    add_root_if_valid(default_cmake_assets_root());
    add_root_if_valid(APP_SOURCE_ASSETS_ROOT);
    add_root_if_valid(std::filesystem::path{"/usr/share"} / app_name);
}

AssetManager::~AssetManager() {
#if LV_USE_FREETYPE
    for (auto& loaded_font : loaded_fonts_) {
        if (loaded_font && loaded_font->font) {
            lv_freetype_font_delete(loaded_font->font);
        }
    }

#endif
}

std::string AssetManager::default_app_name() {
    return APP_NAME;
}

std::filesystem::path AssetManager::default_cmake_assets_root() {
    return APP_CMAKE_ASSETS_ROOT;
}

const std::vector<std::filesystem::path>& AssetManager::roots() const {
    return roots_;
}

std::filesystem::path AssetManager::resolve(const std::filesystem::path& relative_path) const {
    if (relative_path.is_absolute() && path_exists(relative_path)) {
        return weakly_canonical_path(relative_path);
    }

    for (const auto& root : roots_) {
        auto candidate = root / relative_path;
        if (path_exists(candidate)) {
            return weakly_canonical_path(candidate);
        }
    }

    return {};
}

std::filesystem::path AssetManager::resolve_font(const std::filesystem::path& file_name) const {
    return resolve(std::filesystem::path{"fonts"} / file_name);
}

lv_font_t* AssetManager::load_font(const std::filesystem::path& file_name, uint32_t size) {
    return load_font_px(file_name, ui::font_px(size));
}

lv_font_t* AssetManager::load_font_px(const std::filesystem::path& file_name, uint32_t size) {
#if LV_USE_FREETYPE
    auto path = resolve_font(file_name);
    if (path.empty()) {
        LOG_WARN("font asset not found: {}", file_name.string());
        return nullptr;
    }

    auto existing = std::find_if(loaded_fonts_.begin(), loaded_fonts_.end(), [&](const auto& loaded_font) {
        return loaded_font && loaded_font->path == path && loaded_font->size == size;
    });
    if (existing != loaded_fonts_.end()) {
        return (*existing)->font;
    }

    lv_font_t* font = lv_freetype_font_create(path.string().c_str(),
                                              LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
                                              is_script_font(path) ? std::max(size, kMinScriptPx) : size,
                                              LV_FREETYPE_FONT_STYLE_NORMAL);
    if (!font) {
        LOG_WARN("failed to load freetype font: {}", path.string());
        return nullptr;
    }

    loaded_fonts_.push_back(std::make_unique<LoadedFont>(LoadedFont{path, size, font}));
    LOG_INFO("loaded freetype font: {} ({})", path.string(), size);
    if (is_text_font(path)) link_fallbacks(font, size);
    return font;
#else
    LV_UNUSED(file_name);
    LV_UNUSED(size);
    LOG_WARN("FreeType font loading requested but LV_USE_FREETYPE is disabled");
    return nullptr;
#endif
}

void AssetManager::load_language(const std::string& code) {
    const auto path = code == "en" ? std::filesystem::path{} : resolve("i18n/" + code + ".mo");
    if ((code != "en" && path.empty()) || !i18n::load(path.string())) {
        i18n::load("");
        LOG_WARN("no usable catalog for language {}; using English", code);
    }

    script_font_ = "i18n/" + code + ".otf";
    if (resolve_font(script_font_).empty()) script_font_.clear();
    std::vector<std::pair<lv_font_t*, uint32_t>> text_fonts; // linking adds to loaded_fonts_
    for (const auto& f : loaded_fonts_) {
        if (is_text_font(f->path)) text_fonts.emplace_back(f->font, f->size);
    }
    for (const auto& [font, size] : text_fonts) link_fallbacks(font, size);
}

void AssetManager::link_fallbacks(lv_font_t* font, uint32_t size) {
#if USE_DESKTOP
    const lv_font_t* next = nullptr;
#else
    const lv_font_t* next = fallback_font(size);
#endif
    std::vector<std::string> files(std::begin(kLanguageNamesFonts), std::end(kLanguageNamesFonts));
    if (!script_font_.empty()) files.push_back(script_font_);
    for (const auto& file : files) {
        if (auto* extra = load_font_px(file, size)) {
            extra->fallback = next;
            next = extra;
        }
    }
    font->fallback = next;
}

lv_font_t* AssetManager::load_standard_font(uint32_t size, StandardFontWeight weight) {
#if LV_USE_FREETYPE
    size = ui::font_px(size);
    const char* bundled =
        weight == StandardFontWeight::Regular ? kNotoSansRegular : kNotoSansBold;
    auto* font = load_font_px(bundled, size);
    if (!font && weight == StandardFontWeight::Bold) {
        // Bold missing → Regular still covers the same glyphs.
        font = load_font_px(kNotoSansRegular, size);
    }
#if !USE_DESKTOP
    if (!font) {
        const char* cjk = weight == StandardFontWeight::Regular ? kNotoSansCjkRegular
                                                                : kNotoSansCjkBold;
        // load_font only resolves under assets/fonts/; try absolute path via resolve().
        auto path = resolve(cjk);
        if (path.empty() && path_exists(cjk)) path = cjk;
        if (!path.empty()) {
            auto existing =
                std::find_if(loaded_fonts_.begin(), loaded_fonts_.end(), [&](const auto& lf) {
                    return lf && lf->path == path && lf->size == size;
                });
            if (existing != loaded_fonts_.end()) {
                font = (*existing)->font;
            } else {
                font = lv_freetype_font_create(path.string().c_str(),
                                               LV_FREETYPE_FONT_RENDER_MODE_BITMAP, size,
                                               LV_FREETYPE_FONT_STYLE_NORMAL);
                if (font) {
                    loaded_fonts_.push_back(
                        std::make_unique<LoadedFont>(LoadedFont{path, size, font}));
                    link_fallbacks(font, size);
                }
            }
        }
    }
#else
    LV_UNUSED(weight);
#endif
    return font;
#else
    LV_UNUSED(size);
    LV_UNUSED(weight);
    return nullptr;
#endif
}

void AssetManager::add_root_if_valid(std::filesystem::path path) {
    if (path.empty()) {
        return;
    }

    path = weakly_canonical_path(path);
    if (!path_exists(path)) {
        return;
    }

    auto it = std::find(roots_.begin(), roots_.end(), path);
    if (it == roots_.end()) {
        roots_.push_back(std::move(path));
    }
}

} // namespace app

/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "lvgl.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace app {

enum class StandardFontWeight {
    Regular,
    Bold,
};

class AssetManager {
public:
    explicit AssetManager(std::string app_name = default_app_name(),
                          std::filesystem::path cmake_assets_root = default_cmake_assets_root());
    ~AssetManager();

    AssetManager(const AssetManager&) = delete;
    AssetManager& operator=(const AssetManager&) = delete;

    static std::string default_app_name();
    static std::filesystem::path default_cmake_assets_root();

    const std::vector<std::filesystem::path>& roots() const;
    std::filesystem::path resolve(const std::filesystem::path& relative_path) const;
    std::filesystem::path resolve_font(const std::filesystem::path& file_name) const;

    // `size` is in compact-profile pixels; it is scaled for the UI profile (ui::font_px).
    lv_font_t* load_font(const std::filesystem::path& file_name, uint32_t size);
    // Switch the UI language (i18n::kLanguages code). Screens built afterwards use it.
    void load_language(const std::string& code);
    lv_font_t* load_standard_font(uint32_t size,
                                  StandardFontWeight weight = StandardFontWeight::Bold);

private:
    struct LoadedFont;

    void add_root_if_valid(std::filesystem::path path);
    // Exact pixel size, no profile scaling.
    lv_font_t* load_font_px(const std::filesystem::path& file_name, uint32_t px);
    // Characters Noto Sans lacks come from the active language's font, then the language names' font.
    void link_fallbacks(lv_font_t* font, uint32_t size);

    std::vector<std::filesystem::path> roots_;
    std::vector<std::unique_ptr<LoadedFont>> loaded_fonts_;
    std::string script_font_; // "i18n/<code>.otf", empty when Noto Sans covers the language
};

} // namespace app

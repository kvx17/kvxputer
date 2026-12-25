#include "kvx_style.h"

#include "device_traits.h"
#include "i18n.h"

#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

#include "src/misc/lv_text_ap.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <unordered_map>

namespace view {
namespace {

int luminance(lv_color_t c) {
    // Approximate Rec. 601 luma on 8-bit channels.
    return (static_cast<int>(c.red) * 299 + static_cast<int>(c.green) * 587 +
            static_cast<int>(c.blue) * 114) /
           1000;
}

lv_obj_t* row_child_by_role(lv_obj_t* row, uintptr_t role) {
    const uint32_t n = lv_obj_get_child_count(row);
    for (uint32_t i = 0; i < n; ++i) {
        auto* child = lv_obj_get_child(row, i);
        if (reinterpret_cast<uintptr_t>(lv_obj_get_user_data(child)) == role) {
            return child;
        }
    }
    return nullptr;
}

constexpr uintptr_t kRoleIcon   = 1;
constexpr uintptr_t kRoleSwatch = 2;
constexpr uintptr_t kRoleLabel  = 3;
constexpr uintptr_t kRoleLabelStatic = 4;  // label apply_row_state must not recolor
constexpr uintptr_t kRoleLabelAccent = 6;  // accent name; large UI turns it ink while selected (green on grey is unreadable)
constexpr uintptr_t kRoleSubtitle = 5;     // add_row_subtitle line

} // namespace

KvxTokens make_tokens(uint32_t main_rgb, uint32_t accent_rgb, uint32_t bg_rgb) {
    KvxTokens t{};
    t.main = lv_color_hex(main_rgb);
    t.accent = lv_color_hex(accent_rgb);
    t.bg = lv_color_hex(bg_rgb);
    t.light_bg = luminance(t.bg) > 140;

    if (t.light_bg) {
        t.ink = lv_color_mix(t.main, lv_color_hex(0x000000), 70);
        t.icon_idle = t.main;
    } else {
        t.ink = lv_color_hex(0xF0F0F0);
        t.icon_idle = lv_color_mix(lv_color_hex(0xFFFFFF), t.main, 150);
    }

    t.ink_dim = lv_color_mix(t.ink, t.bg, 150);
    t.bar = lv_color_mix(t.main, t.bg, 26);
    t.surface = lv_color_mix(t.main, t.bg, 44);
    t.surface_sel = lv_color_mix(t.main, t.bg, 130);
    t.rule = lv_color_mix(t.main, t.bg, 90);

    const int accent_delta = luminance(t.accent) - luminance(t.surface_sel);
    t.icon_sel = (accent_delta > 70 || accent_delta < -70) ? t.accent : t.ink;
    return t;
}

lv_base_dir_t language_dir() {
    return i18n::is_rtl() ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR;
}

bool is_rtl(const lv_obj_t* obj) {
    return obj && lv_obj_get_style_base_dir(obj, LV_PART_MAIN) == LV_BASE_DIR_RTL;
}

void align(lv_obj_t* obj, lv_align_t align, int32_t x, int32_t y) {
    const bool right = align == LV_ALIGN_TOP_RIGHT || align == LV_ALIGN_RIGHT_MID || align == LV_ALIGN_BOTTOM_RIGHT;
    lv_obj_align(obj, align, right && is_rtl(lv_obj_get_parent(obj)) ? -x : x, y);
}

void set_pad_start(lv_obj_t* obj, int32_t pad) {
    if (is_rtl(obj)) lv_obj_set_style_pad_right(obj, pad, 0);
    else lv_obj_set_style_pad_left(obj, pad, 0);
}

void set_placeholder(lv_obj_t* textarea, const char* text) {
    std::string joined(lv_text_ap_calc_bytes_count(text) + 1, '\0');
    lv_text_ap_proc(text, joined.data());
    lv_textarea_set_placeholder_text(textarea, joined.c_str());
}

const char* device_key_hint(const char* text) {
    if (!ui::kLarge || !text) return text;
    static std::unordered_map<std::string, std::string> cache;
    auto [it, inserted] = cache.try_emplace(text);
    if (!inserted) return it->second.c_str();
    std::string s = text;
    auto replace_all = [&](const std::string& from, const std::string& to) {
        for (size_t p = s.find(from); p != std::string::npos; p = s.find(from, p + to.size())) s.replace(p, from.size(), to);
    };
    // Cardputer arrow keys (bare F/X/Z/C) are plain letters here: name the arrows.
    // "+F/X" (a chord such as Fn+F/X) is a real letter shortcut and stays.
    auto replace_keys = [&](const std::string& from, const std::string& to) {
        for (size_t p = s.find(from); p != std::string::npos; p = s.find(from, p + 1)) {
            if (p > 0 && s[p - 1] == '+') continue;
            s.replace(p, from.size(), to);
        }
    };
    replace_keys("F/X/Z/C arrows", "Arrows move");
    replace_keys("F/X/Z/C", "Arrows");
    replace_keys("Z/C", "Left/Right");
    replace_keys("F/X", "Up/Down");
    replace_all("Fn + key types", "Type on the keyboard");
    replace_all("Fn+", "Alt+");
    replace_all("Sym+S", ":");
    // Help text written for the Zero names the device; say which one this is.
    replace_all("Cardputer Zero", platform::kDevice.name);
    for (const char* w : {"this ", "the ", "This ", "The "})
        replace_all(std::string(w) + "Zero", w + std::string(platform::kDevice.short_name));
    replace_all("Zero's", std::string(platform::kDevice.short_name) + "'s");
    // Drop "Sym=…" parts; these hints separate their parts with two spaces.
    std::string out;
    for (size_t p = 0; p <= s.size();) {
        size_t q = s.find("  ", p);
        if (q == std::string::npos) q = s.size();
        const std::string part = s.substr(p, q - p);
        if (!part.empty() && part.rfind("Sym=", 0) != 0) out += (out.empty() ? "" : "  ") + part;
        p = q + 2;
    }
    s = std::move(out);
    it->second = std::move(s);
    return it->second.c_str();
}

void set_label_text(lv_obj_t* label, const char* text) {
    if (i18n::is_rtl()) {
        const bool rtl = i18n::has_rtl_letters(text);
        lv_obj_set_style_base_dir(label, rtl ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, 0);
        if (lv_obj_get_style_text_align(label, LV_PART_MAIN) == LV_TEXT_ALIGN_AUTO) {
            const bool mirrored = is_rtl(lv_obj_get_parent(label));
            lv_obj_set_style_text_align(label, mirrored ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
        }
    }
    if (ui::kLarge && text) {
        // Desktop Linux: show paths under $HOME as "~/..." so long ones fit the row.
        static const std::string home = [] {
            const char* h = std::getenv("HOME");
            std::string s = h ? h : "";
            while (s.size() > 1 && s.back() == '/') s.pop_back();
            return s == "/" ? std::string() : s;
        }();
        if (!home.empty() && std::strstr(text, home.c_str())) {
            std::string t = text;
            for (size_t p = t.find(home); p != std::string::npos; p = t.find(home, p + 1)) {
                const char next = p + home.size() < t.size() ? t[p + home.size()] : '\0';
                // Only the whole folder name: /home/kvx or /home/kvx/..., not /home/kvxother.
                if (next == '/' || next == '\0' || next == ' ' || next == '\n' || next == ')') t.replace(p, home.size(), "~");
            }
            lv_label_set_text(label, t.c_str());
            return;
        }
    }
    lv_label_set_text(label, text);
}

int widest_word(const char* text, const lv_font_t* font) {
    int widest = 0;
    std::istringstream words(text);
    for (std::string word; words >> word;) {
        lv_point_t size{};
        lv_text_get_size(&size, word.c_str(), font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        widest = std::max(widest, static_cast<int>(size.x));
    }
    return widest;
}

uint32_t mirror_key(const lv_obj_t* obj, uint32_t key) {
    if (!is_rtl(obj)) return key;
    switch (key) {
    case LV_KEY_LEFT: case 'z': case 'Z': return LV_KEY_RIGHT;
    case LV_KEY_RIGHT: case 'c': case 'C': return LV_KEY_LEFT;
    default: return key;
    }
}

void style_bar(lv_obj_t* obj, const KvxTokens& tokens) {
    if (!obj) return;
    lv_obj_set_style_bg_color(obj, tokens.bar, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
}

void style_tile(lv_obj_t* obj, int radius) {
    if (!obj) return;
    lv_obj_remove_style_all(obj);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_opa(obj, LV_OPA_COVER, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

void apply_tile_state(lv_obj_t* tile,
                      lv_obj_t* icon,
                      lv_obj_t* label,
                      lv_obj_t* badge,
                      const TileState& state,
                      const KvxTokens& tokens) {
    if (!tile) return;

    const bool selected = state.selected;
    lv_obj_set_style_bg_color(tile, selected ? tokens.surface_sel : tokens.surface, 0);
    if (selected) {
        lv_obj_set_style_border_width(tile, ui::px(2), 0);
        lv_obj_set_style_border_color(tile, tokens.accent, 0);
    } else {
        lv_obj_set_style_border_width(tile, 0, 0);
    }

    const lv_opa_t content_opa =
        (state.kind == TileKind::ComingSoon)
            ? (selected ? static_cast<lv_opa_t>(LV_OPA_70) : static_cast<lv_opa_t>(LV_OPA_40 + 5))
            : LV_OPA_COVER;

    if (icon) {
        lv_obj_set_style_text_color(icon, selected ? tokens.icon_sel : tokens.icon_idle, 0);
        lv_obj_set_style_opa(icon, content_opa, 0);
    }
    if (label) {
        lv_obj_set_style_text_color(label, selected ? tokens.ink : tokens.ink_dim, 0);
        lv_obj_set_style_opa(label, content_opa, 0);
    }
    if (badge) {
        if (state.kind == TileKind::ComingSoon) {
            lv_label_set_text(badge, ICON_BULLDOZER);
            lv_obj_clear_flag(badge, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_text_color(badge, tokens.ink_dim, 0);
            lv_obj_set_style_opa(badge, LV_OPA_COVER, 0);
        } else if (state.kind == TileKind::UseStock) {
            lv_label_set_text(badge, ICON_BADGE_STOCK);
            lv_obj_clear_flag(badge, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_text_color(badge, tokens.ink_dim, 0);
            lv_obj_set_style_opa(badge, LV_OPA_COVER, 0);
        } else {
            lv_obj_add_flag(badge, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

lv_obj_t* make_list(lv_obj_t* parent, int top) {
    auto* list = lv_obj_create(parent);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, kScreenWidth, kContentHeight - top);
    lv_obj_align(list, LV_ALIGN_TOP_MID, 0, top);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, ui::px(2), 0);
    lv_obj_set_style_pad_top(list, ui::px(4), 0);
    lv_obj_set_style_pad_bottom(list, ui::px(4), 0);
    lv_obj_set_style_pad_left(list, ui::px(6), 0);
    lv_obj_set_style_pad_right(list, ui::px(6), 0);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    return list;
}

namespace {
// HackberryPi touch / mouse on shared list rows: pointing at a row moves the screen's
// selection there (as arrow keys), clicking the selected row sends Enter. Rows whose
// screen registered its own click handler are left to that handler.
void on_list_row_pointer(lv_event_t* e);

bool has_row_pointer(lv_obj_t* obj) {
    for (uint32_t i = 0; i < lv_obj_get_event_count(obj); ++i)
        if (lv_event_dsc_get_cb(lv_obj_get_event_dsc(obj, i)) == on_list_row_pointer) return true;
    return false;
}

void on_list_row_pointer(lv_event_t* e) {
    auto* row = static_cast<lv_obj_t*>(lv_event_get_current_target(e));
    const bool click = lv_event_get_code(e) == LV_EVENT_CLICKED;
    if (click) {
        for (uint32_t i = 0; i < lv_obj_get_event_count(row); ++i)
            if (lv_event_dsc_get_cb(lv_obj_get_event_dsc(row, i)) != on_list_row_pointer) return;
    }
    // Count only pointer rows: header labels between them are skipped by the screen's keys too.
    auto* list = lv_obj_get_parent(row);
    int selected = -1, index = -1, n = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(list); ++i) {
        auto* child = lv_obj_get_child(list, static_cast<int32_t>(i));
        if (!has_row_pointer(child)) continue;
        if (lv_obj_has_state(child, LV_STATE_CHECKED)) selected = n;
        if (child == row) index = n;
        ++n;
    }
    if (selected < 0 || index < 0) return; // this screen does not track selection on the rows
    const int delta = index - selected;
    if (delta == 0 && !click) return;
    // Screens often rebuild their rows on a key: send the keys after this event, not inside it.
    const intptr_t packed = delta * 2 + (click && delta == 0 ? 1 : 0);
    lv_async_call(
        [](void* p) {
            const auto v = reinterpret_cast<intptr_t>(p);
            if (v & 1) return platform::deliver_screen_key(LV_KEY_ENTER);
            const intptr_t d = v / 2;
            for (intptr_t i = 0; i < (d < 0 ? -d : d); ++i) platform::deliver_screen_key(d > 0 ? LV_KEY_DOWN : LV_KEY_UP);
        },
        reinterpret_cast<void*>(packed));
}
} // namespace

void add_row_pointer(lv_obj_t* row) {
    if (!ui::kLarge || !row) return;
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(row, on_list_row_pointer, LV_EVENT_HOVER_OVER, nullptr);
    lv_obj_add_event_cb(row, on_list_row_pointer, LV_EVENT_CLICKED, nullptr);
}

lv_obj_t* make_list_row(lv_obj_t* list,
                        const char* text,
                        const char* icon,
                        const lv_font_t* font,
                        const lv_font_t* icon_font,
                        const KvxTokens& tokens,
                        uint32_t swatch_rgb,
                        const char* detail,
                        const lv_font_t* detail_font) {
    auto* row = lv_obj_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, kScreenWidth - ui::px(12), kListRowH);
    lv_obj_set_style_radius(row, ui::px(5), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_border_opa(row, LV_OPA_COVER, 0);
    set_pad_start(row, ui::px(8));
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, ui::px(6), 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    add_row_pointer(row);

    if (icon && icon[0] != '\0') {
        auto* icon_label = lv_label_create(row);
        lv_label_set_text(icon_label, icon);
        lv_obj_set_user_data(icon_label, reinterpret_cast<void*>(kRoleIcon));
        if (icon_font) {
            lv_obj_set_style_text_font(icon_label, icon_font, 0);
        }
        lv_obj_set_style_text_color(icon_label, tokens.icon_idle, 0);
    }

    if (swatch_rgb != 0) {
        auto* swatch = lv_label_create(row);
        lv_label_set_text(swatch, ICON_DOT);
        lv_obj_set_user_data(swatch, reinterpret_cast<void*>(kRoleSwatch));
        if (icon_font) {
            lv_obj_set_style_text_font(swatch, icon_font, 0);
        }
        lv_obj_set_style_text_color(swatch, lv_color_hex(swatch_rgb), 0);
    }

    const bool has_detail = detail && detail[0] != '\0';
    auto* label = lv_label_create(row);
    set_label_text(label, text ? text : "");
    // With a detail suffix, the main text is the accent-coloured name and must
    // survive selection recolouring, so tag it static.
    lv_obj_set_user_data(label, reinterpret_cast<void*>(has_detail ? kRoleLabelAccent : kRoleLabel));
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT); // apply_row_state scrolls the selected row
    lv_obj_set_flex_grow(label, 1);
    lv_obj_set_height(label, lv_font_get_line_height(font ? font : KVX_FONT(14)));
    lv_obj_set_style_text_font(label, font ? font : KVX_FONT(14), 0);
    lv_obj_set_style_text_color(label, has_detail ? tokens.accent : tokens.ink_dim, 0);

    if (has_detail) {
        auto* det = lv_label_create(row);
        set_label_text(det, detail);
        lv_obj_set_user_data(det, reinterpret_cast<void*>(kRoleLabelStatic));
        lv_label_set_long_mode(det, LV_LABEL_LONG_CLIP);
        if (ui::kLarge) {
            // A long value (a folder path) must not push the row's name out of view.
            const lv_font_t* df = detail_font ? detail_font : (font ? font : KVX_FONT(14));
            lv_obj_set_style_max_width(det, LV_PCT(55), 0);
            lv_obj_set_height(det, lv_font_get_line_height(df)); // one line, then "…"
            lv_label_set_long_mode(det, LV_LABEL_LONG_DOT);
        }
        lv_obj_set_style_text_font(det, detail_font ? detail_font : (font ? font : KVX_FONT(14)), 0);
        lv_obj_set_style_text_color(det, tokens.ink_dim, 0);
    }

    apply_row_state(row, false, tokens);
    return row;
}

void add_row_subtitle(lv_obj_t* row, const char* text, const lv_font_t* font, const KvxTokens& tokens) {
    if (!row || !text || !text[0]) return;
    constexpr int kSubH = 26;
    lv_obj_set_height(row, kListRowH + kSubH);
    lv_obj_set_style_pad_bottom(row, kSubH, 0); // the flex row centres the title in the top part
    auto* sub = lv_label_create(row);
    lv_obj_add_flag(sub, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_user_data(sub, reinterpret_cast<void*>(kRoleSubtitle));
    if (font) lv_obj_set_style_text_font(sub, font, 0);
    lv_obj_set_style_text_color(sub, tokens.ink_dim, 0);
    lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
    lv_obj_set_width(sub, lv_pct(96));
    set_label_text(sub, text);
    lv_obj_align(sub, LV_ALIGN_BOTTOM_LEFT, 0, kSubH - 8);
}

void apply_row_state(lv_obj_t* row, bool selected, const KvxTokens& tokens) {
    if (!row) return;
    if (selected) lv_obj_add_state(row, LV_STATE_CHECKED); // lets a tap find the selected row
    else lv_obj_remove_state(row, LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(row, selected ? tokens.surface_sel : tokens.surface, 0);
    if (selected) {
        lv_obj_set_style_border_width(row, ui::px(1), 0);
        lv_obj_set_style_border_color(row, tokens.accent, 0);
    } else {
        lv_obj_set_style_border_width(row, 0, 0);
    }

    {
        const uint32_t n = lv_obj_get_child_count(row);
        for (uint32_t i = 0; i < n; ++i) {
            auto* child = lv_obj_get_child(row, i);
            const auto role = reinterpret_cast<uintptr_t>(lv_obj_get_user_data(child));
            if (role == kRoleIcon) {
                lv_obj_set_style_text_color(child, selected ? tokens.icon_sel : tokens.icon_idle, 0);
            } else if (role == kRoleSubtitle) {
                lv_obj_set_style_text_color(child, selected ? tokens.ink : tokens.ink_dim, 0);
            } else if (role == kRoleLabelAccent && ui::kLarge) {
                lv_obj_set_style_text_color(child, selected ? tokens.ink : tokens.accent, 0);
            }
        }
    }
    if (auto* label = row_child_by_role(row, kRoleLabel)) {
        lv_obj_set_style_text_color(label, selected ? tokens.ink : tokens.ink_dim, 0);
        const auto mode = lv_label_get_long_mode(label);
        if (mode == LV_LABEL_LONG_DOT || mode == LV_LABEL_LONG_SCROLL_CIRCULAR) {
            const auto want = selected ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_DOT;
            if (mode != want) lv_label_set_long_mode(label, want);
        }
    }
}

void tint_row_text(lv_obj_t* row, lv_color_t color) {
    if (!row) return;
    const uint32_t n = lv_obj_get_child_count(row);
    for (uint32_t i = 0; i < n; ++i) {
        auto* child = lv_obj_get_child(row, i);
        const auto role = reinterpret_cast<uintptr_t>(lv_obj_get_user_data(child));
        if (role == kRoleIcon || role == kRoleLabel) {
            lv_obj_set_style_text_color(child, color, 0);
        }
    }
}

void append_row_inline_icons(lv_obj_t* row,
                             const char* const* icons,
                             size_t count,
                             const lv_font_t* font,
                             const lv_font_t* icon_font,
                             const KvxTokens& tokens) {
    if (!row || !icons || count == 0) return;
    // make_list_row gives the title flex_grow=1, which would shove trailing
    // icons to the far right — shrink-wrap the title so icons sit beside it.
    if (auto* label = row_child_by_role(row, kRoleLabel)) {
        lv_obj_set_flex_grow(label, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    }
    for (size_t i = 0; i < count; ++i) {
        const char* glyph = icons[i];
        if (!glyph || !glyph[0]) continue;
        if (i > 0) {
            auto* plus = lv_label_create(row);
            lv_label_set_text(plus, "+");
            // Same role/color as the flanking icons so selection keeps them matched.
            lv_obj_set_user_data(plus, reinterpret_cast<void*>(kRoleIcon));
            lv_obj_set_style_text_font(plus, font ? font : KVX_FONT(14), 0);
            lv_obj_set_style_text_color(plus, tokens.icon_idle, 0);
        }
        auto* ic = lv_label_create(row);
        lv_label_set_text(ic, glyph);
        lv_obj_set_user_data(ic, reinterpret_cast<void*>(kRoleIcon));
        if (icon_font) lv_obj_set_style_text_font(ic, icon_font, 0);
        lv_obj_set_style_text_color(ic, tokens.icon_idle, 0);
    }
}

void apply_log_row_state(lv_obj_t* row, bool selected, const KvxTokens& tokens) {
    if (!row) return;
    // Log cursor: thin left rule + brighter ink — not a full menu pill bar.
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(row, 0, 0);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_LEFT, 0);
    if (selected) {
        lv_obj_set_style_border_width(row, ui::px(2), 0);
        lv_obj_set_style_border_color(row, tokens.accent, 0);
        lv_obj_set_style_border_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_left(row, ui::px(6), 0);
    } else {
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_left(row, ui::px(4), 0);
    }
    if (auto* label = row_child_by_role(row, kRoleLabel)) {
        lv_obj_set_style_text_color(label, selected ? tokens.ink : tokens.ink_dim, 0);
    } else if (lv_obj_get_child_count(row) > 0) {
        if (auto* child = lv_obj_get_child(row, 0)) {
            lv_obj_set_style_text_color(child, selected ? tokens.ink : tokens.ink_dim, 0);
        }
    }
}

lv_obj_t* make_log_row(lv_obj_t* list, const lv_font_t* font, const KvxTokens& tokens) {
    auto* row = lv_obj_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, kScreenWidth - ui::px(12), ui::px(14));
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_left(row, ui::px(4), 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    auto* label = lv_label_create(row);
    lv_label_set_text(label, "");
    lv_obj_set_user_data(label, reinterpret_cast<void*>(kRoleLabel));
    lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(label, kScreenWidth - ui::px(22));
    lv_obj_set_style_text_font(label, font ? font : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(label, tokens.ink_dim, 0);
    lv_obj_align(label, LV_ALIGN_LEFT_MID, 0, 0);
    return row;
}

lv_obj_t* make_panel(lv_obj_t* parent, int top, const KvxTokens& tokens) {
    auto* panel = lv_obj_create(parent);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, kScreenWidth - ui::px(8), kContentHeight - top - ui::px(2));
    lv_obj_align(panel, LV_ALIGN_TOP_MID, 0, top);
    lv_obj_set_style_radius(panel, ui::px(5), 0);
    lv_obj_set_style_bg_color(panel, tokens.surface, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(panel, 0, 0);
    lv_obj_set_style_pad_left(panel, ui::px(8), 0);
    lv_obj_set_style_pad_right(panel, ui::px(8), 0);
    lv_obj_set_style_pad_top(panel, ui::px(8), 0);
    lv_obj_set_style_pad_bottom(panel, ui::px(10), 0);
    lv_obj_set_style_clip_corner(panel, true, 0);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(panel, ui::px(2), 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(panel, LV_DIR_VER);
    return panel;
}

lv_obj_t* make_doc_body(lv_obj_t* panel, const lv_font_t* font, const KvxTokens& tokens) {
    auto* label = lv_label_create(panel);
    lv_label_set_text(label, "");
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_base_dir(label, LV_BASE_DIR_AUTO, 0); // translated or English
    lv_obj_set_width(label, kScreenWidth - ui::px(24));
    lv_obj_set_style_text_font(label, font ? font : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(label, tokens.ink, 0);
    // Margins keep glyphs inside the rounded clip while the panel scrolls.
    lv_obj_set_style_margin_top(label, ui::px(2), 0);
    lv_obj_set_style_margin_bottom(label, ui::px(4), 0);
    return label;
}

lv_obj_t* make_kv_row(lv_obj_t* parent,
                      const char* label,
                      const char* value,
                      const lv_font_t* font,
                      const KvxTokens& tokens) {
    auto* row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(row, ui::px(6), 0);
    lv_obj_set_style_pad_top(row, ui::px(1), 0);
    lv_obj_set_style_pad_bottom(row, ui::px(1), 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    auto* key = lv_label_create(row);
    lv_label_set_text(key, label ? label : "");
    lv_obj_set_style_text_font(key, font ? font : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(key, tokens.ink_dim, 0);
    // Large profile: room for "Hardware" / "Sentences" without breaking inside a word.
    lv_obj_set_width(key, ui::kLarge ? std::max(ui::px(90), widest_word(label ? label : "", font ? font : KVX_FONT(12)))
                                     : ui::px(64));
    lv_label_set_long_mode(key, LV_LABEL_LONG_WRAP);

    auto* val = lv_label_create(row);
    set_label_text(val, value ? value : "");
    lv_obj_set_user_data(val, reinterpret_cast<void*>(kRoleLabel));
    lv_obj_set_style_text_font(val, font ? font : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(val, tokens.ink, 0);
    lv_obj_set_flex_grow(val, 1);
    // Wrap so long GPS/power errors stay readable on the 320px panel (scrolls).
    lv_label_set_long_mode(val, LV_LABEL_LONG_WRAP);
    return row;
}

namespace {

lv_color_t pill_color(StatusPillKind kind, const KvxTokens& tokens) {
    switch (kind) {
    case StatusPillKind::Ok:
        return tokens.accent;
    case StatusPillKind::Missing:
        return tokens.ink_dim;
    case StatusPillKind::Error:
        return lv_color_hex(0xE08080);
    case StatusPillKind::Busy:
        return tokens.main;
    case StatusPillKind::Idle:
    default:
        return tokens.rule;
    }
}

} // namespace

lv_obj_t* make_status_pill(lv_obj_t* parent,
                           const char* text,
                           StatusPillKind kind,
                           const lv_font_t* font,
                           const KvxTokens& tokens) {
    auto* pill = lv_obj_create(parent);
    lv_obj_remove_style_all(pill);
    lv_obj_set_height(pill, ui::px(14));
    lv_obj_set_width(pill, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(pill, ui::px(4), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_left(pill, ui::px(6), 0);
    lv_obj_set_style_pad_right(pill, ui::px(6), 0);
    lv_obj_set_style_pad_top(pill, ui::px(1), 0);
    lv_obj_set_style_pad_bottom(pill, ui::px(1), 0);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE);

    auto* label = lv_label_create(pill);
    lv_label_set_text(label, text ? text : "");
    lv_obj_set_style_text_font(label, font ? font : KVX_FONT(12), 0);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);

    set_status_pill(pill, text, kind, tokens);
    return pill;
}

void set_status_pill(lv_obj_t* pill, const char* text, StatusPillKind kind, const KvxTokens& tokens) {
    if (!pill) return;
    const lv_color_t c = pill_color(kind, tokens);
    lv_obj_set_style_bg_color(pill, lv_color_mix(c, tokens.bg, 90), 0);
    if (auto* label = lv_obj_get_child(pill, 0)) {
        if (text) lv_label_set_text(label, text);
        lv_obj_set_style_text_color(label, c, 0);
    }
}

lv_obj_t* make_line_input(lv_obj_t* parent,
                          const KvxTokens& tokens,
                          const lv_font_t* font,
                          int width) {
    const lv_font_t* use = font ? font : KVX_FONT(12);
    // CJK faces report a tall em box. ASCII entry fits Montserrat, and the
    // glyphs stay inside a single row on this panel.
    if (lv_font_get_line_height(use) > (ui::kLarge ? 48 : 16)) {
        use = KVX_FONT(12);
    }
    const int line = lv_font_get_line_height(use);
    constexpr int kPadV = ui::px(2);
    constexpr int kBorder = ui::px(1);

    auto* ta = lv_textarea_create(parent);
    lv_obj_set_width(ta, width);
    lv_obj_set_style_base_dir(ta, LV_BASE_DIR_LTR, 0); // the keyboard types Latin letters
    lv_obj_set_style_text_font(ta, use, LV_PART_MAIN);
    lv_obj_set_style_text_font(ta, use, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_pad_top(ta, kPadV, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(ta, kPadV, LV_PART_MAIN);
    lv_obj_set_style_pad_left(ta, ui::px(4), LV_PART_MAIN);
    lv_obj_set_style_pad_right(ta, ui::px(4), LV_PART_MAIN);
    lv_obj_set_style_radius(ta, ui::px(3), LV_PART_MAIN);
    lv_obj_set_style_border_width(ta, kBorder, LV_PART_MAIN);
    lv_obj_set_style_border_color(ta, tokens.main, LV_PART_MAIN);
    lv_obj_set_style_bg_color(ta, tokens.surface, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_text_color(ta, tokens.ink, LV_PART_MAIN);
    lv_obj_set_style_outline_width(ta, 0, LV_PART_MAIN);
    lv_obj_set_style_outline_width(ta, 0, LV_STATE_FOCUSED);
    lv_obj_set_style_outline_width(ta, 0, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, LV_PART_CURSOR);
    lv_obj_set_style_bg_color(ta, tokens.accent, LV_PART_CURSOR);
    lv_obj_set_style_bg_color(ta, tokens.accent, LV_PART_CURSOR | LV_STATE_FOCUSED);
    // Theme cursor border is DPI-scaled and taller than this row.
    lv_obj_set_style_border_width(ta, ui::px(1), LV_PART_CURSOR);
    lv_obj_set_style_pad_all(ta, 0, LV_PART_CURSOR);
    if (ui::kLarge) {
        // A thin bar, not a block: a block hides the character (or placeholder letter) under it.
        lv_obj_set_style_bg_opa(ta, LV_OPA_TRANSP, LV_PART_CURSOR);
        lv_obj_set_style_bg_opa(ta, LV_OPA_TRANSP, LV_PART_CURSOR | LV_STATE_FOCUSED);
        lv_obj_set_style_border_side(ta, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR);
        lv_obj_set_style_border_width(ta, 3, LV_PART_CURSOR);
        lv_obj_set_style_border_color(ta, tokens.accent, LV_PART_CURSOR);
    }

    // one_line replaces any height with LV_SIZE_CONTENT. Set the row height after.
    // The inner row must stay at least one font tall. If it is shorter, LVGL
    // animates a vertical scroll on every key (the glyphs bounce) and the
    // theme draws a faint scrollbar on the right edge of the field.
    // kBorderSlack covers a caller that thickens the border after this returns
    // (the password field uses a 2px border).
    constexpr int kBorderSlack = ui::px(2);
    lv_textarea_set_one_line(ta, true);
    lv_obj_set_height(ta, line + kPadV * 2 + kBorder * 2 + kBorderSlack);
    lv_obj_set_scrollbar_mode(ta, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_dir(ta, LV_DIR_HOR);
    lv_obj_add_state(ta, LV_STATE_FOCUSED);

    const uint32_t children = lv_obj_get_child_count(ta);
    for (uint32_t i = 0; i < children; ++i) {
        auto* child = lv_obj_get_child(ta, i);
        if (child && lv_obj_check_type(child, &lv_label_class)) {
            lv_obj_set_style_text_font(child, use, 0);
            lv_obj_set_style_text_color(child, tokens.ink, 0);
        }
    }
    return ta;
}

} // namespace view

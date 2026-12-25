#include "channel_grid_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "favorites_actions.h"
#include "kvx_style.h"
#include "launch_catalog.h"
#include "linux_input.h"
#include "menu_icons.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace screen {
namespace {

view::TileKind tile_kind_for(model::ChannelKind kind) {
    switch (kind) {
    case model::ChannelKind::ComingSoon: return view::TileKind::ComingSoon;
    case model::ChannelKind::UseStock: return view::TileKind::UseStock;
    default: return view::TileKind::Normal;
    }
}

const char* status_hint(model::ChannelKind kind) {
    switch (kind) {
    case model::ChannelKind::ComingSoon: return tr("Coming soon");
    case model::ChannelKind::UseStock: return tr("Stock app");
    default: return "";
    }
}

const char* launch_icon(const std::string& id) {
    const auto* t = model::find_launch_target(id);
    if (!t) return view::ICON_CH_TOOLS;
    if (t->kind == model::LaunchKind::Channel && t->channel_index >= 0) {
        return view::channel_icon(model::kChannels[static_cast<size_t>(t->channel_index)].id);
    }
    if (t->kind == model::LaunchKind::Tool) return view::tool_icon(t->tool);
    return view::ICON_CH_CONFIG;
}

} // namespace

ChannelGridScreen::ChannelGridScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    view_model.set_home_rearrange_listener([this](bool pickup) {
        if (control_panel_ && control_panel_->is_open()) control_panel_->close();
        enter_rearrange(pickup);
    });
    view_model.set_home_overlay_check([this]() {
        return (control_panel_ && control_panel_->is_open()) || context_menu_open();
    });
    init();
}

ChannelGridScreen::~ChannelGridScreen() {
    view_model().set_home_rearrange_listener({});
    view_model().set_home_overlay_check({});
    stop_wiggle();
}

void ChannelGridScreen::on_shown() {
    view_model().reload_home_layout_if_changed();
    if (view_model().home_rearrange()) {
        start_wiggle();
    }
    refresh_all();
}

void ChannelGridScreen::enter_rearrange(bool pickup_selected) {
    if (control_panel_ && control_panel_->is_open()) control_panel_->close();
    view_model().begin_home_rearrange(pickup_selected);
    picked_up_ = false;
    undo_stack_.clear();
    if (pickup_selected) {
        picked_up_ = true;
        picked_page_ = view_model().home_page();
        picked_slot_ = view_model().home_slot();
    }
    start_wiggle();
    if (control_panel_) {
        control_panel_->set_customize_label(tr("Save layout"));
    }
    refresh_all();
    rebuild_action_bar();
    show_toast(tr("Press OK on app to relocate and TAB to save changes"), 3000);
}

const model::HomeLayout& ChannelGridScreen::active_layout() {
    return view_model().home_rearrange() ? view_model().home_draft() : view_model().home_layout();
}

void ChannelGridScreen::build() {
    auto* root_content = content();
    const auto tok = tokens();

    icon_font_28_ = assets().load_font("Phosphor-Fill.ttf", 28);
    badge_font_ = assets().load_font("Phosphor-Fill.ttf", 10);

    footer_ = lv_obj_create(root_content);
    lv_obj_remove_style_all(footer_);
    lv_obj_set_size(footer_, view::kScreenWidth, model::HomeGridMetrics::kFooterH);
    lv_obj_align(footer_, LV_ALIGN_BOTTOM_MID, 0, 0);
    view::style_bar(footer_, tok);

    auto* rule = lv_obj_create(footer_);
    lv_obj_remove_style_all(rule);
    lv_obj_set_size(rule, view::kScreenWidth, ui::px(1));
    lv_obj_align(rule, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(rule, tok.rule, 0);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);

    auto* name_font = assets().load_standard_font(11);
    footer_name_ = lv_label_create(footer_);
    lv_obj_set_style_text_color(footer_name_, tok.ink, 0);
    lv_obj_set_style_text_font(footer_name_, name_font ? name_font : KVX_FONT(12), 0);
    lv_obj_align(footer_name_, LV_ALIGN_LEFT_MID, ui::px(8), 0);

    footer_hint_ = lv_label_create(footer_);
    auto* hint_font = assets().load_standard_font(10);
    lv_obj_set_style_text_color(footer_hint_, tok.ink_dim, 0);
    lv_obj_set_style_text_font(footer_hint_, hint_font ? hint_font : KVX_FONT(12), 0);
    lv_obj_align(footer_hint_, LV_ALIGN_LEFT_MID, ui::px(70), 0);

    footer_page_ = lv_label_create(footer_);
    lv_obj_set_style_text_color(footer_page_, tok.ink_dim, 0);
    lv_obj_set_style_text_font(footer_page_, hint_font ? hint_font : KVX_FONT(12), 0);
    view::align(footer_page_, LV_ALIGN_RIGHT_MID, -ui::px(8), 0);
    lv_label_set_text(footer_page_, "");

    const int grid_h = view::kContentHeight - model::HomeGridMetrics::kFooterH;
    grid_ = lv_obj_create(root_content);
    lv_obj_remove_style_all(grid_);
    lv_obj_set_size(grid_, view::kScreenWidth, grid_h);
    lv_obj_align(grid_, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_clear_flag(grid_, LV_OBJ_FLAG_SCROLLABLE);

    empty_lbl_ = lv_label_create(grid_);
    lv_obj_set_style_text_color(empty_lbl_, tok.ink_dim, 0);
    lv_obj_set_style_text_font(empty_lbl_, hint_font ? hint_font : KVX_FONT(12), 0);
    lv_label_set_long_mode(empty_lbl_, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(empty_lbl_, view::kScreenWidth - ui::px(24));
    lv_obj_align(empty_lbl_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(empty_lbl_, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(empty_lbl_, tr("Pin items with Backspace or Tab menus"));

    control_panel_ = std::make_unique<view::widgets::HomeControlPanel>(root_content, assets(),
                                                                       view_model());
    control_panel_->set_on_settings([this]() { view_model().open_config_menu(); });
    control_panel_->set_on_customize([this]() {
        if (view_model().home_rearrange()) {
            leave_rearrange(true);
        } else {
            enter_rearrange(false);
        }
    });

    rebuild_geometry();
    rebuild_tiles();
    refresh_selection();
}

void ChannelGridScreen::rebuild_geometry() {
    const auto& L = active_layout();
    cols_ = L.cols;
    rows_ = L.rows;
    const int slots = L.slots();
    const int grid_h = view::kContentHeight - model::HomeGridMetrics::kFooterH;
    model::HomeGridMetrics::cell_size(view::kScreenWidth, grid_h, cols_, rows_, cell_w_, cell_h_);
    icon_px_ = model::HomeGridMetrics::kIconPx;
    density_mode_ = resolve_density(cell_h_, icon_px_);

    // Recreate tiles.
    for (auto& t : tiles_) {
        if (t.tile) lv_obj_delete(t.tile);
    }
    tiles_.assign(static_cast<size_t>(slots), {});

    auto* label_font = assets().load_standard_font(11);
    const lv_font_t* icon_font = assets().load_font("Phosphor-Fill.ttf", icon_px_);
    if (!icon_font) icon_font = icon_font_28_;

    for (int slot = 0; slot < slots; ++slot) {
        const int row = slot % rows_;
        const int col = slot / rows_;
        auto* tile = lv_obj_create(grid_);
        view::style_tile(tile, ui::px(8));
        lv_obj_set_size(tile, cell_w_, cell_h_);
        lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(tile, reinterpret_cast<void*>(static_cast<intptr_t>(slot)));
        lv_obj_add_event_cb(tile, on_tile_clicked, LV_EVENT_CLICKED, this);
        if (ui::kLarge) lv_obj_add_event_cb(tile, on_tile_hovered, LV_EVENT_HOVER_OVER, this);
        lv_obj_set_pos(tile,
                       model::HomeGridMetrics::kMarginX + col * (cell_w_ + model::HomeGridMetrics::kGap),
                       model::HomeGridMetrics::kMarginTop + row * (cell_h_ + model::HomeGridMetrics::kGap));

        auto* icon = lv_label_create(tile);
        if (icon_font) lv_obj_set_style_text_font(icon, icon_font, 0);
        lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, ui::px(4));

        auto* label = lv_label_create(tile);
        lv_obj_set_style_text_font(label, label_font ? label_font : KVX_FONT(12), 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_size(label, cell_w_ - ui::px(6), lv_font_get_line_height(label_font ? label_font : KVX_FONT(12)));
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(label, LV_ALIGN_BOTTOM_MID, 0, -ui::px(2));

        auto* badge = lv_label_create(tile);
        if (badge_font_) lv_obj_set_style_text_font(badge, badge_font_, 0);
        view::align(badge, LV_ALIGN_TOP_RIGHT, -ui::px(2), ui::px(2));
        lv_obj_add_flag(badge, LV_OBJ_FLAG_HIDDEN);

        tiles_[static_cast<size_t>(slot)] = {tile, icon, label, badge};
        apply_density_to_tile(tiles_[static_cast<size_t>(slot)], density_mode_, icon_px_, cell_w_);
    }

    // Page dots (recreated in rebuild_tiles based on page count / fit).
    for (auto* d : page_dots_) {
        if (d) lv_obj_delete(d);
    }
    page_dots_.clear();
}

ChannelGridScreen::DensityMode ChannelGridScreen::resolve_density(int cell_h, int& icon_px) {
    const auto& L = active_layout();
    // Font sizes are compact-profile sizes; compare them in this profile's pixels.
    const int label_line = static_cast<int>(ui::font_px(model::HomeGridMetrics::kLabelPx)) + ui::px(2);
    const int pad = ui::px(8);

    auto fit_both = [&](int ipx) { return static_cast<int>(ui::font_px(ipx)) + label_line + pad <= cell_h; };
    auto fit_icon = [&](int ipx) { return static_cast<int>(ui::font_px(ipx)) + pad <= cell_h; };

    switch (L.density) {
    case model::HomeDensity::Both: {
        icon_px = model::HomeGridMetrics::kIconPx;
        while (icon_px > 10 && !fit_both(icon_px)) --icon_px;
        return DensityMode::Both;
    }
    case model::HomeDensity::Icon: {
        icon_px = model::HomeGridMetrics::kIconPx;
        while (icon_px > 10 && !fit_icon(icon_px)) --icon_px;
        return DensityMode::Icon;
    }
    case model::HomeDensity::Label:
        icon_px = 0;
        return DensityMode::Label;
    case model::HomeDensity::Auto:
    default:
        if (fit_both(model::HomeGridMetrics::kIconPx)) {
            icon_px = model::HomeGridMetrics::kIconPx;
            return DensityMode::Both;
        }
        if (fit_icon(model::HomeGridMetrics::kIconPx)) {
            icon_px = model::HomeGridMetrics::kIconPx;
            while (icon_px > 10 && !fit_icon(icon_px)) --icon_px;
            return DensityMode::Icon;
        }
        icon_px = 0;
        return DensityMode::Label;
    }
}

void ChannelGridScreen::apply_density_to_tile(Tile& t, DensityMode mode, int icon_px, int cell_w) {
    if (!t.icon || !t.label) return;
    switch (mode) {
    case DensityMode::Both:
        lv_obj_clear_flag(t.icon, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(t.label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(t.icon, LV_ALIGN_TOP_MID, 0, ui::px(4));
        lv_obj_align(t.label, LV_ALIGN_BOTTOM_MID, 0, -ui::px(2));
        break;
    case DensityMode::Icon:
        lv_obj_clear_flag(t.icon, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(t.label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(t.icon, LV_ALIGN_CENTER, 0, 0);
        break;
    case DensityMode::Label:
        lv_obj_add_flag(t.icon, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(t.label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(t.label, LV_ALIGN_CENTER, 0, 0);
        break;
    }
    (void)icon_px;
    (void)cell_w;
}

void ChannelGridScreen::rebuild_tiles() {
    const auto& L = active_layout();
    if (cols_ != L.cols || rows_ != L.rows || static_cast<int>(tiles_.size()) != L.slots()) {
        rebuild_geometry();
    }

    const auto tok = tokens();
    const int page = view_model().home_page();
    const int ch_page = L.channel_page_for(page);
    const int slots = L.slots();
    const bool fav_page = ch_page < 0;

    if (empty_lbl_) {
        if (fav_page && L.favorites.empty()) lv_obj_clear_flag(empty_lbl_, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(empty_lbl_, LV_OBJ_FLAG_HIDDEN);
    }

    for (int slot = 0; slot < slots; ++slot) {
        auto& t = tiles_[static_cast<size_t>(slot)];
        if (!t.tile) continue;

        bool live = false;
        std::string icon_txt;
        std::string label_txt;
        bool star = false;
        view::TileKind kind = view::TileKind::Normal;

        if (fav_page) {
            if (slot < static_cast<int>(L.favorites.size())) {
                const auto& id = L.favorites[static_cast<size_t>(slot)];
                const auto* target = model::find_launch_target(id);
                live = target != nullptr;
                if (live) {
                    icon_txt = launch_icon(id);
                    label_txt = tr(target->label.c_str());
                    star = true;
                }
            }
        } else {
            const auto visible = L.visible_channel_ids();
            const size_t idx = static_cast<size_t>(ch_page * slots + slot);
            if (idx < visible.size()) {
                const auto& cid = visible[idx];
                const int cat = model::HomeLayout::catalog_index(cid);
                if (cat >= 0) {
                    const auto& desc = model::kChannels[static_cast<size_t>(cat)];
                    live = true;
                    icon_txt = view::channel_icon(desc.id);
                    label_txt = L.short_label(cid, tr(desc.label));
                    kind = tile_kind_for(desc.kind);
                    star = L.is_favorite(model::HomeLayout::channel_launch_id(cid));
                }
            }
        }

        if (live) {
            lv_obj_clear_flag(t.tile, LV_OBJ_FLAG_HIDDEN);
            if (density_mode_ != DensityMode::Label) {
                lv_label_set_text(t.icon, icon_txt.c_str());
            }
            if (density_mode_ != DensityMode::Icon) {
                lv_label_set_text(t.label, label_txt.c_str());
            }
            if (star) {
                lv_label_set_text(t.badge, view::ICON_BADGE_STAR);
                lv_obj_clear_flag(t.badge, LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_style_text_color(t.badge, tok.accent, 0);
            } else if (kind == view::TileKind::ComingSoon) {
                lv_label_set_text(t.badge, view::ICON_BULLDOZER);
                lv_obj_clear_flag(t.badge, LV_OBJ_FLAG_HIDDEN);
            } else if (kind == view::TileKind::UseStock) {
                lv_label_set_text(t.badge, view::ICON_BADGE_STOCK);
                lv_obj_clear_flag(t.badge, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(t.badge, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            lv_label_set_text(t.icon, "");
            lv_label_set_text(t.label, "");
            lv_obj_add_flag(t.tile, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(t.badge, LV_OBJ_FLAG_HIDDEN);
        }
    }

    // Footer name: full catalog name / launch label.
    std::string footer = tr("Home");
    const char* hint = "";
    if (fav_page) {
        const auto id = view_model().home_selected_launch_id();
        if (const auto* t = model::find_launch_target(id)) footer = tr(t->label.c_str());
        else footer = tr("Favorites");
    } else {
        const int cat = view_model().home_selected_catalog_index();
        if (cat >= 0) {
            footer = tr(model::kChannels[static_cast<size_t>(cat)].label);
            hint = status_hint(model::kChannels[static_cast<size_t>(cat)].kind);
        }
    }
    if (footer_name_) lv_label_set_text(footer_name_, footer.c_str());
    if (footer_hint_) {
        lv_label_set_text(footer_hint_, hint);
        lv_obj_update_layout(footer_name_);
        const lv_coord_t name_w = lv_obj_get_width(footer_name_);
        lv_obj_align(footer_hint_, LV_ALIGN_LEFT_MID, ui::px(8) + name_w + ui::px(8), 0);
    }

    // Page dots or fraction.
    const int pages = std::max(1, L.total_page_count());
    constexpr int kDotSize = ui::px(5);
    constexpr int kDotGap = ui::px(4);
    const int dots_w = pages * kDotSize + (pages - 1) * kDotGap;
    lv_obj_update_layout(footer_name_);
    const int name_w = footer_name_ ? lv_obj_get_width(footer_name_) : 0;
    const int hint_w = (hint && hint[0] && footer_hint_) ? (ui::px(8) + lv_obj_get_width(footer_hint_)) : 0;
    const bool dots_fit = (ui::px(8) + name_w + hint_w + ui::px(12) + dots_w + ui::px(8)) <= view::kScreenWidth;

    for (auto* d : page_dots_) {
        if (d) lv_obj_delete(d);
    }
    page_dots_.clear();

    if (dots_fit && pages > 1) {
        if (footer_page_) lv_obj_add_flag(footer_page_, LV_OBJ_FLAG_HIDDEN);
        page_dots_.resize(static_cast<size_t>(pages), nullptr);
        for (int i = 0; i < pages; ++i) {
            auto* dot = lv_obj_create(footer_);
            lv_obj_remove_style_all(dot);
            lv_obj_set_size(dot, kDotSize, kDotSize);
            lv_obj_set_style_radius(dot, kDotSize / 2, 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(dot, (i == page) ? tok.accent : tok.rule, 0);
            view::align(dot, LV_ALIGN_RIGHT_MID,
                         -ui::px(8) - (dots_w - (i + 1) * kDotSize - i * kDotGap), 0);
            page_dots_[static_cast<size_t>(i)] = dot;
        }
    } else {
        if (footer_page_) {
            lv_obj_clear_flag(footer_page_, LV_OBJ_FLAG_HIDDEN);
            char buf[16];
            std::snprintf(buf, sizeof(buf), "%d/%d", page + 1, pages);
            view::set_label_text(footer_page_, buf);
        }
    }

    view::style_bar(footer_, tok);
}

void ChannelGridScreen::refresh_selection() {
    rebuild_tiles();
    const auto tok = tokens();
    const int selected = view_model().home_slot();
    const auto& L = active_layout();
    const int ch_page = L.channel_page_for(view_model().home_page());

    for (int slot = 0; slot < static_cast<int>(tiles_.size()); ++slot) {
        auto& t = tiles_[static_cast<size_t>(slot)];
        if (!t.tile || lv_obj_has_flag(t.tile, LV_OBJ_FLAG_HIDDEN)) continue;

        view::TileState state;
        state.selected = (slot == selected);
        if (ch_page >= 0) {
            const auto visible = L.visible_channel_ids();
            const size_t idx = static_cast<size_t>(ch_page * L.slots() + slot);
            if (idx < visible.size()) {
                const int cat = model::HomeLayout::catalog_index(visible[idx]);
                if (cat >= 0) state.kind = tile_kind_for(model::kChannels[static_cast<size_t>(cat)].kind);
            }
        }
        view::apply_tile_state(t.tile, t.icon, t.label, nullptr, state, tok);

        // Restore star badge after apply_tile_state hid non-soon/stock badges.
        if (t.badge && !lv_obj_has_flag(t.badge, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_set_style_text_color(t.badge, tok.accent, 0);
        }
        // Re-show star if needed.
        bool star = false;
        if (ch_page < 0) {
            star = slot < static_cast<int>(L.favorites.size());
        } else {
            const auto visible = L.visible_channel_ids();
            const size_t idx = static_cast<size_t>(ch_page * L.slots() + slot);
            if (idx < visible.size()) {
                star = L.is_favorite(model::HomeLayout::channel_launch_id(visible[idx]));
            }
        }
        if (star && t.badge) {
            lv_label_set_text(t.badge, view::ICON_BADGE_STAR);
            lv_obj_clear_flag(t.badge, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_text_color(t.badge, tok.accent, 0);
        }
    }
    paint_pickup();
}

void ChannelGridScreen::refresh_all() {
    view_model().ensure_home_cursor_valid();
    rebuild_geometry();
    refresh_selection();
}

void ChannelGridScreen::paint_pickup() {
    if (!picked_up_) return;
    if (picked_page_ != view_model().home_page()) return;
    if (picked_slot_ < 0 || picked_slot_ >= static_cast<int>(tiles_.size())) return;
    auto& t = tiles_[static_cast<size_t>(picked_slot_)];
    if (!t.tile) return;
    const auto tok = tokens();
    // Invert: accent fill, dark ink.
    lv_obj_set_style_bg_color(t.tile, tok.accent, 0);
    if (t.icon) lv_obj_set_style_text_color(t.icon, tok.bg, 0);
    if (t.label) lv_obj_set_style_text_color(t.label, tok.bg, 0);
}

void ChannelGridScreen::move_selection(int d_row, int d_col) {
    if (picked_up_) {
        swap_with_neighbor(d_row, d_col);
        return;
    }
    const auto& L = active_layout();
    const int slots = std::max(1, L.slots());
    const bool on_fav = L.channel_page_for(view_model().home_page()) < 0;

    // Linear item list for the current set (favorites or visible channels).
    std::vector<std::string> items;
    if (on_fav) {
        items = L.favorites;
    } else {
        items = L.visible_channel_ids();
    }
    if (items.empty()) {
        // Empty Favorites: Right / C jumps to the channel grid.
        if (on_fav && d_col > 0) {
            view_model().set_home_cursor(L.absolute_page_for_channel_page(0), 0);
            refresh_selection();
        }
        return;
    }

    int page = view_model().home_page();
    int slot = view_model().home_slot();
    const int ch_page = on_fav ? 0 : L.channel_page_for(page);
    int index = on_fav ? slot : (ch_page * slots + slot);
    index = std::clamp(index, 0, static_cast<int>(items.size()) - 1);

    int row = slot % rows_;
    int col = slot / rows_;

    auto apply_index = [&](int ni) {
        ni = std::clamp(ni, 0, static_cast<int>(items.size()) - 1);
        if (on_fav) {
            view_model().set_home_cursor(0, ni);
        } else {
            const int np = ni / slots;
            const int ns = ni % slots;
            view_model().set_home_cursor(L.absolute_page_for_channel_page(np), ns);
        }
        refresh_selection();
    };

    if (d_row != 0) {
        // Match the original 3×2 feel: move within the column when possible,
        // otherwise step one item forward/back in catalog order.
        int nr = row + d_row;
        if (nr >= 0 && nr < rows_) {
            const int ns = col * rows_ + nr;
            const int ni = on_fav ? ns : (ch_page * slots + ns);
            if (ni >= 0 && ni < static_cast<int>(items.size())) {
                apply_index(ni);
                return;
            }
        }
        apply_index(index + (d_row > 0 ? 1 : -1));
        return;
    }

    if (d_col != 0) {
        int nc = col + d_col;
        if (nc >= 0 && nc < cols_) {
            const int ns = nc * rows_ + row;
            const int ni = on_fav ? ns : (ch_page * slots + ns);
            if (ni >= 0 && ni < static_cast<int>(items.size())) {
                apply_index(ni);
                return;
            }
        }
        // Off the right edge of Favorites (or past the last pin) → channel home.
        if (on_fav && d_col > 0) {
            view_model().set_home_cursor(L.absolute_page_for_channel_page(0), 0);
            refresh_selection();
            return;
        }
        // Off the left edge of Favorites → last main-menu channel (wrap).
        if (on_fav && d_col < 0) {
            const auto vis = L.visible_channel_ids();
            if (!vis.empty()) {
                const int last = static_cast<int>(vis.size()) - 1;
                view_model().set_home_cursor(L.absolute_page_for_channel_page(last / slots),
                                             last % slots);
                refresh_selection();
                return;
            }
        }
        // Off the left edge of the first channel page → Favorites (when present).
        if (!on_fav && d_col < 0 && L.has_favorites_page() && ch_page == 0 && col == 0) {
            const int fav_slot = std::min(row, std::max(0, static_cast<int>(L.favorites.size()) - 1));
            view_model().set_home_cursor(0, fav_slot);
            refresh_selection();
            return;
        }
        // Past the last main-menu channel → Favorites (wrap).
        if (!on_fav && d_col > 0 && L.has_favorites_page() &&
            index + rows_ >= static_cast<int>(items.size())) {
            const int fav_slot = std::min(row, std::max(0, static_cast<int>(L.favorites.size()) - 1));
            view_model().set_home_cursor(0, fav_slot);
            refresh_selection();
            return;
        }
        // Otherwise step by one row's worth of items (same as old ±kRows).
        apply_index(index + (d_col > 0 ? rows_ : -rows_));
    }
}

void ChannelGridScreen::change_page(int delta) {
    const auto& L = active_layout();
    const int pages = std::max(1, L.total_page_count());
    int page = view_model().home_page() + delta;
    while (page < 0) page += pages;
    while (page >= pages) page -= pages;
    if (picked_up_) {
        // Stay within the same set (favorites vs channels).
        const bool fav = L.channel_page_for(view_model().home_page()) < 0;
        const bool next_fav = L.channel_page_for(page) < 0;
        if (fav != next_fav) return;
    }
    // Clamp slot to a live tile on the destination page.
    int slot = view_model().home_slot();
    const int ch = L.channel_page_for(page);
    if (ch < 0) {
        if (L.favorites.empty()) slot = 0;
        else slot = std::min(slot, static_cast<int>(L.favorites.size()) - 1);
    } else {
        const auto vis = L.visible_channel_ids();
        const int base = ch * L.slots();
        const int live = std::max(0, static_cast<int>(vis.size()) - base);
        if (live > 0) slot = std::min(slot, live - 1);
        else slot = 0;
    }
    view_model().set_home_cursor(page, slot);
    refresh_selection();
}

void ChannelGridScreen::on_tile_clicked(lv_event_t* event) {
    auto* self = static_cast<ChannelGridScreen*>(lv_event_get_user_data(event));
    auto* tile = static_cast<lv_obj_t*>(lv_event_get_target(event));
    if (!self || !tile) return;
    if (self->control_panel_ && self->control_panel_->is_open()) return;
    const auto slot = static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(tile)));
    self->open_slot(slot);
}

// HackberryPi trackpad: the tile under the cursor becomes the selection, as with the arrows.
void ChannelGridScreen::on_tile_hovered(lv_event_t* event) {
    auto* self = static_cast<ChannelGridScreen*>(lv_event_get_user_data(event));
    auto* tile = static_cast<lv_obj_t*>(lv_event_get_target(event));
    if (!self || !tile || self->picked_up_ || self->view_model().home_rearrange()) return;
    if (self->control_panel_ && self->control_panel_->is_open()) return;
    const auto slot = static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(tile)));
    if (slot == self->view_model().home_slot()) return;
    self->view_model().set_home_cursor(self->view_model().home_page(), slot);
    self->refresh_selection();
}

void ChannelGridScreen::open_selected() {
    if (view_model().home_rearrange()) {
        pickup_or_drop();
        return;
    }
    if (view_model().home_on_favorites_page()) {
        const auto id = view_model().home_selected_launch_id();
        if (!id.empty()) view_model().launch_target_id(id);
        return;
    }
    const int cat = view_model().home_selected_catalog_index();
    if (cat >= 0) {
        view_model().set_channel_index(cat);
        view_model().open_selected_channel();
    }
}

void ChannelGridScreen::open_slot(int slot) {
    if (view_model().home_rearrange()) return;
    if (slot < 0 || slot >= active_layout().slots()) return;
    if (slot >= static_cast<int>(tiles_.size())) return;
    if (tiles_[static_cast<size_t>(slot)].tile &&
        lv_obj_has_flag(tiles_[static_cast<size_t>(slot)].tile, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }
    view_model().set_home_cursor(view_model().home_page(), slot);
    open_selected();
}

void ChannelGridScreen::open_control_panel() {
    if (view_model().home_rearrange()) {
        control_panel_->set_customize_label(tr("Save layout"));
    } else {
        control_panel_->set_customize_label(tr("Customize Main Menu"));
    }
    control_panel_->open(tokens());
}

void ChannelGridScreen::open_tile_menu() {
    const auto id = view_model().home_selected_launch_id();
    const bool on_fav = view_model().home_on_favorites_page();
    std::vector<view::widgets::ContextAction> acts;

    acts.push_back({tr("Open"), view::ICON_PLAY, [this]() { open_selected(); }});
    acts.push_back(view::favorite_context_action(view_model(), id));

    if (!on_fav) {
        const int cat = view_model().home_selected_catalog_index();
        if (cat >= 0) {
            const std::string cid = model::kChannels[static_cast<size_t>(cat)].id;
            const bool hidden = view_model().home_layout().is_hidden(cid);
            acts.push_back({hidden ? tr("Unhide") : tr("Hide"), view::ICON_EYE_SLASH, [this, cid, hidden]() {
                                auto& L = view_model().home_layout();
                                if (!L.file_present) {
                                    L = model::HomeLayout::catalog_default();
                                    L.file_present = true;
                                }
                                L.set_hidden(cid, !hidden);
                                view_model().commit_home_layout();
                                refresh_all();
                            }});
        }
    }

    acts.push_back({tr("Move"), view::ICON_ARROW_RIGHT, [this]() { enter_rearrange(true); }});
    acts.push_back({tr("Bind shortcut"), view::ICON_OPTION, [this, id]() {
                        view_model().begin_shortcut_bind(false, id);
                    },
                    false, !id.empty() && model::find_launch_target(id) != nullptr});

    std::string title = tr("Tile");
    if (const auto* t = model::find_launch_target(id)) title = tr(t->label.c_str());
    open_context_menu(title, std::move(acts));
}

void ChannelGridScreen::pickup_or_drop() {
    if (!picked_up_) {
        picked_up_ = true;
        picked_page_ = view_model().home_page();
        picked_slot_ = view_model().home_slot();
        paint_pickup();
        return;
    }
    picked_up_ = false;
    picked_page_ = -1;
    picked_slot_ = -1;
    refresh_selection();
}

void ChannelGridScreen::swap_with_neighbor(int d_row, int d_col) {
    if (!picked_up_) return;
    auto& L = view_model().home_draft();
    int page = view_model().home_page();
    int slot = view_model().home_slot();
    int row = slot % rows_;
    int col = slot / rows_;
    int nslot = slot;
    int npage = page;

    if (d_row != 0) {
        int nr = row + d_row;
        if (nr >= 0 && nr < rows_) {
            nslot = col * rows_ + nr;
        } else {
            // page step within set
            const int pages = L.total_page_count();
            npage = page + (d_row > 0 ? 1 : -1);
            if (npage < 0 || npage >= pages) return;
            const bool fav = L.channel_page_for(page) < 0;
            if ((L.channel_page_for(npage) < 0) != fav) return;
            nslot = col * rows_ + (d_row > 0 ? 0 : rows_ - 1);
        }
    } else if (d_col != 0) {
        int nc = col + d_col;
        if (nc >= 0 && nc < cols_) {
            nslot = nc * rows_ + row;
        } else {
            const int pages = L.total_page_count();
            npage = page + (d_col > 0 ? 1 : -1);
            if (npage < 0 || npage >= pages) return;
            const bool fav = L.channel_page_for(page) < 0;
            if ((L.channel_page_for(npage) < 0) != fav) return;
            nslot = (d_col > 0 ? 0 : cols_ - 1) * rows_ + row;
        }
    }

    const bool fav = L.channel_page_for(page) < 0;
    if (fav) {
        // Swap within favorites vector by absolute indices.
        const int a = picked_slot_; // on current page only — favorites is one page
        const int b = nslot;
        if (a == b && npage == page) return;
        // Favorites is a single page; ignore npage changes that leave favorites.
        if (L.channel_page_for(npage) >= 0) return;
        if (a < 0 || b < 0) return;
        if (a >= static_cast<int>(L.favorites.size()) || b >= static_cast<int>(L.favorites.size())) {
            // Allow moving into empty slots only up to size (append swap not needed).
            if (b >= static_cast<int>(L.favorites.size()) || a >= static_cast<int>(L.favorites.size()))
                return;
        }
        undo_stack_.push_back({true, a, b});
        std::swap(L.favorites[static_cast<size_t>(a)], L.favorites[static_cast<size_t>(b)]);
        picked_slot_ = b;
        view_model().set_home_cursor(npage, b);
    } else {
        // Swap visible channel order entries.
        auto visible = L.visible_channel_ids();
        const int ch_page_a = L.channel_page_for(page);
        const int ch_page_b = L.channel_page_for(npage);
        if (ch_page_a < 0 || ch_page_b < 0) return;
        const int ia = ch_page_a * L.slots() + picked_slot_;
        const int ib = ch_page_b * L.slots() + nslot;
        if (ia < 0 || ib < 0 || ia >= static_cast<int>(visible.size()) ||
            ib >= static_cast<int>(visible.size())) {
            return;
        }
        // Map visible indices back to order indices.
        auto order_index = [&](const std::string& id) -> int {
            for (int i = 0; i < static_cast<int>(L.order.size()); ++i) {
                if (L.order[static_cast<size_t>(i)] == id) return i;
            }
            return -1;
        };
        const int oa = order_index(visible[static_cast<size_t>(ia)]);
        const int ob = order_index(visible[static_cast<size_t>(ib)]);
        if (oa < 0 || ob < 0 || oa == ob) return;
        undo_stack_.push_back({false, oa, ob});
        std::swap(L.order[static_cast<size_t>(oa)], L.order[static_cast<size_t>(ob)]);
        picked_page_ = npage;
        picked_slot_ = nslot;
        view_model().set_home_cursor(npage, nslot);
    }
    refresh_selection();
}

void ChannelGridScreen::undo_swap() {
    if (undo_stack_.empty()) return;
    auto step = undo_stack_.back();
    undo_stack_.pop_back();
    auto& L = view_model().home_draft();
    if (step.favorites) {
        if (step.a < static_cast<int>(L.favorites.size()) &&
            step.b < static_cast<int>(L.favorites.size())) {
            std::swap(L.favorites[static_cast<size_t>(step.a)],
                      L.favorites[static_cast<size_t>(step.b)]);
            picked_slot_ = step.a;
            view_model().set_home_cursor(view_model().home_page(), step.a);
        }
    } else {
        if (step.a < static_cast<int>(L.order.size()) && step.b < static_cast<int>(L.order.size())) {
            std::swap(L.order[static_cast<size_t>(step.a)], L.order[static_cast<size_t>(step.b)]);
        }
    }
    refresh_selection();
}

void ChannelGridScreen::leave_rearrange(bool save) {
    stop_wiggle();
    picked_up_ = false;
    undo_stack_.clear();
    if (save) {
        if (view_model().confirm_home_rearrange()) {
            show_toast(model::HomeLayout::layout_path_display());
        }
    } else {
        view_model().cancel_home_rearrange();
    }
    if (control_panel_) control_panel_->set_customize_label(tr("Customize Main Menu"));
    refresh_all();
    rebuild_action_bar();
    // Esc from rearrange returns to the Tab control panel.
    if (!save) open_control_panel();
}

void ChannelGridScreen::start_wiggle() {
    stop_wiggle();
    wiggle_phase_ = 0;
    wiggle_timer_ = lv_timer_create(wiggle_cb, 80, this);
}

void ChannelGridScreen::stop_wiggle() {
    if (wiggle_timer_) {
        lv_timer_delete(wiggle_timer_);
        wiggle_timer_ = nullptr;
    }
    for (auto& t : tiles_) {
        if (!t.icon) continue;
        lv_obj_set_style_transform_angle(t.icon, 0, 0);
        lv_obj_set_style_transform_pivot_x(t.icon, lv_pct(50), 0);
        lv_obj_set_style_transform_pivot_y(t.icon, lv_pct(50), 0);
    }
}

void ChannelGridScreen::tick_wiggle() {
    if (!view_model().home_rearrange()) {
        stop_wiggle();
        return;
    }
    ++wiggle_phase_;
    // ±6 degrees in 0.1 deg LVGL units → ±60
    const int16_t angle = static_cast<int16_t>(std::sin(wiggle_phase_ * 0.35) * 60.0);
    for (auto& t : tiles_) {
        if (!t.icon || !t.tile || lv_obj_has_flag(t.tile, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_obj_set_style_transform_pivot_x(t.icon, lv_pct(50), 0);
        lv_obj_set_style_transform_pivot_y(t.icon, lv_pct(50), 0);
        lv_obj_set_style_transform_angle(t.icon, angle, 0);
    }
}

void ChannelGridScreen::wiggle_cb(lv_timer_t* timer) {
    auto* self = static_cast<ChannelGridScreen*>(lv_timer_get_user_data(timer));
    if (self) self->tick_wiggle();
}

bool ChannelGridScreen::handle_key(uint32_t key) {
    if (control_panel_ && control_panel_->is_open()) {
        return control_panel_->handle_key(key);
    }
    if (context_menu_open()) {
        return false; // KvxScreen routes to menu
    }
    key = view::mirror_key(grid_, key);

    if (ui::kLarge && key == LV_KEY_ESC && !view_model().home_rearrange()) {
        std::vector<view::widgets::ContextAction> acts;
        acts.push_back({tr("Exit kvxputerzero"), view::ICON_STOP, [this] { view_model().request_quit(); }, true});
        acts.push_back({tr("Cancel"), view::ICON_ARROW_BACK, [] {}});
        open_context_menu(tr("Exit?"), std::move(acts));
        return true;
    }

    if (view_model().home_rearrange()) {
        if (key == platform::kKeyTab) {
            leave_rearrange(true);
            return true;
        }
        if (key == LV_KEY_ESC) {
            leave_rearrange(false);
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
            undo_swap();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            pickup_or_drop();
            return true;
        }
        if (key == LV_KEY_RIGHT || ui::cp_arrow(key, 'c')) {
            move_selection(0, 1);
            return true;
        }
        if (key == LV_KEY_LEFT || ui::cp_arrow(key, 'z')) {
            move_selection(0, -1);
            return true;
        }
        if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
            move_selection(1, 0);
            return true;
        }
        if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
            move_selection(-1, 0);
            return true;
        }
        return true;
    }

    if (key == platform::kKeyTab) {
        open_control_panel();
        return true;
    }
    if (key == LV_KEY_BACKSPACE || key == 8 || key == 127) {
        open_tile_menu();
        return true;
    }
    if (key == '1') {
        open_slot(0);
        return true;
    }
    if (key == '2') {
        open_slot(1);
        return true;
    }
    if (key == '3') {
        open_slot(2);
        return true;
    }
    if (key == '9') {
        open_slot(8);
        return true;
    }
    if (key == LV_KEY_RIGHT || ui::cp_arrow(key, 'c')) {
        move_selection(0, 1);
        return true;
    }
    if (key == LV_KEY_LEFT || ui::cp_arrow(key, 'z')) {
        move_selection(0, -1);
        return true;
    }
    if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
        move_selection(1, 0);
        return true;
    }
    if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
        move_selection(-1, 0);
        return true;
    }
    if (key == ' ') {
        view_model().open_search();
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n') {
        open_selected();
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> ChannelGridScreen::nav_actions() {
    return {{
        {view::ICON_SKIP_BACK, [this]() { change_page(-1); }},
        {view::ICON_CARET_UP, [this]() { move_selection(-1, 0); }},
        {view::ICON_CHECK_FAT, [this]() { open_selected(); }},
        {view::ICON_CARET_DOWN, [this]() { move_selection(1, 0); }},
        {view::ICON_SKIP_FORWARD, [this]() { change_page(1); }},
    }};
}

} // namespace screen

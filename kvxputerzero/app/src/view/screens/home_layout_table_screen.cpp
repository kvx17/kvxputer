#include "home_layout_table_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "favorites_actions.h"
#include "launch_catalog.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cstdio>

namespace screen {
namespace {

void set_label(lv_obj_t* lbl, const char* text, lv_color_t color) {
    if (!lbl) return;
    view::set_label_text(lbl, text ? text : "");
    lv_obj_set_style_text_color(lbl, color, 0);
}

} // namespace

HomeLayoutTableScreen::HomeLayoutTableScreen(viewmodel::BaseViewModel& view_model,
                                             app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

void HomeLayoutTableScreen::build() {
    auto* root = content();
    const auto tok = tokens();
    auto* font = assets().load_standard_font(11);
    const lv_font_t* f = font ? font : KVX_FONT(12);

    make_header(root, tr("Channels"));

    header_ = lv_obj_create(root);
    lv_obj_remove_style_all(header_);
    lv_obj_set_size(header_, view::kScreenWidth - ui::px(4), kRowH);
    lv_obj_align(header_, LV_ALIGN_TOP_LEFT, ui::px(2), kHeaderY);
    lv_obj_set_flex_flow(header_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header_, ui::px(2), 0);
    view::set_pad_start(header_, ui::px(4));
    lv_obj_set_style_border_side(header_, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(header_, ui::px(1), 0);
    lv_obj_set_style_border_color(header_, tok.rule, 0);

    auto add_h = [&](int w, const char* text) {
        auto* l = lv_label_create(header_);
        lv_obj_set_width(l, w);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(l, f, 0);
        lv_obj_set_style_text_color(l, tok.ink_dim, 0);
        lv_label_set_text(l, text);
    };
    add_h(120, tr("Name"));
    // i18n: max 36 px at 11
    add_h(36, trc("column", "Page"));
    // i18n: max 40 px at 11
    add_h(40, trc("column", "Hide"));
    // i18n: max 48 px at 11
    add_h(48, trc("column", "Fav"));

    list_ = lv_obj_create(root);
    lv_obj_remove_style_all(list_);
    lv_obj_set_size(list_, view::kScreenWidth - ui::px(4), view::kContentHeight - kListTop);
    lv_obj_align(list_, LV_ALIGN_TOP_LEFT, ui::px(2), kListTop);
    lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list_, 0, 0);
    lv_obj_clear_flag(list_, LV_OBJ_FLAG_SCROLLABLE);

    visible_ = std::max(ui::px(1), (view::kContentHeight - kListTop) / kRowH);
    rows_.reserve(static_cast<size_t>(visible_));
    for (int i = 0; i < visible_; ++i) {
        auto* row = lv_obj_create(list_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, view::kScreenWidth - ui::px(4), kRowH);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, ui::px(2), 0);
        view::set_pad_start(row, ui::px(4));
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        auto add = [&](int w) {
            auto* l = lv_label_create(row);
            lv_obj_set_width(l, w);
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_font(l, f, 0);
            lv_label_set_text(l, "");
            return l;
        };
        add(120);
        add(36);
        add(40);
        add(48);
        rows_.push_back(row);
    }

    edit_field_ = lv_textarea_create(root);
    lv_obj_set_size(edit_field_, view::kScreenWidth - ui::px(16), ui::px(22));
    lv_obj_align(edit_field_, LV_ALIGN_BOTTOM_MID, 0, -ui::px(4));
    lv_textarea_set_one_line(edit_field_, true);
    lv_obj_set_style_base_dir(edit_field_, LV_BASE_DIR_LTR, 0);
    lv_textarea_set_max_length(edit_field_, 24);
    lv_obj_add_flag(edit_field_, LV_OBJ_FLAG_HIDDEN);

    refresh_table();
}

void HomeLayoutTableScreen::refresh_table() {
    auto& d = view_model().home_draft();
    refs_.clear();
    for (int i = 0; i < static_cast<int>(d.order.size()); ++i) {
        refs_.push_back({Section::Channels, i});
    }
    // Extra favorites that are not channels.
    int extra = 0;
    for (const auto& id : d.favorites) {
        const auto* t = model::find_launch_target(id);
        if (!t || t->kind == model::LaunchKind::Channel) continue;
        refs_.push_back({Section::ExtraFavorites, extra++});
    }

    if (selected_ >= static_cast<int>(refs_.size())) {
        selected_ = std::max(0, static_cast<int>(refs_.size()) - 1);
    }

    const auto tok = tokens();
    const int n = static_cast<int>(refs_.size());
    int window = 0;
    if (n > visible_) {
        window = std::clamp(selected_ - visible_ / 2, 0, n - visible_);
    }

    // Map extra index -> favorite id
    std::vector<std::string> extras;
    for (const auto& id : d.favorites) {
        const auto* t = model::find_launch_target(id);
        if (t && t->kind != model::LaunchKind::Channel) extras.push_back(id);
    }

    auto visible_page = [&](const std::string& cid) -> int {
        auto vis = d.visible_channel_ids();
        for (int i = 0; i < static_cast<int>(vis.size()); ++i) {
            if (vis[static_cast<size_t>(i)] == cid) return i / std::max(1, d.slots());
        }
        return -1;
    };

    for (int i = 0; i < visible_; ++i) {
        auto* row = rows_[static_cast<size_t>(i)];
        const int idx = window + i;
        auto* name = lv_obj_get_child(row, 0);
        auto* page = lv_obj_get_child(row, 1);
        auto* hide = lv_obj_get_child(row, 2);
        auto* fav = lv_obj_get_child(row, 3);

        if (idx < 0 || idx >= n) {
            set_label(name, "", tok.ink_dim);
            set_label(page, "", tok.ink_dim);
            set_label(hide, "", tok.ink_dim);
            set_label(fav, "", tok.ink_dim);
            lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
            continue;
        }

        const bool sel = (idx == selected_);
        lv_obj_set_style_bg_opa(row, sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(row, tok.surface_sel, 0);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(row, ui::px(1), 0);
        lv_obj_set_style_border_color(row, sel ? tok.accent : tok.rule, 0);

        const auto& ref = refs_[static_cast<size_t>(idx)];
        if (ref.section == Section::Channels) {
            const auto& cid = d.order[static_cast<size_t>(ref.index)];
            const int cat = model::HomeLayout::catalog_index(cid);
            const char* full = cat >= 0 ? tr(model::kChannels[static_cast<size_t>(cat)].label) : cid.c_str();
            const std::string short_l = d.short_label(cid, full);
            const int pg = visible_page(cid);
            char pbuf[8];
            if (pg >= 0) std::snprintf(pbuf, sizeof(pbuf), "%d", pg + 1);
            else std::snprintf(pbuf, sizeof(pbuf), "-");
            set_label(name, short_l.c_str(), tok.ink);
            set_label(page, pbuf, tok.ink_dim);
            set_label(hide, d.is_hidden(cid) ? "Y" : "", tok.ink_dim);
            set_label(fav, d.is_favorite(model::HomeLayout::channel_launch_id(cid)) ? "*" : "",
                      tok.accent);
        } else {
            const auto& id = extras[static_cast<size_t>(ref.index)];
            const auto* t = model::find_launch_target(id);
            set_label(name, t ? tr(t->label.c_str()) : id.c_str(), tok.ink);
            set_label(page, tr("pin"), tok.ink_dim);
            set_label(hide, "", tok.ink_dim);
            set_label(fav, "*", tok.accent);
        }
    }
}

void HomeLayoutTableScreen::move_selection(int delta) {
    if (refs_.empty()) return;
    selected_ += delta;
    if (selected_ < 0) selected_ = static_cast<int>(refs_.size()) - 1;
    if (selected_ >= static_cast<int>(refs_.size())) selected_ = 0;
    refresh_table();
}

void HomeLayoutTableScreen::begin_edit_label() {
    if (refs_.empty()) return;
    const auto& ref = refs_[static_cast<size_t>(selected_)];
    if (ref.section != Section::Channels) return;
    auto& d = view_model().home_draft();
    const auto& cid = d.order[static_cast<size_t>(ref.index)];
    const int cat = model::HomeLayout::catalog_index(cid);
    const char* full = cat >= 0 ? tr(model::kChannels[static_cast<size_t>(cat)].label) : cid.c_str();
    edit_buf_ = d.short_label(cid, full);
    editing_ = true;
    lv_textarea_set_text(edit_field_, edit_buf_.c_str());
    lv_obj_clear_flag(edit_field_, LV_OBJ_FLAG_HIDDEN);
    platform::set_text_entry(true);
}

void HomeLayoutTableScreen::end_edit_label(bool apply) {
    if (!editing_) return;
    editing_ = false;
    platform::set_text_entry(false);
    lv_obj_add_flag(edit_field_, LV_OBJ_FLAG_HIDDEN);
    if (!apply || refs_.empty()) return;
    const auto& ref = refs_[static_cast<size_t>(selected_)];
    if (ref.section != Section::Channels) return;
    auto& d = view_model().home_draft();
    const auto& cid = d.order[static_cast<size_t>(ref.index)];
    edit_buf_ = lv_textarea_get_text(edit_field_);
    const int cat = model::HomeLayout::catalog_index(cid);
    const char* full = cat >= 0 ? tr(model::kChannels[static_cast<size_t>(cat)].label) : cid.c_str();
    if (edit_buf_.empty() || edit_buf_ == full) d.labels.erase(cid);
    else d.labels[cid] = edit_buf_;
    refresh_table();
}

void HomeLayoutTableScreen::open_row_menu() {
    if (refs_.empty()) return;
    const auto& ref = refs_[static_cast<size_t>(selected_)];
    auto& d = view_model().home_draft();
    std::vector<view::widgets::ContextAction> acts;

    if (ref.section == Section::Channels) {
        const auto cid = d.order[static_cast<size_t>(ref.index)];
        const auto launch = model::HomeLayout::channel_launch_id(cid);
        acts.push_back({tr("Edit label"), view::ICON_INFO, [this]() { begin_edit_label(); }});
        acts.push_back({tr("Move up"), view::ICON_CARET_UP, [this, cid]() {
                            auto& L = view_model().home_draft();
                            auto it = std::find(L.order.begin(), L.order.end(), cid);
                            if (it == L.order.begin() || it == L.order.end()) return;
                            std::iter_swap(it, std::prev(it));
                            --selected_;
                            refresh_table();
                        }});
        acts.push_back({tr("Move down"), view::ICON_CARET_DOWN, [this, cid]() {
                            auto& L = view_model().home_draft();
                            auto it = std::find(L.order.begin(), L.order.end(), cid);
                            if (it == L.order.end() || std::next(it) == L.order.end()) return;
                            std::iter_swap(it, std::next(it));
                            ++selected_;
                            refresh_table();
                        }});
        acts.push_back({d.is_hidden(cid) ? tr("Unhide") : tr("Hide"), view::ICON_INFO, [this, cid]() {
                            auto& L = view_model().home_draft();
                            L.set_hidden(cid, !L.is_hidden(cid));
                            refresh_table();
                        }});
        acts.push_back(view::favorite_context_action(view_model(), launch));
        // favorite_context_action commits home_layout_; for draft we need draft-only.
        // Replace the last action with draft-aware version.
        acts.pop_back();
        if (d.is_favorite(launch)) {
            acts.push_back({tr("Remove from Favorites"), view::ICON_BADGE_STAR, [this, launch]() {
                                view_model().home_draft().remove_favorite(launch);
                                refresh_table();
                            }});
        } else if (d.favorites_full()) {
            // i18n: max 174 px at 14
            acts.push_back({tr("Add to Favorites (full)"), view::ICON_BADGE_STAR, {}, false, false});
        } else {
            acts.push_back({tr("Add to Favorites"), view::ICON_BADGE_STAR, [this, launch]() {
                                view_model().home_draft().add_favorite(launch);
                                refresh_table();
                            }});
        }
    } else {
        std::vector<std::string> extras;
        for (const auto& id : d.favorites) {
            const auto* t = model::find_launch_target(id);
            if (t && t->kind != model::LaunchKind::Channel) extras.push_back(id);
        }
        if (ref.index < 0 || ref.index >= static_cast<int>(extras.size())) return;
        const auto launch = extras[static_cast<size_t>(ref.index)];
        acts.push_back({tr("Move up"), view::ICON_CARET_UP, [this, launch]() {
                            auto& L = view_model().home_draft();
                            auto it = std::find(L.favorites.begin(), L.favorites.end(), launch);
                            if (it == L.favorites.begin() || it == L.favorites.end()) return;
                            std::iter_swap(it, std::prev(it));
                            refresh_table();
                        }});
        acts.push_back({tr("Move down"), view::ICON_CARET_DOWN, [this, launch]() {
                            auto& L = view_model().home_draft();
                            auto it = std::find(L.favorites.begin(), L.favorites.end(), launch);
                            if (it == L.favorites.end() || std::next(it) == L.favorites.end()) return;
                            std::iter_swap(it, std::next(it));
                            refresh_table();
                        }});
        acts.push_back({tr("Remove"), view::ICON_BADGE_STAR, [this, launch]() {
                            view_model().home_draft().remove_favorite(launch);
                            refresh_table();
                        },
                        true});
    }

    open_context_menu(tr("Row"), std::move(acts));
}

void HomeLayoutTableScreen::activate_row() {
    open_row_menu();
}

void HomeLayoutTableScreen::confirm() {
    auto& d = view_model().home_draft();
    d.normalize();
    d.file_present = true;
    view_model().home_layout() = d;
    view_model().commit_home_layout();
    show_toast(model::HomeLayout::layout_path_display());
    view_model().go_back();
}

bool HomeLayoutTableScreen::handle_key(uint32_t key) {
    if (editing_) {
        if (key == LV_KEY_ESC) {
            end_edit_label(false);
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            end_edit_label(true);
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8) {
            lv_textarea_delete_char(edit_field_);
            return true;
        }
        if (key >= 32 && key < 127) {
            char s[2] = {static_cast<char>(key), 0};
            lv_textarea_add_text(edit_field_, s);
            return true;
        }
        return true;
    }

    if (key == LV_KEY_UP || key == 'f' || key == 'F') {
        move_selection(-1);
        return true;
    }
    if (key == LV_KEY_DOWN || key == 'x' || key == 'X') {
        move_selection(1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n' || key == ' ') {
        activate_row();
        return true;
    }
    if (key == 's' || key == 'S') {
        confirm();
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> HomeLayoutTableScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_CARET_UP, [this]() { move_selection(-1); }},
        {view::ICON_CHECK, [this]() { activate_row(); }},
        {view::ICON_CARET_DOWN, [this]() { move_selection(1); }},
        {view::ICON_HOUSE, [this]() { confirm(); }},
    }};
}

} // namespace screen

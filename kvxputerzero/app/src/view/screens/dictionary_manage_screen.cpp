#include "dictionary_manage_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "dictionary.h"
#include "dictionary_lang_prefs.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "menu_icons.h"
#include "theme.h"
#include "ui_const.h"

#include <cstdio>
#include <unordered_set>

namespace screen {
namespace {

constexpr int kRowH = ui::kLarge ? view::kListRowH : ui::px(18);
constexpr int kHeaderH = ui::kLarge ? 40 : kRowH; // section titles need no finger-sized box

// There are no S/X keys: the toggles live in the row menu (and S is Down on the CM5).
const char* status_hint() {
    return ui::kLarge ? tr("Enter or Tab: options  ·  search / cross-language max 5")
                      : tr("S=search  X=cross (max 5)");
}
constexpr int kRowGap = ui::px(2);
constexpr int kListTop = ui::px(38); // below the status line

std::string format_size(uint64_t bytes) {
    char buf[32];
    if (bytes >= 1024ull * 1024ull) {
        std::snprintf(buf, sizeof(buf), "%.1fM", bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024ull) {
        std::snprintf(buf, sizeof(buf), "%lluK", static_cast<unsigned long long>(bytes / 1024ull));
    } else {
        std::snprintf(buf, sizeof(buf), "%lluB", static_cast<unsigned long long>(bytes));
    }
    return buf;
}

} // namespace

DictionaryManageScreen::DictionaryManageScreen(viewmodel::BaseViewModel& view_model,
                                               app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

DictionaryManageScreen::~DictionaryManageScreen() {
    if (tick_) {
        lv_timer_delete(tick_);
        tick_ = nullptr;
    }
    tools::dictionary_packs::cancel_download(dl_);
}

void DictionaryManageScreen::build() {
    make_header(content(), tr("Manage Languages"));
    credit_.build(root(), assets(), tokens());

    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);

    status_ = lv_label_create(content());
    lv_obj_set_style_text_font(status_, font, 0);
    lv_obj_set_style_text_color(status_, tok.accent, 0);
    lv_obj_set_width(status_, view::kScreenWidth - ui::px(8));
    lv_obj_align(status_, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(20));
    lv_label_set_text(status_, status_hint());

    const int avail = view::kContentHeight - kListTop - ui::px(2);
    visible_ = std::max(1, avail / (kRowH + kRowGap));
    if (!ui::kLarge && visible_ > 6) visible_ = 6;

    list_ = lv_obj_create(content());
    lv_obj_remove_style_all(list_);
    lv_obj_set_size(list_, view::kScreenWidth, visible_ * (kRowH + kRowGap));
    lv_obj_align(list_, LV_ALIGN_TOP_MID, 0, kListTop);
    lv_obj_set_style_pad_row(list_, kRowGap, 0);
    lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(list_, LV_OBJ_FLAG_SCROLLABLE);

    tick_ = lv_timer_create(tick_cb, 1000, this);
    refresh_data();
}

void DictionaryManageScreen::tick_cb(lv_timer_t* timer) {
    auto* self = static_cast<DictionaryManageScreen*>(lv_timer_get_user_data(timer));
    if (self) self->poll_download();
}

void DictionaryManageScreen::poll_download() {
    if (!dl_.running && !dl_.done) return;
    tools::dictionary_packs::poll_download(dl_);
    if (dl_.running) {
        if (status_)
            lv_label_set_text(status_, sfmt(tr("Downloading %s %llu"), dl_.id.c_str(),
                                            static_cast<unsigned long long>(dl_.bytes_have)).c_str());
        return;
    }
    if (dl_.done) {
        if (dl_.ok) {
            tools::dictionary_lang_prefs::ensure_pack(dl_.id);
            tools::dictionary::reload();
            show_toast(sfmt(tr("Installed %s"), dl_.id.c_str()));
            refresh_data();
        } else {
            show_toast(dl_.error.empty() ? "download failed" : dl_.error); // i18n-ignore: error
            if (status_) lv_label_set_text(status_, status_hint());
        }
        dl_ = {};
    }
}

void DictionaryManageScreen::refresh_data() {
    installed_ = tools::dictionary_packs::list_installed();
    for (const auto& p : installed_) tools::dictionary_lang_prefs::ensure_pack(p.id);

    std::vector<tools::dictionary_packs::PackInfo> index;
    std::string error;
    if (!tools::dictionary_packs::fetch_index(index, error)) {
        tools::dictionary_packs::load_cached_index(index);
        if (status_ && !dl_.running) {
            lv_label_set_text(status_, index.empty() ? "no network — offline" : tr("Offline index")); // i18n-ignore: error
        }
    } else if (status_ && !dl_.running) {
        lv_label_set_text(status_, status_hint());
    }

    std::unordered_set<std::string> have;
    for (const auto& p : installed_) have.insert(p.id);

    available_.clear();
    for (const auto& p : index) {
        if (have.count(p.id())) continue;
        if (p.dict_schema != tools::dictionary_packs::kDictSchema) continue;
        if (p.min_app > tools::dictionary_packs::kMinApp) continue;
        available_.push_back(p);
    }

    rows_.clear();
    rows_.push_back({Kind::Header, tr("— Downloaded —"), {}, {}});
    if (installed_.empty()) {
        Row empty;
        empty.kind = Kind::Header;
        empty.label = tr("(none)");
        rows_.push_back(std::move(empty));
    } else {
        for (const auto& p : installed_) {
            Row r;
            r.kind = Kind::Installed;
            r.installed = p;
            rows_.push_back(std::move(r));
        }
    }
    rows_.push_back({Kind::Header, tr("— To download —"), {}, {}});
    if (available_.empty()) {
        Row empty;
        empty.kind = Kind::Header;
        empty.label = tr("(none / no index)");
        rows_.push_back(std::move(empty));
    } else {
        for (const auto& p : available_) {
            Row r;
            r.kind = Kind::Available;
            r.available = p;
            rows_.push_back(std::move(r));
        }
    }
    if (selected_ >= static_cast<int>(rows_.size())) selected_ = 0;
    // Skip headers when landing on one.
    if (!rows_.empty() && rows_[static_cast<size_t>(selected_)].kind == Kind::Header) {
        for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
            if (rows_[static_cast<size_t>(i)].kind != Kind::Header) {
                selected_ = i;
                break;
            }
        }
    }
    rebuild();
}

void DictionaryManageScreen::rebuild() {
    if (!list_) return;
    while (lv_obj_get_child_count(list_) > 0) lv_obj_delete(lv_obj_get_child(list_, 0));

    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);

    int start = 0;
    if (static_cast<int>(rows_.size()) > visible_) {
        start = selected_ - visible_ + 1;
        if (start < 0) start = 0;
        const int max_start = static_cast<int>(rows_.size()) - visible_;
        if (start > max_start) start = max_start;
    }
    const int end = std::min(start + visible_, static_cast<int>(rows_.size()));
    for (int i = start; i < end; ++i) {
        const auto& r = rows_[static_cast<size_t>(i)];
        auto* row = lv_obj_create(list_);
        lv_obj_remove_style_all(row);
        const bool on = i == selected_;
        const bool header = r.kind == Kind::Header;
        lv_obj_set_size(row, view::kScreenWidth - ui::px(8), header ? kHeaderH : kRowH);
        lv_obj_set_style_radius(row, ui::px(4), 0);
        lv_obj_set_style_pad_left(row, ui::px(4), 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        if (!header) {
            if (on) lv_obj_add_state(row, LV_STATE_CHECKED);
            view::add_row_pointer(row);
        }
        lv_obj_set_style_bg_opa(row, on && !header ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(row, on ? tok.surface_sel : tok.bg, 0);

        char line[180];
        if (header) {
            std::snprintf(line, sizeof(line), "%s", r.label.c_str());
        } else if (r.kind == Kind::Installed && ui::kLarge) {
            std::snprintf(line, sizeof(line), "%s    %s %s  ·  %s %s",
                          r.installed.id.c_str(),
                          tr("search"),
                          tools::dictionary_lang_prefs::get_search(r.installed.id) ? tr("on") : tr("off"),
                          tr("cross-language"),
                          tools::dictionary_lang_prefs::get_cross(r.installed.id) ? tr("on") : tr("off"));
        } else if (r.kind == Kind::Installed) {
            const bool search = tools::dictionary_lang_prefs::get_search(r.installed.id);
            const bool cross = tools::dictionary_lang_prefs::get_cross(r.installed.id);
            std::snprintf(line, sizeof(line), "%s  [%c]S [%c]X", // i18n-ignore: keys
                          r.installed.id.c_str(),
                          search ? 'x' : ' ',
                          cross ? 'x' : ' ');
        } else {
            std::snprintf(line, sizeof(line), "%s %s · %s",
                          r.available.name_en.c_str(),
                          r.available.tier.c_str(),
                          format_size(r.available.bytes_gz).c_str());
        }
        auto* label = lv_label_create(row);
        view::set_label_text(label, line);
        lv_obj_set_style_text_font(label, font, 0);
        lv_obj_set_style_text_color(label,
                                    header ? tok.accent : (on ? tok.ink : tok.ink_dim), 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_width(label, view::kScreenWidth - ui::px(16));
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 0, 0);
    }
}

void DictionaryManageScreen::move_selection(int delta) {
    if (rows_.empty()) return;
    const int count = static_cast<int>(rows_.size());
    int next = selected_;
    for (int step = 0; step < count; ++step) {
        next = (next + delta + count) % count;
        if (rows_[static_cast<size_t>(next)].kind != Kind::Header) break;
    }
    selected_ = next;
    rebuild();
}

void DictionaryManageScreen::start_download_selected() {
    if (rows_.empty() || dl_.running) return;
    const auto& r = rows_[static_cast<size_t>(selected_)];
    if (r.kind != Kind::Available) return;
    std::string error;
    if (!tools::dictionary_packs::start_download(r.available, dl_, error)) {
        show_toast(error.empty() ? "no curl" : error); // i18n-ignore: error
        return;
    }
    if (status_) lv_label_set_text(status_, sfmt(tr("Downloading %s…"), r.available.id().c_str()).c_str());
}

void DictionaryManageScreen::activate() {
    if (rows_.empty()) return;
    const auto& r = rows_[static_cast<size_t>(selected_)];
    if (r.kind == Kind::Available) {
        start_download_selected();
        return;
    }
    if (r.kind == Kind::Installed) {
        open_row_menu();
    }
}

void DictionaryManageScreen::open_row_menu() {
    if (rows_.empty()) return;
    const auto r = rows_[static_cast<size_t>(selected_)];
    if (r.kind == Kind::Available) {
        std::vector<view::widgets::ContextAction> acts;
        acts.push_back({tr("Download"), view::ICON_CHECK, [this]() { start_download_selected(); }});
        open_context_menu(r.available.id(), std::move(acts));
        return;
    }
    if (r.kind != Kind::Installed) return;

    const auto pack = r.installed;
    const bool search = tools::dictionary_lang_prefs::get_search(pack.id);
    const bool cross = tools::dictionary_lang_prefs::get_cross(pack.id);
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({search ? tr("Search: on -> off") : tr("Search: off -> on"), view::ICON_CHECK,
                    [this, pack, search]() {
                        tools::dictionary_lang_prefs::set_search(pack.id, !search);
                        if (!search) {
                            tools::dictionary_packs::set_active_pack(pack.id);
                        }
                        tools::dictionary::reload();
                        rebuild();
                        show_toast(!search ? tr("Search on") : tr("Search off"));
                    }});
    acts.push_back({cross ? tr("Cross-lang: on -> off") : tr("Cross-lang: off -> on"), view::ICON_INFO,
                    [this, pack, cross]() {
                        if (!tools::dictionary_lang_prefs::set_cross(pack.id, !cross)) {
                            show_toast(tr("max 5 cross-lang"));
                            return;
                        }
                        rebuild();
                        show_toast(!cross ? tr("Cross-lang on") : tr("Cross-lang off"));
                    }});
    acts.push_back({tr("Use for search now"), view::ICON_CHECK, [this, pack]() {
                        tools::dictionary_lang_prefs::set_search(pack.id, true);
                        tools::dictionary_packs::set_active_pack(pack.id);
                        tools::dictionary::reload();
                        show_toast(sfmt(tr("Active: %s"), pack.id.c_str()));
                        rebuild();
                    }});
    acts.push_back({tr("Attribution"), view::ICON_INFO, [this, pack]() {
                        credit_.show(pack.name_en.empty() ? pack.id.c_str() : pack.name_en.c_str(),
                                     pack.attribution.empty() ? tr("No attribution.")
                                                              : pack.attribution.c_str());
                    }});
    acts.push_back({tr("Delete"), view::ICON_INFO, [this, pack]() {
                        if (dl_.running && dl_.id == pack.id) {
                            tools::dictionary_packs::cancel_download(dl_);
                            dl_ = {};
                        }
                        tools::dictionary_packs::delete_pack(pack.id);
                        tools::dictionary_lang_prefs::remove_pack(pack.id);
                        tools::dictionary::reload();
                        show_toast(sfmt(tr("Deleted %s"), pack.id.c_str()));
                        refresh_data();
                    }});
    open_context_menu(pack.id, std::move(acts));
}

bool DictionaryManageScreen::handle_key(uint32_t key) {
    if (credit_.visible()) return credit_.handle_key(key);
    if (key == LV_KEY_DOWN) {
        move_selection(1);
        return true;
    }
    if (key == LV_KEY_UP) {
        move_selection(-1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n') {
        activate();
        return true;
    }
    if (key == LV_KEY_ESC && dl_.running) {
        tools::dictionary_packs::cancel_download(dl_);
        dl_ = {};
        show_toast("cancelled");
        if (status_) lv_label_set_text(status_, status_hint());
        return true;
    }
    if (key == platform::kKeyTab) {
        open_row_menu();
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> DictionaryManageScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_CARET_UP, [this]() { move_selection(-1); }},
        {view::ICON_CHECK, [this]() { activate(); }},
        {view::ICON_CARET_DOWN, [this]() { move_selection(1); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen

#include "dictionary_languages_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "dictionary.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "menu_icons.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cstdio>

namespace screen {
namespace {

constexpr int kRowH = ui::px(18);
constexpr int kRowGap = ui::px(2);
constexpr int kListTop = ui::px(36);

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

DictionaryLanguagesScreen::DictionaryLanguagesScreen(viewmodel::BaseViewModel& view_model,
                                                     app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

DictionaryLanguagesScreen::~DictionaryLanguagesScreen() {
    if (tick_) {
        lv_timer_delete(tick_);
        tick_ = nullptr;
    }
    tools::dictionary_packs::cancel_download(dl_);
}

void DictionaryLanguagesScreen::build() {
    make_header(content(), tr("Languages"));
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);

    input_ = view::make_line_input(content(), tok, font, view::kScreenWidth - ui::px(8));
    view::set_placeholder(input_, tr("Filter packs"));
    lv_obj_align(input_, LV_ALIGN_TOP_MID, 0, ui::px(20));

    status_ = lv_label_create(content());
    lv_obj_set_style_text_font(status_, font, 0);
    lv_obj_set_style_text_color(status_, tok.accent, 0);
    lv_obj_set_width(status_, view::kScreenWidth - ui::px(8));
    lv_label_set_long_mode(status_, LV_LABEL_LONG_DOT);
    lv_obj_align(status_, LV_ALIGN_BOTTOM_LEFT, ui::px(4), -ui::px(1));
    lv_label_set_text(status_, "");

    const int avail = view::kContentHeight - kListTop - ui::px(14);
    visible_ = std::max(1, avail / (kRowH + kRowGap));
    if (visible_ > 5) visible_ = 5;

    list_ = lv_obj_create(content());
    lv_obj_remove_style_all(list_);
    lv_obj_set_size(list_, view::kScreenWidth, visible_ * (kRowH + kRowGap));
    lv_obj_align(list_, LV_ALIGN_TOP_MID, 0, kListTop);
    lv_obj_set_style_pad_row(list_, kRowGap, 0);
    lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(list_, LV_OBJ_FLAG_SCROLLABLE);

    tick_ = lv_timer_create(tick_cb, 1000, this);
    refresh_index();
}

void DictionaryLanguagesScreen::tick_cb(lv_timer_t* timer) {
    auto* self = static_cast<DictionaryLanguagesScreen*>(lv_timer_get_user_data(timer));
    if (self) self->on_tick();
}

void DictionaryLanguagesScreen::on_tick() {
    if (!dl_.running && !dl_.done) return;
    if (dl_.running) {
        tools::dictionary_packs::poll_download(dl_);
        if (dl_.bytes_total > 0) {
            status_text_ = sfmt(tr("Downloading %s %llu/%llu"), dl_.id.c_str(),
                                static_cast<unsigned long long>(dl_.bytes_have),
                                static_cast<unsigned long long>(dl_.bytes_total));
        } else {
            status_text_ = sfmt(tr("Downloading %s…"), dl_.id.c_str());
        }
        if (status_) lv_label_set_text(status_, status_text_.c_str());
    }
    if (dl_.done) {
        if (dl_.ok) {
            status_text_ = sfmt(tr("Installed %s"), dl_.id.c_str());
            tools::dictionary_packs::set_active_pack(dl_.id);
            tools::dictionary::reload();
            show_toast(tr("Installed"));
        } else {
            status_text_ = dl_.error.empty() ? "no network" : dl_.error; // i18n-ignore: error
            show_toast(status_text_);
        }
        if (status_) lv_label_set_text(status_, status_text_.c_str());
        dl_.done = false;
        rebuild();
    }
}

void DictionaryLanguagesScreen::refresh_index() {
    status_text_ = tr("Fetching index…");
    if (status_) lv_label_set_text(status_, status_text_.c_str());
    std::string error;
    if (!tools::dictionary_packs::fetch_index(all_, error)) {
        if (!tools::dictionary_packs::load_cached_index(all_)) {
            // Pages not live yet: synthesize rows from already-installed packs
            // so Set active still works. Download stays unavailable without index URLs.
            all_.clear();
            for (const auto& ip : tools::dictionary_packs::list_installed()) {
                tools::dictionary_packs::PackInfo p;
                p.code = ip.code;
                p.name_en = ip.name_en.empty() ? ip.id : ip.name_en;
                p.name_native = ip.name_native;
                p.translation_lang = ip.translation_lang;
                p.tier = ip.tier;
                p.version = ip.version;
                p.bytes_gz = ip.bytes;
                p.words = ip.words;
                p.dict_schema = tools::dictionary_packs::kDictSchema;
                p.min_app = tools::dictionary_packs::kMinApp;
                p.attribution = ip.attribution;
                // Empty url → Enter sets active instead of downloading.
                all_.push_back(std::move(p));
            }
            status_text_ = all_.empty()
                               ? (error.empty() ? "no network" : error) // i18n-ignore: error
                               : tr("Installed only — index not published");
            if (status_) lv_label_set_text(status_, status_text_.c_str());
            rebuild();
            return;
        }
        status_text_ = tr("Offline index");
    } else {
        status_text_ = tr("Index ready");
    }
    if (status_) lv_label_set_text(status_, status_text_.c_str());
    rebuild();
}

void DictionaryLanguagesScreen::rebuild() {
    if (!list_) return;
    while (lv_obj_get_child_count(list_) > 0) {
        lv_obj_delete(lv_obj_get_child(list_, 0));
    }
    shown_.clear();
    const std::string q = tools::dictionary::fold_key(query_);
    for (const auto& p : all_) {
        if (!q.empty()) {
            const std::string hay = tools::dictionary::fold_key(p.name_en) +
                                    tools::dictionary::fold_key(p.name_native) +
                                    tools::dictionary::fold_key(p.code);
            if (hay.find(q) == std::string::npos) continue;
        }
        shown_.push_back(p);
    }
    if (selected_ >= static_cast<int>(shown_.size())) selected_ = 0;
    if (selected_ < 0) selected_ = 0;

    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);

    if (shown_.empty()) {
        auto* row = lv_label_create(list_);
        lv_label_set_text(row, all_.empty() ? tr("No packs in index") : tr("No matches"));
        lv_obj_set_style_text_font(row, font, 0);
        lv_obj_set_style_text_color(row, tok.ink_dim, 0);
        lv_obj_set_style_pad_left(row, ui::px(8), 0);
        return;
    }

    int start = 0;
    if (static_cast<int>(shown_.size()) > visible_) {
        start = selected_ - visible_ + 1;
        if (start < 0) start = 0;
        const int max_start = static_cast<int>(shown_.size()) - visible_;
        if (start > max_start) start = max_start;
    }
    const int end = std::min(start + visible_, static_cast<int>(shown_.size()));
    for (int i = start; i < end; ++i) {
        const auto& p = shown_[static_cast<size_t>(i)];
        auto* row = lv_obj_create(list_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, view::kScreenWidth - ui::px(8), kRowH);
        lv_obj_set_style_radius(row, ui::px(4), 0);
        lv_obj_set_style_pad_left(row, ui::px(4), 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        const bool on = i == selected_;
        lv_obj_set_style_bg_opa(row, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(row, on ? tok.surface_sel : tok.bg, 0);

        const bool installed = tools::dictionary_packs::pack_installed(p.id());
        char line[160];
        std::snprintf(line, sizeof(line), "%s %s · %s · %u · %s%s",
                      p.name_en.c_str(),
                      p.tier.c_str(),
                      format_size(p.bytes_gz).c_str(),
                      p.words,
                      installed ? "in" : "—", // i18n-ignore: tag
                      (p.dict_schema != tools::dictionary_packs::kDictSchema ||
                       p.min_app > tools::dictionary_packs::kMinApp)
                          ? " !"
                          : "");
        auto* label = lv_label_create(row);
        view::set_label_text(label, line);
        lv_obj_set_style_text_font(label, font, 0);
        lv_obj_set_style_text_color(label, on ? tok.ink : tok.ink_dim, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_width(label, view::kScreenWidth - ui::px(16));
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 0, 0);
    }
}

void DictionaryLanguagesScreen::move_selection(int delta) {
    if (shown_.empty()) return;
    const int count = static_cast<int>(shown_.size());
    selected_ = (selected_ + delta + count) % count;
    rebuild();
}

void DictionaryLanguagesScreen::start_or_resume() {
    if (shown_.empty() || selected_ < 0 || selected_ >= static_cast<int>(shown_.size())) return;
    const auto& pack = shown_[static_cast<size_t>(selected_)];
    if (pack.dict_schema != tools::dictionary_packs::kDictSchema ||
        pack.min_app > tools::dictionary_packs::kMinApp) {
        status_text_ = "unsupported pack"; // i18n-ignore: error
        if (status_) lv_label_set_text(status_, status_text_.c_str());
        show_toast(status_text_);
        return;
    }
    // No download URL (installed-only list): just activate.
    if (pack.url.empty()) {
        if (!tools::dictionary_packs::pack_installed(pack.id())) {
            status_text_ = "not installed"; // i18n-ignore: error
            if (status_) lv_label_set_text(status_, status_text_.c_str());
            show_toast(status_text_);
            return;
        }
        tools::dictionary_packs::set_active_pack(pack.id());
        tools::dictionary::reload();
        status_text_ = sfmt(tr("Active: %s"), pack.id().c_str());
        if (status_) lv_label_set_text(status_, status_text_.c_str());
        show_toast(status_text_);
        rebuild();
        return;
    }
    if (dl_.running) {
        show_toast(tr("Download running"));
        return;
    }
    std::string error;
    if (!tools::dictionary_packs::start_download(pack, dl_, error)) {
        status_text_ = error.empty() ? "no network" : error; // i18n-ignore: error
        if (status_) lv_label_set_text(status_, status_text_.c_str());
        show_toast(status_text_);
        return;
    }
    // file:// installs finish synchronously inside start_download.
    if (dl_.done) {
        on_tick();
        return;
    }
    status_text_ = tr("Downloading…");
    if (status_) lv_label_set_text(status_, status_text_.c_str());
}

void DictionaryLanguagesScreen::activate() {
    start_or_resume();
}

void DictionaryLanguagesScreen::open_row_menu() {
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({tr("Refresh index"), view::ICON_INFO, [this]() { refresh_index(); }});
    acts.push_back({tr("Manage packs"), view::ICON_MENU_DICT,
                    [this]() { view_model().open_dictionary_manage(); }});
    if (!shown_.empty() && selected_ >= 0 && selected_ < static_cast<int>(shown_.size())) {
        const auto pack = shown_[static_cast<size_t>(selected_)];
        acts.push_back({tr("Download / resume"), view::ICON_PLAY, [this]() { start_or_resume(); }});
        if (tools::dictionary_packs::pack_installed(pack.id())) {
            acts.push_back({tr("Set active"), view::ICON_CHECK, [this, pack]() {
                                tools::dictionary_packs::set_active_pack(pack.id());
                                tools::dictionary::reload();
                                show_toast(sfmt(tr("Active: %s"), pack.id().c_str()));
                                rebuild();
                            }});
        }
    }
    open_context_menu(tr("Languages"), std::move(acts));
}

bool DictionaryLanguagesScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ESC) {
        if (dl_.running) {
            tools::dictionary_packs::cancel_download(dl_);
            status_text_ = tr("Cancelled — partial kept");
            if (status_) lv_label_set_text(status_, status_text_.c_str());
            show_toast(status_text_);
            return true;
        }
        return KvxScreen::handle_key(key);
    }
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
    if (key == platform::kKeyTab) {
        open_row_menu();
        return true;
    }
    if (key == LV_KEY_BACKSPACE || key == 8) {
        if (!query_.empty()) query_.pop_back();
        if (input_) lv_textarea_set_text(input_, query_.c_str());
        selected_ = 0;
        rebuild();
        return true;
    }
    if (key >= 32 && key <= 126) {
        query_.push_back(static_cast<char>(key));
        if (input_) lv_textarea_set_text(input_, query_.c_str());
        selected_ = 0;
        rebuild();
        return true;
    }
    return KvxScreen::handle_key(key);
}

const char* DictionaryLanguagesScreen::typing_hint() const {
    // i18n: max 264 px at 11
    return tr("Type filter · Enter download · Esc cancel/back");
}

std::array<view::widgets::ActionSlot, 5> DictionaryLanguagesScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_CARET_UP, [this]() { move_selection(-1); }},
        {view::ICON_CHECK, [this]() { activate(); }},
        {view::ICON_CARET_DOWN, [this]() { move_selection(1); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen

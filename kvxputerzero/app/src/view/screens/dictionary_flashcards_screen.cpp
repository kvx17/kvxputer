#include "dictionary_flashcards_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "dictionary.h"
#include "dictionary_flashcards.h"
#include "dictionary_lang_prefs.h"
#include "dictionary_packs.h"
#include "dictionary_word_lists.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "menu_icons.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <random>
#include <unordered_map>
#include <unordered_set>

namespace screen {
namespace {

constexpr int kRowH = ui::kLarge ? view::kListRowH : ui::px(18);

const char* pos_name(int f) {
    switch (f) {
    case 1: return trc("word type", "Noun");
    case 2: return trc("word type", "Verb");
    case 3: return trc("word type", "Adj");
    case 4: return trc("word type", "Adv");
    default: return trc("word type", "Any");
    }
}

char pos_char(int f) {
    switch (f) {
    case 1: return 'n';
    case 2: return 'v';
    case 3: return 'a';
    case 4: return 'r';
    default: return 0;
    }
}

// The built-in lists are saved with English names.
std::string list_name(const tools::dictionary_word_lists::WordList& l) {
    return l.builtin ? tr(l.name.c_str()) : l.name;
}

std::string format_size(uint64_t bytes) {
    char buf[32];
    if (bytes >= 1024ull * 1024ull)
        std::snprintf(buf, sizeof(buf), "%.1fM", bytes / (1024.0 * 1024.0));
    else if (bytes >= 1024ull)
        std::snprintf(buf, sizeof(buf), "%lluK", static_cast<unsigned long long>(bytes / 1024ull));
    else
        std::snprintf(buf, sizeof(buf), "%lluB", static_cast<unsigned long long>(bytes));
    return buf;
}

} // namespace

DictionaryFlashcardsScreen::DictionaryFlashcardsScreen(viewmodel::BaseViewModel& view_model,
                                                       app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

DictionaryFlashcardsScreen::~DictionaryFlashcardsScreen() {
    if (tick_) {
        lv_timer_delete(tick_);
        tick_ = nullptr;
    }
    tools::dictionary_packs::cancel_download(dl_);
}

std::string DictionaryFlashcardsScreen::pack_code(const std::string& id) const {
    const auto pos = id.find('-');
    return pos == std::string::npos ? id : id.substr(0, pos);
}

void DictionaryFlashcardsScreen::build() {
    make_header(content(), tr("Flash Cards"));
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);

    stats_ = lv_label_create(content());
    lv_obj_set_style_text_font(stats_, font, 0);
    lv_obj_set_style_text_color(stats_, tok.accent, 0);
    lv_obj_set_width(stats_, view::kScreenWidth - ui::px(8));
    lv_obj_set_height(stats_, ui::px(14));
    lv_label_set_long_mode(stats_, LV_LABEL_LONG_DOT);
    lv_obj_align(stats_, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(20));
    lv_label_set_text(stats_, "");

    body_ = lv_obj_create(content());
    lv_obj_remove_style_all(body_);
    if (const auto* note_font = assets().load_standard_font(14)) lv_obj_set_style_text_font(body_, note_font, 0);
    lv_obj_set_size(body_, view::kScreenWidth, view::kContentHeight - ui::px(36));
    lv_obj_align(body_, LV_ALIGN_TOP_MID, 0, ui::px(36));
    lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(body_, ui::px(2), 0);
    lv_obj_set_style_pad_hor(body_, ui::px(4), 0);
    lv_obj_set_scroll_dir(body_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body_, LV_SCROLLBAR_MODE_OFF);
    // Menus stay non-scrolling; review enables scroll when the answer/definition is shown.
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);

    tick_ = lv_timer_create(tick_cb, 1000, this);
    tools::dictionary_word_lists::ensure_builtins();
    lang_a_ = tools::dictionary_lang_prefs::flash_a();
    lang_b_ = tools::dictionary_lang_prefs::flash_b();
    load_progress();
    mode_ = Mode::ModeSelect;
    rebuild_mode_select();
}

void DictionaryFlashcardsScreen::tick_cb(lv_timer_t* timer) {
    auto* self = static_cast<DictionaryFlashcardsScreen*>(lv_timer_get_user_data(timer));
    if (self) self->poll_download();
}

void DictionaryFlashcardsScreen::poll_download() {
    if (!dl_.running && !dl_.done) return;
    tools::dictionary_packs::poll_download(dl_);
    if (dl_.running) {
        if (stats_) lv_label_set_text(stats_, sfmt(tr("Downloading %s…"), dl_.id.c_str()).c_str());
        return;
    }
    if (dl_.done) {
        if (dl_.ok) {
            tools::dictionary_lang_prefs::ensure_pack(dl_.id);
            show_toast(sfmt(tr("Installed %s"), dl_.id.c_str()));
            refresh_lang_data();
            rebuild_lang_pick();
        } else {
            show_toast(dl_.error.empty() ? "download failed" : dl_.error); // i18n-ignore: error
            refresh_stats();
        }
        dl_ = {};
    }
}

void DictionaryFlashcardsScreen::load_progress() {
    auto s = tools::dictionary_flashcards::load_settings();
    word_cap_ = s.word_cap;
    direction_ = s.direction;
    pos_filter_ = s.pos_filter;
    daily_new_ = s.daily_new;
    streak_ = s.streak;
}

void DictionaryFlashcardsScreen::save_progress() {
    tools::dictionary_flashcards::DeckSettings s;
    s.lang = pack_lang_;
    s.tier = pack_tier_;
    s.word_cap = word_cap_;
    s.direction = direction_;
    s.pos_filter = pos_filter_;
    s.daily_new = daily_new_;
    s.streak = streak_;
    const auto cur = tools::dictionary_flashcards::load_settings();
    s.last_grade_day = cur.last_grade_day;
    s.new_today = cur.new_today;
    s.new_day = cur.new_day;
    tools::dictionary_flashcards::save_settings(s);
    tools::dictionary_lang_prefs::set_flash_pair(lang_a_, lang_b_);
}

void DictionaryFlashcardsScreen::refresh_stats() {
    if (!stats_) return;
    std::string text;
    switch (mode_) {
    case Mode::ModeSelect:
        text = tr("Choose study type");
        break;
    case Mode::LangPick:
        if (study_ == StudyKind::Definition) {
            text = lang_a_.empty() ? tr("pick language") : lang_a_.c_str();
        } else {
            const std::string a = lang_a_.empty() ? "?" : pack_code(lang_a_);
            const std::string b = lang_b_.empty() ? "?" : pack_code(lang_b_);
            text = a + " -> " + b;
        }
        break;
    case Mode::ListPick:
        text = tr("Practice a list");
        break;
    case Mode::ListsManage:
        // i18n: max 312 px at 12
        text = tr("Lists | Enter open | Tab delete");
        break;
    case Mode::ListDetail:
        text = detail_list_id_;
        break;
    case Mode::NameList:
        if (adding_word_to_list_)
            text = sfmt(tr("Add word: %s"), name_buf_.c_str());
        else
            text = sfmt(tr("Name: %s"), name_buf_.c_str());
        break;
    case Mode::Setup: {
        const char* name = pack_lang_.empty() ? "-" : pack_lang_.c_str();
        if (study_ == StudyKind::Word) {
            const std::string& front =
                direction_ == 0 ? lang_a_ : lang_b_;
            const std::string& back =
                direction_ == 0 ? lang_b_ : lang_a_;
            text = (front.empty() ? name : pack_code(front)) + " -> " + (back.empty() ? "-" : pack_code(back));
        } else {
            text = sfmt(tr("Prompt: %s"), name);
        }
        break;
    }
    case Mode::Review:
    case Mode::Done:
        text = sfmt(tr("%s | due %d | learned %d | streak %d"),
                    pack_lang_.empty() ? "?" : pack_lang_.c_str(), due_count_, learned_count_, streak_);
        break;
    }
    view::set_label_text(stats_, text.c_str());
}

bool DictionaryFlashcardsScreen::font_can_draw(const std::string& text) {
    if (text.empty()) return false;
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);
    size_t i = 0;
    while (i < text.size()) {
        uint32_t cp = 0;
        const unsigned char c0 = static_cast<unsigned char>(text[i]);
        if (c0 < 0x80) {
            cp = c0;
            ++i;
        } else if ((c0 & 0xE0) == 0xC0 && i + 1 < text.size()) {
            cp = (c0 & 0x1Fu) << 6 | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu);
            i += 2;
        } else if ((c0 & 0xF0) == 0xE0 && i + 2 < text.size()) {
            cp = (c0 & 0x0Fu) << 12 | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 6 |
                 (static_cast<unsigned char>(text[i + 2]) & 0x3Fu);
            i += 3;
        } else if ((c0 & 0xF8) == 0xF0 && i + 3 < text.size()) {
            cp = (c0 & 0x07u) << 18 | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 12 |
                 (static_cast<unsigned char>(text[i + 2]) & 0x3Fu) << 6 |
                 (static_cast<unsigned char>(text[i + 3]) & 0x3Fu);
            i += 4;
        } else {
            return false;
        }
        if (cp == '\n' || cp == '\r' || cp == ' ') continue;
        lv_font_glyph_dsc_t dsc;
        if (!lv_font_get_glyph_dsc(font, &dsc, cp, 0)) return false;
    }
    return true;
}

void DictionaryFlashcardsScreen::skip_headers(int delta) {
    if (rows_.empty()) return;
    const int count = static_cast<int>(rows_.size());
    int next = sel_;
    for (int step = 0; step < count; ++step) {
        next = (next + delta + count) % count;
        if (rows_[static_cast<size_t>(next)].kind != PickKind::Header) break;
    }
    sel_ = next;
}

void DictionaryFlashcardsScreen::move_sel(int delta) {
    if (mode_ == Mode::Setup) {
        const int n = 5; // Start, Words, Direction, POS, Change languages
        setup_sel_ = (setup_sel_ + delta + n) % n;
        rebuild_setup();
        return;
    }
    skip_headers(delta);
    switch (mode_) {
    case Mode::ModeSelect: rebuild_mode_select(); break;
    case Mode::LangPick: rebuild_lang_pick(); break;
    case Mode::ListPick: rebuild_list_pick(); break;
    case Mode::ListsManage: rebuild_lists_manage(); break;
    case Mode::ListDetail: rebuild_list_detail(); break;
    default: break;
    }
}

void DictionaryFlashcardsScreen::rebuild_mode_select() {
    mode_ = Mode::ModeSelect;
    rows_.clear();
    rows_.push_back({PickKind::Action, tr("Definition (1 language)"), "def", {}, {}});
    rows_.push_back({PickKind::Action, tr("Word (2 languages)"), "word", {}, {}});
    rows_.push_back({PickKind::Action, tr("Practice a list"), "practice", {}, {}});
    rows_.push_back({PickKind::Action, tr("Manage lists"), "manage", {}, {}});
    if (sel_ >= static_cast<int>(rows_.size())) sel_ = 0;

    if (!body_) return;
    lv_obj_set_layout(body_, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_align(body_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    while (lv_obj_get_child_count(body_) > 0) lv_obj_delete(lv_obj_get_child(body_, 0));
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);
    refresh_stats();
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        const auto& r = rows_[static_cast<size_t>(i)];
        auto* row = lv_obj_create(body_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, view::kScreenWidth - ui::px(8), kRowH);
        lv_obj_set_style_radius(row, ui::px(4), 0);
        lv_obj_set_style_pad_left(row, ui::px(4), 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        const bool on = i == sel_;
        lv_obj_set_style_bg_opa(row, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(row, on ? tok.surface_sel : tok.bg, 0);
        if (on) lv_obj_add_state(row, LV_STATE_CHECKED);
        view::add_row_pointer(row);
        auto* label = lv_label_create(row);
        view::set_label_text(label, r.label.c_str());
        lv_obj_set_style_text_font(label, font, 0);
        lv_obj_set_style_text_color(label, on ? tok.ink : tok.ink_dim, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_width(label, view::kScreenWidth - ui::px(16));
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 0, 0);
    }
    rebuild_action_bar();
}

void DictionaryFlashcardsScreen::refresh_lang_data() {
    auto installed = tools::dictionary_packs::list_installed();
    std::vector<tools::dictionary_packs::PackInfo> index;
    std::string error;
    const bool fetched = tools::dictionary_packs::fetch_index(index, error);
    if (!fetched) tools::dictionary_packs::load_cached_index(index);
    std::unordered_set<std::string> have;
    for (const auto& p : installed) have.insert(p.id);

    rows_.clear();
    // Start stays at the top so it is always reachable without scrolling past the list.
    rows_.push_back({PickKind::Action, tr("Start"), "continue", {}, {}});
    rows_.push_back({PickKind::Header,
                     study_ == StudyKind::Definition ? tr("- Language -") : tr("- Prompt / Answer -"),
                     {},
                     {},
                     {}});
    if (installed.empty()) {
        rows_.push_back({PickKind::Header, tr("(download below)"), {}, {}, {}});
    } else {
        for (const auto& p : installed) {
            PickRow r;
            r.kind = PickKind::Installed;
            r.installed = p;
            r.id = p.id;
            rows_.push_back(std::move(r));
        }
    }
    rows_.push_back({PickKind::Header, tr("- Download -"), {}, {}, {}});
    bool any = false;
    for (const auto& p : index) {
        if (have.count(p.id())) continue;
        if (p.dict_schema != tools::dictionary_packs::kDictSchema) continue;
        if (p.min_app > tools::dictionary_packs::kMinApp) continue;
        PickRow r;
        r.kind = PickKind::Available;
        r.available = p;
        r.id = p.id();
        r.label = p.name_en + " " + p.tier + " - " + format_size(p.bytes_gz);
        rows_.push_back(std::move(r));
        any = true;
    }
    if (!any) {
        rows_.push_back({PickKind::Header,
                         fetched ? tr("(none new)") : tr("(catalog offline)"),
                         {},
                         {},
                         {}});
    }
}

void DictionaryFlashcardsScreen::rebuild_lang_pick() {
    mode_ = Mode::LangPick;
    refresh_lang_data(); // always re-fetch so newly published packs appear
    if (sel_ >= static_cast<int>(rows_.size())) sel_ = 0;
    if (!body_) return;
    lv_obj_set_layout(body_, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_align(body_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    while (lv_obj_get_child_count(body_) > 0) lv_obj_delete(lv_obj_get_child(body_, 0));
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);
    refresh_stats();

    const int visible = ui::kLarge ? 8 : 5;
    int start = 0;
    if (static_cast<int>(rows_.size()) > visible) {
        start = std::max(0, std::min(sel_ - visible + 1, static_cast<int>(rows_.size()) - visible));
    }
    const int end = std::min(start + visible, static_cast<int>(rows_.size()));
    for (int i = start; i < end; ++i) {
        const auto& r = rows_[static_cast<size_t>(i)];
        auto* row = lv_obj_create(body_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, view::kScreenWidth - ui::px(8), kRowH);
        lv_obj_set_style_radius(row, ui::px(4), 0);
        lv_obj_set_style_pad_left(row, ui::px(4), 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        const bool on = i == sel_;
        const bool header = r.kind == PickKind::Header;
        lv_obj_set_style_bg_opa(row, on && !header ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(row, on ? tok.surface_sel : tok.bg, 0);
        if (!header) {
            if (on) lv_obj_add_state(row, LV_STATE_CHECKED);
            view::add_row_pointer(row);
        }

        char line[160];
        if (r.kind == PickKind::Installed) {
            const char* mark = "";
            if (study_ == StudyKind::Definition) {
                if (r.id == lang_a_) mark = " *";
            } else {
                if (r.id == lang_a_) mark = tr(" [Prompt]");
                else if (r.id == lang_b_) mark = tr(" [Answer]");
            }
            const std::string name =
                r.installed.name_en.empty() ? r.id : (r.installed.name_en + " - " + r.id);
            std::snprintf(line, sizeof(line), "%s%s", name.c_str(), mark);
        } else if (r.kind == PickKind::Available) {
            std::snprintf(line, sizeof(line), "+ %s", r.label.c_str());
        } else {
            std::snprintf(line, sizeof(line), "%s", r.label.c_str());
        }
        auto* label = lv_label_create(row);
        view::set_label_text(label, line);
        lv_obj_set_style_text_font(label, font, 0);
        lv_obj_set_style_text_color(label, header ? tok.accent : (on ? tok.ink : tok.ink_dim), 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_width(label, view::kScreenWidth - ui::px(16));
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 0, 0);
    }
    rebuild_action_bar();
}

void DictionaryFlashcardsScreen::rebuild_list_pick() {
    mode_ = Mode::ListPick;
    tools::dictionary_word_lists::ensure_builtins();
    rows_.clear();
    for (const auto& l : tools::dictionary_word_lists::load_all()) {
        if (l.id == tools::dictionary_word_lists::kIgnore) continue;
        if (l.id == tools::dictionary_word_lists::kLearned) continue;
        const std::string line = list_name(l) + " (" + std::to_string(l.words.size()) + ")";
        rows_.push_back({PickKind::ListRow, line, l.id, {}, {}});
    }
    if (rows_.empty()) rows_.push_back({PickKind::Header, tr("(no practice lists)"), {}, {}, {}});
    if (sel_ >= static_cast<int>(rows_.size())) sel_ = 0;

    if (!body_) return;
    lv_obj_set_layout(body_, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_align(body_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    while (lv_obj_get_child_count(body_) > 0) lv_obj_delete(lv_obj_get_child(body_, 0));
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);
    refresh_stats();
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        const auto& r = rows_[static_cast<size_t>(i)];
        auto* row = lv_obj_create(body_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, view::kScreenWidth - ui::px(8), kRowH);
        lv_obj_set_style_radius(row, ui::px(4), 0);
        lv_obj_set_style_pad_left(row, ui::px(4), 0);
        const bool on = i == sel_;
        lv_obj_set_style_bg_opa(row, on && r.kind != PickKind::Header ? LV_OPA_COVER : LV_OPA_TRANSP,
                                0);
        lv_obj_set_style_bg_color(row, on ? tok.surface_sel : tok.bg, 0);
        if (r.kind != PickKind::Header) {
            if (on) lv_obj_add_state(row, LV_STATE_CHECKED);
            view::add_row_pointer(row);
        }
        auto* label = lv_label_create(row);
        view::set_label_text(label, r.label.c_str());
        lv_obj_set_style_text_font(label, font, 0);
        lv_obj_set_style_text_color(label, on ? tok.ink : tok.ink_dim, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_width(label, view::kScreenWidth - ui::px(16));
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 0, 0);
    }
    rebuild_action_bar();
}

void DictionaryFlashcardsScreen::rebuild_lists_manage() {
    mode_ = Mode::ListsManage;
    tools::dictionary_word_lists::ensure_builtins();
    rows_.clear();
    rows_.push_back({PickKind::Action, tr("+ New custom list"), "new", {}, {}});
    for (const auto& l : tools::dictionary_word_lists::load_all()) {
        const std::string line = list_name(l) + " (" + std::to_string(l.words.size()) + ")";
        rows_.push_back({PickKind::ListRow, line, l.id, {}, {}});
    }
    if (sel_ >= static_cast<int>(rows_.size())) sel_ = 0;

    if (!body_) return;
    lv_obj_set_layout(body_, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_align(body_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    while (lv_obj_get_child_count(body_) > 0) lv_obj_delete(lv_obj_get_child(body_, 0));
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);
    refresh_stats();
    const int visible = ui::kLarge ? 8 : 5;
    int start = 0;
    if (static_cast<int>(rows_.size()) > visible)
        start = std::max(0, std::min(sel_ - visible + 1, static_cast<int>(rows_.size()) - visible));
    const int end = std::min(start + visible, static_cast<int>(rows_.size()));
    for (int i = start; i < end; ++i) {
        const auto& r = rows_[static_cast<size_t>(i)];
        auto* row = lv_obj_create(body_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, view::kScreenWidth - ui::px(8), kRowH);
        lv_obj_set_style_radius(row, ui::px(4), 0);
        lv_obj_set_style_pad_left(row, ui::px(4), 0);
        const bool on = i == sel_;
        lv_obj_set_style_bg_opa(row, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(row, on ? tok.surface_sel : tok.bg, 0);
        if (on) lv_obj_add_state(row, LV_STATE_CHECKED);
        view::add_row_pointer(row);
        auto* label = lv_label_create(row);
        view::set_label_text(label, r.label.c_str());
        lv_obj_set_style_text_font(label, font, 0);
        lv_obj_set_style_text_color(label, on ? tok.ink : tok.ink_dim, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_width(label, view::kScreenWidth - ui::px(16));
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 0, 0);
    }
    rebuild_action_bar();
}

void DictionaryFlashcardsScreen::rebuild_list_detail() {
    mode_ = Mode::ListDetail;
    rows_.clear();
    rows_.push_back({PickKind::Action, tr("+ Add word (type)"), "add", {}, {}});
    rows_.push_back({PickKind::Action, tr("Practice this list"), "practice", {}, {}});
    const auto lists = tools::dictionary_word_lists::load_all();
    if (const auto* l = tools::dictionary_word_lists::find(lists, detail_list_id_)) {
        for (const auto& w : l->words) {
            PickRow r;
            r.kind = PickKind::WordRow;
            r.id = w.lemma;
            r.label = w.lang + ": " + w.lemma;
            rows_.push_back(std::move(r));
        }
    }
    if (sel_ >= static_cast<int>(rows_.size())) sel_ = 0;

    if (!body_) return;
    lv_obj_set_layout(body_, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_align(body_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    while (lv_obj_get_child_count(body_) > 0) lv_obj_delete(lv_obj_get_child(body_, 0));
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);
    refresh_stats();
    const int visible = ui::kLarge ? 8 : 5;
    int start = 0;
    if (static_cast<int>(rows_.size()) > visible)
        start = std::max(0, std::min(sel_ - visible + 1, static_cast<int>(rows_.size()) - visible));
    const int end = std::min(start + visible, static_cast<int>(rows_.size()));
    for (int i = start; i < end; ++i) {
        const auto& r = rows_[static_cast<size_t>(i)];
        auto* row = lv_obj_create(body_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, view::kScreenWidth - ui::px(8), kRowH);
        lv_obj_set_style_radius(row, ui::px(4), 0);
        lv_obj_set_style_pad_left(row, ui::px(4), 0);
        const bool on = i == sel_;
        lv_obj_set_style_bg_opa(row, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(row, on ? tok.surface_sel : tok.bg, 0);
        if (on) lv_obj_add_state(row, LV_STATE_CHECKED);
        view::add_row_pointer(row);
        auto* label = lv_label_create(row);
        view::set_label_text(label, r.label.c_str());
        lv_obj_set_style_text_font(label, font, 0);
        lv_obj_set_style_text_color(label, on ? tok.ink : tok.ink_dim, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_width(label, view::kScreenWidth - ui::px(16));
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 0, 0);
    }
    rebuild_action_bar();
}

void DictionaryFlashcardsScreen::rebuild_name_list() {
    mode_ = Mode::NameList;
    if (!body_) return;
    lv_obj_set_layout(body_, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_align(body_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    while (lv_obj_get_child_count(body_) > 0) lv_obj_delete(lv_obj_get_child(body_, 0));
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    auto* note = lv_label_create(body_);
    lv_label_set_text(note, adding_word_to_list_ ? tr("Type lemma · Enter adds")
                                                 : tr("Type list name · Enter save"));
    lv_obj_set_style_text_font(note, font ? font : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(note, tok.ink_dim, 0);
    refresh_stats();
    rebuild_action_bar();
}

void DictionaryFlashcardsScreen::rebuild_setup() {
    mode_ = Mode::Setup;
    if (!body_) return;
    lv_obj_set_layout(body_, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_align(body_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    while (lv_obj_get_child_count(body_) > 0) lv_obj_delete(lv_obj_get_child(body_, 0));
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);
    refresh_stats();

    std::string dir = direction_ == 0 ? lang_a_ + " -> " + lang_b_ : lang_b_ + " -> " + lang_a_;
    if (study_ == StudyKind::Definition) dir = tr("Word -> definition");

    // "Cards" = how many flashcards this session (from the frequency pool).
    std::vector<std::string> items = {tr("Start"), sfmt(tr("Cards: %d"), word_cap_),
                                      sfmt(tr("Direction: %s"), dir.c_str()),
                                      sfmt(tr("POS: %s"), pos_name(pos_filter_))};
    if (study_ == StudyKind::Word || study_ == StudyKind::Definition)
        items.push_back(tr("Change languages"));

    const int n = static_cast<int>(items.size());
    if (setup_sel_ >= n) setup_sel_ = 0;
    for (int i = 0; i < n; ++i) {
        auto* row = lv_obj_create(body_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, view::kScreenWidth - ui::px(8), kRowH);
        lv_obj_set_style_radius(row, ui::px(4), 0);
        lv_obj_set_style_pad_left(row, ui::px(4), 0);
        const bool on = i == setup_sel_;
        lv_obj_set_style_bg_opa(row, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(row, on ? tok.surface_sel : tok.bg, 0);
        if (on) lv_obj_add_state(row, LV_STATE_CHECKED);
        view::add_row_pointer(row);
        auto* label = lv_label_create(row);
        view::set_label_text(label, items[static_cast<size_t>(i)].c_str());
        lv_obj_set_style_text_font(label, font, 0);
        lv_obj_set_style_text_color(label, on ? tok.ink : tok.ink_dim, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_width(label, view::kScreenWidth - ui::px(16));
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 0, 0);
    }
    rebuild_action_bar();
}

bool DictionaryFlashcardsScreen::begin_from_lang_pick(bool start_now) {
    if (study_ == StudyKind::Definition) {
        if (lang_a_.empty()) {
            show_toast(tr("Pick one language"));
            return false;
        }
    } else if (lang_a_.empty() || lang_b_.empty() || lang_a_ == lang_b_) {
        show_toast(tr("Pick prompt + answer langs"));
        return false;
    }
    tools::dictionary_lang_prefs::set_flash_pair(lang_a_, lang_b_);
    direction_ = 0; // Prompt = lang_a, Answer = lang_b
    tools::dictionary_packs::set_active_pack(lang_a_);
    tools::dictionary::reload();
    pack_lang_ = pack_code(lang_a_);
    pack_tier_ = (lang_a_.find("full") != std::string::npos) ? "full" : "lite";
    setup_sel_ = 0;
    save_progress();
    if (start_now) {
        start_review();
    } else {
        rebuild_setup();
    }
    return true;
}

void DictionaryFlashcardsScreen::start_download_selected() {
    if (rows_.empty() || dl_.running) return;
    const auto& r = rows_[static_cast<size_t>(sel_)];
    if (r.kind != PickKind::Available) return;
    std::string error;
    if (!tools::dictionary_packs::start_download(r.available, dl_, error)) {
        show_toast(error.empty() ? "no curl" : error); // i18n-ignore: error
    }
}

void DictionaryFlashcardsScreen::activate() {
    if (mode_ == Mode::ModeSelect) {
        if (rows_.empty()) return;
        const auto& id = rows_[static_cast<size_t>(sel_)].id;
        if (id == "def") {
            study_ = StudyKind::Definition;
            lang_b_.clear();
            practice_list_id_.clear();
            sel_ = 0; // Start row
            refresh_lang_data();
            rebuild_lang_pick();
        } else if (id == "word") {
            study_ = StudyKind::Word;
            practice_list_id_.clear();
            sel_ = 0; // Start row
            refresh_lang_data();
            rebuild_lang_pick();
        } else if (id == "practice") {
            sel_ = 0;
            rebuild_list_pick();
        } else if (id == "manage") {
            sel_ = 0;
            rebuild_lists_manage();
        }
        return;
    }

    if (mode_ == Mode::LangPick) {
        if (rows_.empty()) return;
        const auto& r = rows_[static_cast<size_t>(sel_)];
        if (r.kind == PickKind::Available) {
            start_download_selected();
            return;
        }
        if (r.kind == PickKind::Installed) {
            if (study_ == StudyKind::Definition) {
                lang_a_ = (lang_a_ == r.id) ? "" : r.id;
            } else {
                if (lang_a_ == r.id) lang_a_.clear();
                else if (lang_b_ == r.id) lang_b_.clear();
                else if (lang_a_.empty()) lang_a_ = r.id;
                else if (lang_b_.empty()) lang_b_ = r.id;
                else lang_b_ = r.id;
            }
            rebuild_lang_pick();
            return;
        }
        if (r.kind == PickKind::Action && r.id == "continue") {
            begin_from_lang_pick(/*start_now=*/true);
        }
        return;
    }

    if (mode_ == Mode::ListPick) {
        if (rows_.empty() || rows_[static_cast<size_t>(sel_)].kind != PickKind::ListRow) return;
        practice_list_id_ = rows_[static_cast<size_t>(sel_)].id;
        study_ = StudyKind::Definition; // list practice uses def-style card when 1 lang in word
        // Prefer active/search pack for lookups.
        if (lang_a_.empty()) lang_a_ = tools::dictionary_packs::load_active_id();
        if (lang_a_.empty()) {
            const auto installed = tools::dictionary_packs::list_installed();
            if (!installed.empty()) lang_a_ = installed.front().id;
        }
        if (lang_a_.empty()) {
            show_toast(tr("Install a language first"));
            return;
        }
        tools::dictionary_packs::set_active_pack(lang_a_);
        tools::dictionary::reload();
        pack_lang_ = pack_code(lang_a_);
        pack_tier_ = (lang_a_.find("full") != std::string::npos) ? "full" : "lite";
        start_review();
        return;
    }

    if (mode_ == Mode::ListsManage) {
        if (rows_.empty()) return;
        const auto& r = rows_[static_cast<size_t>(sel_)];
        if (r.id == "new") {
            name_buf_.clear();
            naming_new_list_ = true;
            adding_word_to_list_ = false;
            pending_add_lang_.clear();
            pending_add_lemma_.clear();
            detail_list_id_.clear();
            rebuild_name_list();
            return;
        }
        if (r.kind == PickKind::ListRow) {
            detail_list_id_ = r.id;
            sel_ = 0;
            rebuild_list_detail();
        }
        return;
    }

    if (mode_ == Mode::ListDetail) {
        if (rows_.empty()) return;
        const auto& r = rows_[static_cast<size_t>(sel_)];
        if (r.id == "add") {
            name_buf_.clear();
            naming_new_list_ = false;
            adding_word_to_list_ = true;
            pending_add_lang_.clear();
            pending_add_lemma_.clear();
            rebuild_name_list();
            return;
        }
        if (r.id == "practice") {
            practice_list_id_ = detail_list_id_;
            if (lang_a_.empty()) lang_a_ = tools::dictionary_packs::load_active_id();
            if (lang_a_.empty()) {
                show_toast(tr("Install a language first"));
                return;
            }
            tools::dictionary_packs::set_active_pack(lang_a_);
            tools::dictionary::reload();
            pack_lang_ = pack_code(lang_a_);
            pack_tier_ = (lang_a_.find("full") != std::string::npos) ? "full" : "lite";
            start_review();
            return;
        }
        return;
    }

    if (mode_ == Mode::NameList) {
        if (name_buf_.empty()) {
            show_toast(adding_word_to_list_ ? tr("Enter a word") : tr("Enter a name"));
            return;
        }
        if (adding_word_to_list_) {
            const std::string lang = pack_code(
                lang_a_.empty() ? tools::dictionary_packs::load_active_id() : lang_a_);
            tools::dictionary_word_lists::add_word(detail_list_id_, lang, name_buf_);
            show_toast(sfmt(tr("Added %s"), name_buf_.c_str()));
            name_buf_.clear();
            adding_word_to_list_ = false;
            sel_ = 0;
            rebuild_list_detail();
        } else if (naming_new_list_) {
            const auto id = tools::dictionary_word_lists::create_list(name_buf_);
            if (!id.empty() && !pending_add_lemma_.empty()) {
                tools::dictionary_word_lists::add_word(id, pending_add_lang_, pending_add_lemma_);
            }
            show_toast(id.empty() ? "failed" : sfmt(tr("Created %s"), name_buf_.c_str())); // i18n-ignore: error
            name_buf_.clear();
            naming_new_list_ = false;
            pending_add_lang_.clear();
            pending_add_lemma_.clear();
            const bool back = return_to_review_;
            return_to_review_ = false;
            sel_ = 0;
            if (back && !queue_.empty()) {
                mode_ = Mode::Review;
                rebuild_review();
            } else {
                rebuild_lists_manage();
            }
        }
        return;
    }

    if (mode_ == Mode::Setup) {
        if (setup_sel_ == 0) {
            start_review();
        } else if (setup_sel_ == 1) {
            // Session length: how many cards to draw this run.
            if (word_cap_ <= 50) word_cap_ = 100;
            else if (word_cap_ <= 100) word_cap_ = 250;
            else if (word_cap_ <= 250) word_cap_ = 500;
            else if (word_cap_ <= 500) word_cap_ = 1000;
            else if (word_cap_ <= 1000) word_cap_ = 2500;
            else if (word_cap_ <= 2500) word_cap_ = 5000;
            else word_cap_ = 50;
            save_progress();
            rebuild_setup();
        } else if (setup_sel_ == 2) {
            if (study_ == StudyKind::Word) {
                direction_ = direction_ ? 0 : 1;
                save_progress();
            }
            rebuild_setup();
        } else if (setup_sel_ == 3) {
            pos_filter_ = (pos_filter_ + 1) % 5;
            save_progress();
            rebuild_setup();
        } else {
            sel_ = 0;
            refresh_lang_data();
            rebuild_lang_pick();
        }
        return;
    }
}

void DictionaryFlashcardsScreen::start_review() {
    queue_.clear();
    qi_ = 0;
    showing_back_ = false;
    const int today = tools::dictionary_flashcards::today_day();
    auto settings = tools::dictionary_flashcards::load_settings();
    if (settings.new_day != today) {
        settings.new_today = 0;
        settings.new_day = today;
        if (settings.last_grade_day && today - settings.last_grade_day > 1) settings.streak = 0;
        tools::dictionary_flashcards::save_settings(settings);
    }
    streak_ = settings.streak;

    const std::string front_id =
        (study_ == StudyKind::Word && direction_ == 1) ? lang_b_ : lang_a_;
    const std::string back_id =
        (study_ == StudyKind::Word && direction_ == 1) ? lang_a_ : lang_b_;
    const std::string src_pack = front_id.empty() ? lang_a_ : front_id;
    if (src_pack.empty() || !tools::dictionary_packs::pack_installed(src_pack)) {
        mode_ = Mode::Done;
        while (body_ && lv_obj_get_child_count(body_) > 0) lv_obj_delete(lv_obj_get_child(body_, 0));
        if (body_) {
            const auto tok = tokens();
            auto* note = lv_label_create(body_);
            lv_label_set_text(note, tr("Pick an installed language"));
            lv_obj_set_style_text_color(note, tok.ink_dim, 0);
        }
        rebuild_action_bar();
        return;
    }
    // Keep lookup/search in sync, but the deck pool always reads src_pack by path
    // so search prefs / a stuck English active pack cannot override prompt language.
    tools::dictionary_packs::set_active_pack(src_pack);
    tools::dictionary::reload();
    pack_lang_ = pack_code(src_pack);
    pack_tier_ = (src_pack.find("full") != std::string::npos) ? "full" : "lite";
    const std::string ans_pack = back_id;
    const auto peek_src =
        tools::dictionary_packs::peek_header(tools::dictionary_packs::pack_path(src_pack));
    const auto peek_ans =
        ans_pack.empty()
            ? tools::dictionary_packs::HeaderPeek{}
            : tools::dictionary_packs::peek_header(tools::dictionary_packs::pack_path(ans_pack));
    const std::string src_code = peek_src.lang.empty() ? pack_code(src_pack) : peek_src.lang;
    const std::string ans_code = peek_ans.lang.empty() ? pack_code(ans_pack) : peek_ans.lang;
    pack_lang_ = src_code.empty() ? pack_lang_ : src_code;
    // Always skip Don't show again; also skip Learned for random decks.
    const auto blocked = tools::dictionary_word_lists::blocked_keys(pack_lang_);

    // Reverse index on the answer pack: folded gloss → answer lemma.
    std::unordered_map<std::string, std::string> ans_by_translation;
    if (study_ == StudyKind::Word && !ans_pack.empty() &&
        (peek_ans.translation_lang == src_code || peek_ans.translation_lang == "en" ||
         peek_ans.translation_lang == peek_src.translation_lang)) {
        ans_by_translation = tools::dictionary::translation_index(ans_pack);
        // Drop useless same-lemma mappings (broken packs that copy the headword into
        // the translation field).
        for (auto it = ans_by_translation.begin(); it != ans_by_translation.end();) {
            if (it->first == tools::dictionary::fold_key(it->second))
                it = ans_by_translation.erase(it);
            else
                ++it;
        }
    }

    auto trim_ws = [](std::string s) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '(')) s.erase(s.begin());
        while (!s.empty() && (s.back() == ' ' || s.back() == ')' || s.back() == '.')) s.pop_back();
        return s;
    };

    // Skip infinitive "to", articles, and dictionary meta — these produced bogus answers
    // like "to" / "t" / "o" for Spanish verbs ("to abandon…").
    auto is_noise_token = [&](const std::string& raw) {
        const std::string t = tools::dictionary::fold_key(trim_ws(raw));
        if (t.empty() || t.size() <= 1) return true;
        if (t.find('/') != std::string::npos) return true; // t/o, w/, etc.
        static const char* kNoise[] = {
            "to",  "a",   "an",  "the", "of",  "or",  "and", "be",  "is",  "are", "was",
            "were","in",  "on",  "at",  "for", "by",  "with","from","as",  "it",  "its",
            "that","this","plural","initialism","abbreviation","misspelling","see","also",
            "someone","something","oneself", nullptr};
        for (int i = 0; kNoise[i]; ++i) {
            if (t == kNoise[i]) return true;
        }
        return false;
    };

    auto is_meta_gloss = [&](const std::string& p) {
        const std::string f = tools::dictionary::fold_key(p);
        return f.rfind("plural of ", 0) == 0 || f.rfind("initialism of ", 0) == 0 || // i18n-ignore: compared
               f.rfind("abbreviation of ", 0) == 0 || f.rfind("misspelling of ", 0) == 0 || // i18n-ignore: compared
               f.rfind("alternative form of ", 0) == 0 || f.rfind("see ", 0) == 0; // i18n-ignore: compared
    };

    auto split_gloss_parts = [](const std::string& s) {
        std::vector<std::string> parts;
        std::string cur;
        for (char c : s) {
            // Do not split on '/' — that broke tokens like nothing useful and is not a sense sep.
            if (c == ';' || c == ',' || c == '|') {
                if (!cur.empty()) {
                    parts.push_back(cur);
                    cur.clear();
                }
            } else {
                cur.push_back(c);
            }
        }
        if (!cur.empty()) parts.push_back(cur);
        return parts;
    };

    // Ordered lookup candidates from an English (or pivot) gloss.
    auto gloss_candidates = [&](const std::string& gloss) {
        std::vector<std::string> out;
        auto push_unique = [&](std::string s) {
            s = trim_ws(std::move(s));
            if (s.empty() || is_noise_token(s) || is_meta_gloss(s)) return;
            for (const auto& e : out) {
                if (tools::dictionary::fold_key(e) == tools::dictionary::fold_key(s)) return;
            }
            out.push_back(std::move(s));
        };
        for (auto part : split_gloss_parts(gloss)) {
            part = trim_ws(part);
            if (part.empty() || is_meta_gloss(part)) continue;
            // Strip leading noise words: "to abandon" → "abandon"
            std::string stripped = part;
            for (;;) {
                size_t sp = stripped.find(' ');
                if (sp == std::string::npos) break;
                const std::string head = stripped.substr(0, sp);
                if (!is_noise_token(head)) break;
                stripped = trim_ws(stripped.substr(sp + 1));
            }
            push_unique(stripped); // phrase without leading "to"/articles
            // Then individual content tokens from the stripped phrase.
            size_t i = 0;
            while (i < stripped.size()) {
                while (i < stripped.size() && (stripped[i] == ' ' || stripped[i] == '(')) ++i;
                size_t j = i;
                while (j < stripped.size() && stripped[j] != ' ' && stripped[j] != '(' &&
                       stripped[j] != ')')
                    ++j;
                if (j > i) push_unique(stripped.substr(i, j - i));
                i = j + (j < stripped.size() ? 1 : 0);
            }
        }
        return out;
    };

    auto bind_answer_entry = [&](Card& card, const tools::dictionary::Entry& be) {
        card.back = be.lemma;
        card.back_def.clear();
        card.example.clear();
        if (!be.senses.empty()) {
            card.back_def = be.senses.front().definition;
            card.example = be.senses.front().example;
        }
    };

    auto lookup_answer_pack = [&](Card& card, const std::string& query) -> bool {
        if (ans_pack.empty() || query.empty() || is_noise_token(query)) return false;
        tools::dictionary::Entry be;
        if (!tools::dictionary::exact_in_pack(ans_pack, query, be)) return false;
        if (is_noise_token(be.lemma)) return false;
        if (tools::dictionary::fold_key(be.lemma) == tools::dictionary::fold_key(card.front))
            return false;
        bind_answer_entry(card, be);
        return true;
    };

    auto resolve_answer_from_hint = [&](Card& card, const std::string& hint) -> bool {
        if (hint.empty()) return false;
        const auto cands = gloss_candidates(hint);
        for (const auto& c : cands) {
            if (lookup_answer_pack(card, c)) return true;
        }
        // Reverse-index path (EN lemma → L2, or EN gloss → L2).
        for (const auto& c : cands) {
            auto it = ans_by_translation.find(tools::dictionary::fold_key(c));
            if (it == ans_by_translation.end()) continue;
            if (lookup_answer_pack(card, it->second)) return true;
        }
        auto it = ans_by_translation.find(tools::dictionary::fold_key(hint));
        if (it != ans_by_translation.end() && lookup_answer_pack(card, it->second)) return true;

        // Fallback: show the cleaned gloss itself (never a bare "to").
        if (!cands.empty()) {
            card.back = cands.front();
            card.back_def.clear();
            card.example.clear();
            // Still try to attach a definition from a later single-token candidate.
            for (size_t i = 1; i < cands.size(); ++i) {
                tools::dictionary::Entry be;
                if (!tools::dictionary::exact_in_pack(ans_pack, cands[i], be)) continue;
                if (is_noise_token(be.lemma)) continue;
                if (!be.senses.empty()) card.back_def = be.senses.front().definition;
                if (!be.senses.empty()) card.example = be.senses.front().example;
                break;
            }
            return true;
        }
        return false;
    };

    auto make_card = [&](const tools::dictionary::Entry& e, int box, int due, bool hand,
                         bool is_new) -> Card {
        Card card;
        card.lemma = e.lemma;
        card.lang = pack_lang_;
        card.box = box;
        card.due_day = due;
        card.from_hand = hand;
        card.is_new = is_new;
        card.front = e.lemma;
        card.front_pron = e.pronunciation;
        card.example.clear();
        card.back.clear();
        card.back_def.clear();

        if (study_ == StudyKind::Definition ||
            (!practice_list_id_.empty() && study_ != StudyKind::Word)) {
            if (!e.senses.empty() && !e.senses.front().definition.empty())
                card.back = e.senses.front().definition;
            else if (!e.translations.empty())
                card.back = e.translations.front();
            if (!e.senses.empty()) card.example = e.senses.front().example;
            return card;
        }

        // Word mode:
        //  front = prompt-language lemma
        //  back  = answer-language lemma (from ans_pack)
        //  back_def = definition of that answer lemma (from ans_pack)
        const std::string gloss = e.translations.empty() ? std::string() : e.translations.front();
        const bool gloss_is_real =
            !gloss.empty() &&
            tools::dictionary::fold_key(gloss) != tools::dictionary::fold_key(e.lemma);

        if (ans_code == src_code) {
            // Same language both sides — not a valid Word deck.
        } else if (peek_src.translation_lang == ans_code && gloss_is_real) {
            // e.g. Spanish → English: gloss is already in the answer language.
            resolve_answer_from_hint(card, gloss);
        } else if (ans_code == "en" && gloss_is_real) {
            resolve_answer_from_hint(card, gloss);
        } else if ((peek_ans.translation_lang == src_code || src_code == "en" ||
                    peek_ans.translation_lang == "en") &&
                   !e.lemma.empty()) {
            // e.g. English → Spanish / Slovak: reverse-lookup via answer pack gloss index.
            resolve_answer_from_hint(card, e.lemma);
        } else if (peek_src.translation_lang == "en" && peek_ans.translation_lang == "en" &&
                   gloss_is_real) {
            // e.g. Spanish → Slovak via shared English gloss.
            resolve_answer_from_hint(card, gloss);
        }

        return card;
    };

    // Fresh entropy every Start.
    std::random_device rd;
    const unsigned seed = rd() ^ static_cast<unsigned>(std::time(nullptr)) ^
                          (static_cast<unsigned>(reinterpret_cast<uintptr_t>(this)) * 2654435761u);
    std::mt19937 rng{seed};

    auto shuffle_queue = [&]() {
        if (queue_.size() < 2) return;
        std::shuffle(queue_.begin(), queue_.end(), rng);
    };

    // Practice a list: random order, skip Don't show again / Learned.
    if (!practice_list_id_.empty()) {
        const auto lists = tools::dictionary_word_lists::load_all();
        if (const auto* l = tools::dictionary_word_lists::find(lists, practice_list_id_)) {
            for (const auto& w : l->words) {
                if (blocked.count(tools::dictionary_word_lists::key(w.lang, w.lemma))) continue;
                tools::dictionary::Entry e;
                bool ok = false;
                if (!w.lang.empty() && w.lang != pack_lang_) {
                    for (const auto& ip : tools::dictionary_packs::list_installed()) {
                        if (pack_code(ip.id) != w.lang) continue;
                        ok = tools::dictionary::exact_in_pack(ip.id, w.lemma, e);
                        if (ok) break;
                    }
                }
                if (!ok) ok = tools::dictionary::exact(w.lemma, e);
                if (!ok) continue;
                queue_.push_back(make_card(e, 1, today, true, false));
                ++due_count_;
            }
        }
        if (queue_.empty()) {
            mode_ = Mode::Done;
            while (lv_obj_get_child_count(body_) > 0) lv_obj_delete(lv_obj_get_child(body_, 0));
            const auto tok = tokens();
            auto* note = lv_label_create(body_);
            lv_label_set_text(note, tr("List empty / no matches"));
            lv_obj_set_style_text_color(note, tok.ink_dim, 0);
            refresh_stats();
            rebuild_action_bar();
            return;
        }
        shuffle_queue();
        mode_ = Mode::Review;
        rebuild_review();
        return;
    }

    // Random session from the frequency pool — not alphabetical / due-file order.
    due_count_ = 0;
    learned_count_ = 0;
    const auto progress = tools::dictionary_flashcards::load_cards();
    std::unordered_map<std::string, tools::dictionary_flashcards::CardProgress> known;
    for (const auto& c : progress) {
        if (c.lang != pack_lang_ || c.tier != pack_tier_) continue;
        if (c.box >= 3) ++learned_count_;
        known[c.lemma] = c;
    }

    // Always sample from the prompt pack file — never the search-preferred / DCT1 backend.
    auto pool = tools::dictionary::lemmas_by_freq_in_pack(
        src_pack, static_cast<uint32_t>(word_cap_), pos_char(pos_filter_), 0);
    {
        std::vector<std::string> filtered;
        filtered.reserve(pool.size());
        for (const auto& lem : pool) {
            if (blocked.count(tools::dictionary_word_lists::key(pack_lang_, lem))) continue;
            filtered.push_back(lem);
        }
        pool.swap(filtered);
    }
    std::shuffle(pool.begin(), pool.end(), rng);

    // Words/Cards setting = how many cards this session (not a separate daily cap).
    const int session_n = std::max(1, word_cap_);
    int taken = 0;
    for (const auto& lem : pool) {
        if (taken >= session_n) break;
        tools::dictionary::Entry e;
        if (!tools::dictionary::exact_in_pack(src_pack, lem, e)) continue;
        int box = 1;
        int due = today;
        bool hand = false;
        const auto it = known.find(lem);
        if (it != known.end()) {
            box = it->second.box;
            due = it->second.due_day;
            hand = it->second.hand_added;
        }
        Card card = make_card(e, box, due, hand, it == known.end());
        // Word mode: skip lemmas that could not resolve into the answer language.
        if (study_ == StudyKind::Word && (card.back.empty() || card.back == "?")) continue;
        queue_.push_back(std::move(card));
        ++taken;
        ++due_count_;
    }

    if (queue_.empty()) {
        mode_ = Mode::Done;
        while (lv_obj_get_child_count(body_) > 0) lv_obj_delete(lv_obj_get_child(body_, 0));
        const auto tok = tokens();
        auto* note = lv_label_create(body_);
        lv_label_set_text(note, tr("No cards available"));
        lv_obj_set_style_text_color(note, tok.ink_dim, 0);
        refresh_stats();
        rebuild_action_bar();
        return;
    }
    // Pool was already shuffled; queue order follows that sample. Shuffle again for safety.
    shuffle_queue();
    mode_ = Mode::Review;
    rebuild_review();
}

void DictionaryFlashcardsScreen::rebuild_review() {
    if (!body_ || qi_ >= queue_.size()) {
        mode_ = Mode::Done;
        lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
        while (lv_obj_get_child_count(body_) > 0) lv_obj_delete(lv_obj_get_child(body_, 0));
        const auto tok = tokens();
        auto* note = lv_label_create(body_);
        lv_label_set_text(note, tr("Deck done"));
        lv_obj_set_style_text_color(note, tok.ink_dim, 0);
        rebuild_action_bar();
        return;
    }
    while (lv_obj_get_child_count(body_) > 0) lv_obj_delete(lv_obj_get_child(body_, 0));
    const auto& card = queue_[qi_];
    const auto tok = tokens();
    // Guess face: as large as possible. Revealed: shrink prompt, show answer + def.
    const lv_font_t* font_guess = assets().load_standard_font(36);
    if (!font_guess) font_guess = assets().load_standard_font(32);
    if (!font_guess) font_guess = assets().load_standard_font(28);
    if (!font_guess) font_guess = assets().load_standard_font(24);
    const lv_font_t* font16 = assets().load_standard_font(16);
    const lv_font_t* font14 = assets().load_standard_font(14);
    const lv_font_t* font12 = assets().load_standard_font(12);
    const lv_font_t* font10 = assets().load_standard_font(10);
    if (!font16) font16 = font14 ? font14 : KVX_FONT(14);
    if (!font14) font14 = KVX_FONT(14);
    if (!font12) font12 = KVX_FONT(12);
    if (!font10) font10 = KVX_FONT(12);
    if (!font_guess) font_guess = font16;
    refresh_stats();

    const int content_w = view::kScreenWidth - ui::px(8);

    const lv_font_t* font_ans = assets().load_standard_font(28);
    if (!font_ans) font_ans = assets().load_standard_font(24);
    if (!font_ans) font_ans = font16;

    if (showing_back_) {
        // Manual stack (no flex) — large answer, then definition.
        lv_obj_set_layout(body_, LV_LAYOUT_NONE);
        lv_obj_add_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_scroll_to_y(body_, 0, LV_ANIM_OFF);

        int y = ui::px(2);
        auto add_lab = [&](const std::string& text, const lv_font_t* font, lv_color_t color) {
            if (text.empty()) return;
            auto* lab = lv_label_create(body_);
            view::set_label_text(lab, text.c_str());
            lv_obj_set_style_text_font(lab, font, 0);
            lv_obj_set_style_text_color(lab, color, 0);
            lv_obj_set_width(lab, content_w);
            lv_obj_set_height(lab, LV_SIZE_CONTENT);
            lv_label_set_long_mode(lab, LV_LABEL_LONG_WRAP);
            lv_obj_set_style_text_align(lab, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_align(lab, LV_ALIGN_TOP_MID, 0, y);
            lv_obj_update_layout(lab);
            y += static_cast<int>(lv_obj_get_height(lab)) + 6;
        };

        add_lab(card.front, font12, tok.ink_dim);
        // Word mode: big answer lemma. Definition mode: standard-size meaning text.
        if (study_ == StudyKind::Word) {
            add_lab(card.back, font_ans ? font_ans : font16, tok.ink);
            if (!card.back_def.empty()) add_lab(card.back_def, font14, tok.ink);
        } else {
            add_lab(card.back, font14, tok.ink);
        }
        if (!card.example.empty()) add_lab(card.example, font12, tok.ink_dim);
        lv_obj_update_layout(body_);
    } else {
        // Guess face: huge centered prompt word.
        lv_obj_set_layout(body_, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
        lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_align(body_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        auto* front = lv_label_create(body_);
        view::set_label_text(front, card.front.c_str());
        lv_obj_set_style_text_font(front, font_guess, 0);
        lv_obj_set_style_text_color(front, tok.ink, 0);
        lv_obj_set_width(front, content_w);
        lv_obj_set_style_flex_grow(front, 0, 0);
        lv_label_set_long_mode(front, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_align(front, LV_TEXT_ALIGN_CENTER, 0);

        if (!card.front_pron.empty() && font_can_draw(card.front_pron)) {
            auto* pron = lv_label_create(body_);
            lv_label_set_text(pron, card.front_pron.c_str());
            lv_obj_set_style_text_font(pron, font12, 0);
            lv_obj_set_style_text_color(pron, tok.accent, 0);
            lv_obj_set_width(pron, content_w);
            lv_obj_set_style_flex_grow(pron, 0, 0);
            lv_label_set_long_mode(pron, LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_align(pron, LV_TEXT_ALIGN_CENTER, 0);
        }

        auto* hint = lv_label_create(body_);
        lv_label_set_text(hint, study_ == StudyKind::Definition
                                    ? tr("Enter/Space = meaning")
                                    : tr("Enter/Space = answer"));
        lv_obj_set_style_text_font(hint, font10, 0);
        lv_obj_set_style_text_color(hint, tok.ink_dim, 0);
        lv_obj_set_width(hint, content_w);
        lv_obj_set_style_flex_grow(hint, 0, 0);
        lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    }
    rebuild_action_bar();
}

void DictionaryFlashcardsScreen::scroll_review(int dy) {
    if (!body_ || mode_ != Mode::Review || !showing_back_) return;
    lv_obj_scroll_by(body_, 0, dy, LV_ANIM_OFF);
}

void DictionaryFlashcardsScreen::flip_card() {
    showing_back_ = !showing_back_;
    rebuild_review();
}

void DictionaryFlashcardsScreen::open_add_to_list_menu() {
    if (qi_ >= queue_.size()) return;
    const auto card = queue_[qi_];
    std::vector<view::widgets::ContextAction> acts;
    tools::dictionary_word_lists::ensure_builtins();
    for (const auto& l : tools::dictionary_word_lists::load_all()) {
        if (l.id == tools::dictionary_word_lists::kIgnore) continue;
        if (l.id == tools::dictionary_word_lists::kLearned) continue;
        if (l.id == tools::dictionary_word_lists::kWant) continue;
        const std::string lid = l.id;
        const std::string name = list_name(l);
        acts.push_back({name, view::ICON_MENU_DICT, [this, lid, card, name]() {
                            tools::dictionary_word_lists::add_word(lid, card.lang, card.lemma);
                            show_toast(sfmt(tr("Added to %s"), name.c_str()));
                        }});
    }
    acts.push_back({tr("+ New list…"), view::ICON_INFO, [this, card]() {
                        name_buf_.clear();
                        detail_list_id_.clear();
                        naming_new_list_ = true;
                        adding_word_to_list_ = false;
                        return_to_review_ = true;
                        pending_add_lang_ = card.lang;
                        pending_add_lemma_ = card.lemma;
                        rebuild_name_list();
                    }});
    if (acts.empty()) {
        show_toast(tr("No custom lists yet"));
        return;
    }
    open_context_menu(tr("Add to list"), std::move(acts));
}

void DictionaryFlashcardsScreen::open_review_menu() {
    if (qi_ >= queue_.size()) return;
    const auto card = queue_[qi_];
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({tr("Don't show again"), view::ICON_INFO, [this]() { hide_card(); }});
    acts.push_back({tr("Learned"), view::ICON_CHECK, [this]() { mark_learned(); }});
    acts.push_back({tr("Want to learn"), view::ICON_MENU_DICT, [this, card]() {
                        tools::dictionary_word_lists::add_word(tools::dictionary_word_lists::kWant,
                                                              card.lang, card.lemma);
                        show_toast(tr("Want to learn"));
                    }});
    acts.push_back({tr("Favorites"), view::ICON_INFO, [this, card]() {
                        tools::dictionary_word_lists::add_word(
                            tools::dictionary_word_lists::kFavorites, card.lang, card.lemma);
                        show_toast(tr("Favorited"));
                    }});
    acts.push_back({tr("Add to list…"), view::ICON_MENU_DICT, [this]() { open_add_to_list_menu(); }});
    acts.push_back({tr("Daily new 5/10/20/50"), view::ICON_INFO, [this]() {
                        if (daily_new_ == 5) daily_new_ = 10;
                        else if (daily_new_ == 10) daily_new_ = 20;
                        else if (daily_new_ == 20) daily_new_ = 50;
                        else daily_new_ = 5;
                        save_progress();
                        show_toast(sfmt(tr("Daily new: %d"), daily_new_));
                    }});
    open_context_menu(tr("Card"), std::move(acts));
}

void DictionaryFlashcardsScreen::finish_deck_if_done() {
    showing_back_ = false;
    if (qi_ >= queue_.size()) {
        mode_ = Mode::Done;
        lv_obj_set_layout(body_, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
        lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
        while (lv_obj_get_child_count(body_) > 0) lv_obj_delete(lv_obj_get_child(body_, 0));
        auto* note = lv_label_create(body_);
        lv_label_set_text(note, tr("Deck done"));
        refresh_stats();
        rebuild_action_bar();
        return;
    }
    rebuild_review();
}

void DictionaryFlashcardsScreen::advance_card() {
    if (mode_ != Mode::Review || qi_ >= queue_.size()) return;
    ++qi_;
    --due_count_;
    if (due_count_ < 0) due_count_ = 0;
    finish_deck_if_done();
}

void DictionaryFlashcardsScreen::hide_card() {
    if (mode_ != Mode::Review || qi_ >= queue_.size()) return;
    const auto& card = queue_[qi_];
    tools::dictionary_word_lists::add_word(tools::dictionary_word_lists::kIgnore, card.lang,
                                           card.lemma);
    show_toast(tr("Hidden"));
    ++qi_;
    --due_count_;
    if (due_count_ < 0) due_count_ = 0;
    finish_deck_if_done();
}

void DictionaryFlashcardsScreen::mark_learned() {
    if (mode_ != Mode::Review || qi_ >= queue_.size()) return;
    const auto& card = queue_[qi_];
    tools::dictionary_word_lists::add_word(tools::dictionary_word_lists::kLearned, card.lang,
                                           card.lemma);
    tools::dictionary_word_lists::add_word(tools::dictionary_word_lists::kIgnore, card.lang,
                                           card.lemma);
    ++learned_count_;
    show_toast(tr("Learned"));
    ++qi_;
    --due_count_;
    if (due_count_ < 0) due_count_ = 0;
    finish_deck_if_done();
}

const char* DictionaryFlashcardsScreen::typing_hint() const {
    // i18n: max 264 px at 11
    if (mode_ == Mode::NameList) return tr("Type · Enter save · Esc cancel");
    return nullptr;
}

bool DictionaryFlashcardsScreen::handle_key(uint32_t key) {
    if (mode_ == Mode::NameList) {
        if (key == LV_KEY_ESC) {
            const bool back = return_to_review_;
            const bool was_adding = adding_word_to_list_;
            naming_new_list_ = false;
            adding_word_to_list_ = false;
            return_to_review_ = false;
            pending_add_lang_.clear();
            pending_add_lemma_.clear();
            name_buf_.clear();
            if (back && !queue_.empty()) {
                mode_ = Mode::Review;
                rebuild_review();
            } else if (was_adding && !detail_list_id_.empty()) {
                rebuild_list_detail();
            } else {
                rebuild_lists_manage();
            }
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n') {
            activate();
            return true;
        }
        if (key == LV_KEY_BACKSPACE || key == 8) {
            if (!name_buf_.empty()) name_buf_.pop_back();
            refresh_stats();
            return true;
        }
        if (key >= 32 && key <= 126) {
            name_buf_.push_back(static_cast<char>(key));
            refresh_stats();
            return true;
        }
        return true;
    }

    if (mode_ == Mode::Review) {
        if (key == LV_KEY_ESC) {
            practice_list_id_.clear();
            rebuild_setup();
            return true;
        }
        if (key == LV_KEY_ENTER || key == '\n' || key == ' ') {
            flip_card();
            return true;
        }
        if (showing_back_ && (key == LV_KEY_UP || ui::cp_arrow(key, 'f'))) {
            scroll_review(24);
            return true;
        }
        if (showing_back_ && (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x'))) {
            scroll_review(-24);
            return true;
        }
        if (key == platform::kKeyTab) {
            open_review_menu();
            return true;
        }
        return KvxScreen::handle_key(key);
    }

    if (mode_ == Mode::Done) {
        if (key == LV_KEY_ENTER || key == '\n' || key == LV_KEY_ESC) {
            practice_list_id_.clear();
            sel_ = 0;
            rebuild_mode_select();
            return true;
        }
        return KvxScreen::handle_key(key);
    }

    if (mode_ == Mode::ListsManage && key == platform::kKeyTab) {
        if (!rows_.empty() && rows_[static_cast<size_t>(sel_)].kind == PickKind::ListRow) {
            const auto id = rows_[static_cast<size_t>(sel_)].id;
            if (tools::dictionary_word_lists::delete_list(id)) {
                show_toast(tr("Deleted"));
                sel_ = 0;
                rebuild_lists_manage();
            } else {
                show_toast("Can't delete builtin"); // i18n-ignore: error
            }
            return true;
        }
    }

    if (mode_ == Mode::ListDetail && key == platform::kKeyTab) {
        if (!rows_.empty() && rows_[static_cast<size_t>(sel_)].kind == PickKind::WordRow) {
            const auto lemma = rows_[static_cast<size_t>(sel_)].id;
            const std::string lang = pack_code(lang_a_.empty()
                                                   ? tools::dictionary_packs::load_active_id()
                                                   : lang_a_);
            tools::dictionary_word_lists::remove_word(detail_list_id_, lang, lemma);
            show_toast(tr("Removed"));
            rebuild_list_detail();
            return true;
        }
    }

    if (key == LV_KEY_ESC) {
        if (mode_ == Mode::LangPick || mode_ == Mode::ListPick || mode_ == Mode::ListsManage ||
            mode_ == Mode::Setup) {
            sel_ = 0;
            rebuild_mode_select();
            return true;
        }
        if (mode_ == Mode::ListDetail) {
            sel_ = 0;
            rebuild_lists_manage();
            return true;
        }
        return KvxScreen::handle_key(key);
    }
    if (key == LV_KEY_DOWN) {
        move_sel(1);
        return true;
    }
    if (key == LV_KEY_UP) {
        move_sel(-1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n') {
        activate();
        return true;
    }
    if (key == LV_KEY_ESC && dl_.running) {
        tools::dictionary_packs::cancel_download(dl_);
        dl_ = {};
        show_toast(tr("cancelled"));
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> DictionaryFlashcardsScreen::nav_actions() {
    if (mode_ == Mode::Review) {
        // i18n: each label max 60 px at 12
        // Keys 4–8 on the action bar. 5/6/7 are the primary review actions.
        return {{
            {nullptr, [this]() { flip_card(); }, trc("action bar", "Flip")},
            {nullptr, [this]() { hide_card(); }, trc("action bar", "Hide")},
            {nullptr, [this]() { advance_card(); }, trc("action bar", "Next")},
            {nullptr, [this]() { mark_learned(); }, trc("action bar", "Learn")},
            {nullptr, [this]() { open_review_menu(); }, trc("action bar", "More")},
        }};
    }
    if (mode_ == Mode::LangPick) {
        // Key 6 = Start deck with the selected language(s).
        return {{
            {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
            {view::ICON_CARET_UP, [this]() { move_sel(-1); }},
            {nullptr, [this]() { begin_from_lang_pick(true); }, trc("action bar", "Start")},
            {view::ICON_CARET_DOWN, [this]() { move_sel(1); }},
            {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
        }};
    }
    if (mode_ == Mode::Setup) {
        return {{
            {view::ICON_ARROW_BACK, [this]() { rebuild_lang_pick(); }},
            {view::ICON_CARET_UP, [this]() { move_sel(-1); }},
            {nullptr, [this]() { start_review(); }, trc("action bar", "Start")},
            {view::ICON_CARET_DOWN, [this]() { move_sel(1); }},
            {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
        }};
    }
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_CARET_UP, [this]() { move_sel(-1); }},
        {view::ICON_CHECK, [this]() { activate(); }},
        {view::ICON_CARET_DOWN, [this]() { move_sel(1); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen

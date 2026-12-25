#include "dictionary_lookup_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "audio.h"
#include "dictionary.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "sam_tts.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cstdio>
#include <thread>

namespace screen {
namespace {

constexpr int kRowH = ui::kLarge ? view::kListRowH : ui::px(18);
constexpr int kRowGap = ui::px(2);
constexpr int kInputY = ui::px(2);

const char* pos_label(tools::dictionary::Pos p) {
    switch (p) {
    case tools::dictionary::Pos::Noun: return tr("noun");
    case tools::dictionary::Pos::Verb: return tr("verb");
    case tools::dictionary::Pos::Adj: return tr("adj");
    case tools::dictionary::Pos::Adv: return tr("adv");
    }
    return "?";
}

void speak_async(std::string text, std::string sam, bool phonetic) {
    std::thread([text = std::move(text), sam = std::move(sam), phonetic]() {
        tools::SamVoice voice;
        voice.phonetic = phonetic && !sam.empty();
        const std::string& src = voice.phonetic ? sam : text;
        std::vector<int16_t> pcm;
        std::string err;
        if (!tools::sam_render(src, voice, pcm, err) || pcm.empty()) return;
        const std::string play = platform::raw_pcm_player(22050);
        FILE* pipe = popen(play.c_str(), "w");
        if (!pipe) return;
        setvbuf(pipe, nullptr, _IONBF, 0);
        fwrite(pcm.data(), sizeof(int16_t), pcm.size(), pipe);
        pclose(pipe);
    }).detach();
}

} // namespace

DictionaryLookupScreen::DictionaryLookupScreen(viewmodel::BaseViewModel& view_model,
                                               app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

int DictionaryLookupScreen::visible_rows() const { return visible_; }

void DictionaryLookupScreen::build() {
    tools::dictionary::ensure_loaded();
    query_ = tools::dictionary::load_last_query();

    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);

    input_ = view::make_line_input(content(), tok, font, view::kScreenWidth - ui::px(8));
    {
        std::string ph = tr("Look up a word");
        if (tools::dictionary::using_pack()) {
            const std::string lang = tools::dictionary::active_lang_code();
            if (!lang.empty()) ph = sfmt(tr("Look up (%s)"), lang.c_str());
        }
        view::set_placeholder(input_, ph.c_str());
    }
    lv_textarea_set_text(input_, query_.c_str());
    lv_obj_align(input_, LV_ALIGN_TOP_MID, 0, kInputY);
    lv_obj_update_layout(input_);

    heading_ = lv_label_create(content());
    lv_obj_set_style_text_font(heading_, font, 0);
    lv_obj_set_style_text_color(heading_, tok.accent, 0);
    lv_obj_set_width(heading_, view::kScreenWidth - ui::px(16));
    lv_obj_align(heading_, LV_ALIGN_TOP_LEFT, ui::px(8), lv_obj_get_y(input_) + lv_obj_get_height(input_) + ui::px(1));
    lv_label_set_text(heading_, "");
    lv_obj_add_flag(heading_, LV_OBJ_FLAG_HIDDEN);

    const int list_y = lv_obj_get_y(input_) + lv_obj_get_height(input_) + ui::px(14);
    const int avail = view::kContentHeight - list_y;
    const int stride = kRowH + kRowGap;
    visible_ = stride > 0 ? avail / stride : 1;
    if (!ui::kLarge && visible_ > 5) visible_ = 5;
    if (visible_ < 1) visible_ = 1;

    list_ = lv_obj_create(content());
    lv_obj_remove_style_all(list_);
    lv_obj_set_size(list_, view::kScreenWidth, visible_ * stride);
    lv_obj_align(list_, LV_ALIGN_TOP_MID, 0, list_y);
    lv_obj_set_style_pad_row(list_, kRowGap, 0);
    lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(list_, LV_OBJ_FLAG_SCROLLABLE);
    rebuild();
}

void DictionaryLookupScreen::rebuild() {
    if (!list_) return;
    while (lv_obj_get_child_count(list_) > 0) {
        lv_obj_delete(lv_obj_get_child(list_, 0));
    }
    shown_.clear();

    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);

    auto add_note = [&](const char* text) {
        auto* row = lv_label_create(list_);
        view::set_label_text(row, text);
        lv_obj_set_width(row, view::kScreenWidth - ui::px(16));
        lv_obj_set_style_text_font(row, font, 0);
        lv_obj_set_style_text_color(row, tok.ink_dim, 0);
        lv_obj_set_style_pad_left(row, ui::px(8), 0);
    };

    if (tools::dictionary::empty()) {
        mode_ = Mode::EmptyBlob;
        if (heading_) {
            lv_obj_add_flag(heading_, LV_OBJ_FLAG_HIDDEN);
        }
        add_note("dictionary data is not installed"); // i18n-ignore: error
        return;
    }

    if (query_.empty()) {
        mode_ = Mode::Recent;
        shown_ = tools::dictionary::load_recent();
        if (static_cast<int>(shown_.size()) > 5) shown_.resize(5);
        if (heading_) {
            if (shown_.empty()) {
                lv_obj_add_flag(heading_, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_clear_flag(heading_, LV_OBJ_FLAG_HIDDEN);
                lv_label_set_text(heading_, tr("Recent"));
            }
        }
        if (shown_.empty()) {
            mode_ = Mode::Note;
            add_note(tr("No recent lookups"));
            return;
        }
    } else {
        shown_ = tools::dictionary::prefix(query_, 20);
        if (!shown_.empty()) {
            mode_ = Mode::Prefix;
            if (heading_) lv_obj_add_flag(heading_, LV_OBJ_FLAG_HIDDEN);
        } else {
            tools::dictionary::Entry exact_entry;
            if (tools::dictionary::exact(query_, exact_entry)) {
                mode_ = Mode::Prefix;
                shown_.push_back(exact_entry.lemma);
                if (heading_) lv_obj_add_flag(heading_, LV_OBJ_FLAG_HIDDEN);
            } else {
                mode_ = Mode::Suggest;
                shown_ = tools::dictionary::suggest(query_, 5);
                if (heading_) {
                    if (shown_.empty()) {
                        lv_obj_add_flag(heading_, LV_OBJ_FLAG_HIDDEN);
                    } else {
                        lv_obj_clear_flag(heading_, LV_OBJ_FLAG_HIDDEN);
                        lv_label_set_text(heading_, tr("Did you mean"));
                    }
                }
                if (shown_.empty()) {
                    mode_ = Mode::Note;
                    add_note(tr("No matches"));
                    return;
                }
            }
        }
    }

    if (selected_ >= static_cast<int>(shown_.size())) selected_ = 0;
    if (selected_ < 0) selected_ = 0;

    int start = 0;
    if (static_cast<int>(shown_.size()) > visible_) {
        start = selected_ - visible_ + 1;
        if (start < 0) start = 0;
        const int max_start = static_cast<int>(shown_.size()) - visible_;
        if (start > max_start) start = max_start;
    }
    const int end = std::min(start + visible_, static_cast<int>(shown_.size()));
    for (int i = start; i < end; ++i) {
        const auto& lemma = shown_[static_cast<size_t>(i)];
        auto* row = lv_obj_create(list_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, view::kScreenWidth - ui::px(12), kRowH);
        lv_obj_set_style_radius(row, ui::px(4), 0);
        lv_obj_set_style_pad_left(row, ui::px(6), 0);
        lv_obj_set_style_pad_right(row, ui::px(6), 0);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        const bool on = i == selected_;
        lv_obj_set_style_bg_opa(row, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(row, on ? tok.surface_sel : tok.bg, 0);
        if (on) lv_obj_add_state(row, LV_STATE_CHECKED);
        view::add_row_pointer(row);

        auto* label = lv_label_create(row);
        view::set_label_text(label, lemma.c_str());
        lv_obj_set_style_text_font(label, font, 0);
        lv_obj_set_style_text_color(label, on ? tok.ink : tok.ink_dim, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_flex_grow(label, 1);

        tools::dictionary::Entry entry;
        if (tools::dictionary::exact(lemma, entry) && !entry.senses.empty()) {
            auto* pos = lv_label_create(row);
            lv_label_set_text(pos, pos_label(entry.senses.front().pos));
            lv_obj_set_style_text_font(pos, font, 0);
            lv_obj_set_style_text_color(pos, on && ui::kLarge ? tok.ink : tok.accent, 0);
        }
    }
}

void DictionaryLookupScreen::move_selection(int delta) {
    if (shown_.empty()) return;
    const int count = static_cast<int>(shown_.size());
    selected_ = (selected_ + delta + count) % count;
    rebuild();
}

void DictionaryLookupScreen::activate() {
    if (shown_.empty() || selected_ < 0 || selected_ >= static_cast<int>(shown_.size())) return;
    const std::string lemma = shown_[static_cast<size_t>(selected_)];
    tools::dictionary::remember_lookup(lemma);
    tools::dictionary::save_last_query(query_);
    view_model().open_dictionary_entry(lemma);
}

void DictionaryLookupScreen::speak_lemma(const std::string& lemma) {
    tools::dictionary::Entry entry;
    if (!tools::dictionary::exact(lemma, entry) || entry.sam_phonemes.empty()) return;
    speak_async(lemma, entry.sam_phonemes, true);
    show_toast(tr("Speaking…"));
}

void DictionaryLookupScreen::open_row_menu() {
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({tr("Dictionary menu"), view::ICON_MENU_DICT,
                    [this]() { view_model().open_dictionary(); }});
    acts.push_back({tr("Manage Languages"), view::ICON_INFO,
                    [this]() { view_model().open_dictionary_manage(); }});
    acts.push_back({tr("Flash Cards"), view::ICON_MENU_DICT,
                    [this]() { view_model().open_dictionary_flashcards(); }});

    if (!shown_.empty() && selected_ >= 0 && selected_ < static_cast<int>(shown_.size())) {
        const std::string lemma = shown_[static_cast<size_t>(selected_)];
        const bool bookmarked = tools::dictionary::is_bookmarked(lemma);
        acts.push_back({bookmarked ? tr("Remove bookmark") : tr("Bookmark"), view::ICON_MENU_DICT,
                        [this, lemma, bookmarked]() {
                            if (bookmarked) tools::dictionary::remove_bookmark(lemma);
                            else tools::dictionary::add_bookmark(lemma);
                            show_toast(bookmarked ? tr("Bookmark removed") : tr("Bookmarked"));
                        }});
        tools::dictionary::Entry entry;
        if (tools::dictionary::exact(lemma, entry) && !entry.sam_phonemes.empty()) {
            acts.push_back({tr("Speak"), view::ICON_SPEAKER, [this, lemma]() { speak_lemma(lemma); }});
        }
        acts.push_back({tools::dictionary::using_pack() ? tr("Pack credit") : tr("WordNet credit"),
                        view::ICON_INFO, [this]() {
                            show_toast(tools::dictionary::credit_title() + " · " +
                                           i18n::clip(tools::dictionary::credit_body(), 80),
                                       2800);
                        }});
        open_context_menu(lemma, std::move(acts));
        return;
    }
    open_context_menu(tr("Dictionary"), std::move(acts));
}

bool DictionaryLookupScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_ESC) {
        tools::dictionary::save_last_query(query_);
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

const char* DictionaryLookupScreen::typing_hint() const {
    // i18n: max 264 px at 11
    return tr("Type · Enter open · Esc back");
}

std::array<view::widgets::ActionSlot, 5> DictionaryLookupScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_CARET_UP, [this]() { move_selection(-1); }},
        {view::ICON_CHECK, [this]() { activate(); }},
        {view::ICON_CARET_DOWN, [this]() { move_selection(1); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen

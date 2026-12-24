#include "dictionary_entry_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "audio.h"
#include "clipboard.h"
#include "dictionary_flashcards.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "sam_tts.h"
#include "theme.h"
#include "ui_const.h"

#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace screen {
namespace {

constexpr int kScrollStep = ui::px(24);

const char* pos_word(tools::dictionary::Pos p) {
    switch (p) {
    case tools::dictionary::Pos::Noun: return tr("noun");
    case tools::dictionary::Pos::Verb: return tr("verb");
    case tools::dictionary::Pos::Adj: return tr("adj");
    case tools::dictionary::Pos::Adv: return tr("adv");
    }
    return "?";
}

lv_obj_t* make_chip(lv_obj_t* parent, const char* text, bool active, const view::KvxTokens& tok,
                    const lv_font_t* font) {
    auto* chip = lv_obj_create(parent);
    lv_obj_remove_style_all(chip);
    lv_obj_set_size(chip, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(chip, ui::px(3), 0);
    lv_obj_set_style_pad_hor(chip, ui::px(4), 0);
    lv_obj_set_style_pad_ver(chip, ui::px(1), 0);
    lv_obj_set_style_bg_opa(chip, active ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(chip, active ? tok.accent : tok.bg, 0);
    lv_obj_clear_flag(chip, LV_OBJ_FLAG_SCROLLABLE);
    auto* lbl = lv_label_create(chip);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, active ? tok.bg : tok.ink_dim, 0);
    lv_obj_update_layout(chip);
    return chip;
}

} // namespace

DictionaryEntryScreen::DictionaryEntryScreen(viewmodel::BaseViewModel& view_model,
                                             app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    speak_thread_ = std::thread([this]() { speaker_main(); });
    init();
}

DictionaryEntryScreen::~DictionaryEntryScreen() {
    {
        std::lock_guard<std::mutex> lock(speak_mu_);
        speak_stop_ = true;
        speak_pending_ = false;
    }
    speak_cv_.notify_all();
    if (speak_thread_.joinable()) speak_thread_.join();
}

void DictionaryEntryScreen::speaker_main() {
    while (true) {
        std::string text;
        bool phonetic = false;
        std::size_t gen = 0;
        {
            std::unique_lock<std::mutex> lock(speak_mu_);
            speak_cv_.wait(lock, [this]() { return speak_stop_ || speak_pending_; });
            if (speak_stop_) return;
            text = speak_text_;
            phonetic = speak_phonetic_;
            speak_pending_ = false;
            gen = speak_gen_;
        }
        tools::SamVoice voice;
        voice.phonetic = phonetic;
        std::vector<int16_t> pcm;
        std::string err;
        if (!tools::sam_render(text, voice, pcm, err) || pcm.empty()) continue;
        {
            std::lock_guard<std::mutex> lock(speak_mu_);
            if (speak_stop_ || gen != speak_gen_) continue;
        }
        const std::string play = platform::raw_pcm_player(22050);
        FILE* pipe = popen(play.c_str(), "w");
        if (!pipe) continue;
        setvbuf(pipe, nullptr, _IONBF, 0);
        constexpr std::size_t kChunk = 4096;
        for (std::size_t off = 0; off < pcm.size(); off += kChunk) {
            {
                std::lock_guard<std::mutex> lock(speak_mu_);
                if (speak_stop_ || gen != speak_gen_) break;
            }
            const std::size_t n = std::min(kChunk, pcm.size() - off);
            if (fwrite(pcm.data() + off, sizeof(int16_t), n, pipe) != n) break;
        }
        pclose(pipe);
    }
}

void DictionaryEntryScreen::queue_speak(std::string text, bool phonetic) {
    {
        std::lock_guard<std::mutex> lock(speak_mu_);
        speak_text_ = std::move(text);
        speak_phonetic_ = phonetic;
        speak_pending_ = true;
        ++speak_gen_;
    }
    speak_cv_.notify_one();
}

const char* DictionaryEntryScreen::filter_label(PosFilter f) const {
    // i18n: short, all five fit in 290 px at 10
    switch (f) {
    case PosFilter::All: return trc("word type", "All");
    case PosFilter::Noun: return trc("word type", "Noun");
    case PosFilter::Verb: return trc("word type", "Verb");
    case PosFilter::Adj: return trc("word type", "Adj");
    case PosFilter::Adv: return trc("word type", "Adv");
    }
    return trc("word type", "All");
}

char DictionaryEntryScreen::filter_pos_char(PosFilter f) const {
    switch (f) {
    case PosFilter::Noun: return 'n';
    case PosFilter::Verb: return 'v';
    case PosFilter::Adj: return 'a';
    case PosFilter::Adv: return 'r';
    case PosFilter::All: break;
    }
    return 0;
}

void DictionaryEntryScreen::build() {
    tools::dictionary::ensure_loaded();
    const auto tok = tokens();
    credit_.build(root(), assets(), tok);

    const lv_font_t* font14 = assets().load_standard_font(14);
    if (!font14) font14 = KVX_FONT(14);
    const lv_font_t* font12 = assets().load_standard_font(12);
    if (!font12) font12 = KVX_FONT(12);
    const lv_font_t* font10 = assets().load_standard_font(10);
    if (!font10) font10 = KVX_FONT(12);
    const lv_font_t* italic = assets().load_font("NotoSans-Italic.ttf", 11);
    if (!italic) italic = font10;

    headword_ = lv_label_create(content());
    lv_obj_set_style_text_font(headword_, font14, 0);
    lv_obj_set_style_text_color(headword_, tok.ink, 0);
    lv_obj_set_width(headword_, view::kScreenWidth - ui::px(8));
    lv_label_set_long_mode(headword_, LV_LABEL_LONG_DOT);
    lv_obj_align(headword_, LV_ALIGN_TOP_LEFT, ui::px(4), 0);

    pron_ = lv_label_create(content());
    lv_obj_set_style_text_font(pron_, italic, 0);
    lv_obj_set_style_text_color(pron_, tok.accent, 0);
    lv_obj_set_width(pron_, view::kScreenWidth - ui::px(8));
    lv_label_set_long_mode(pron_, LV_LABEL_LONG_DOT);
    lv_obj_align(pron_, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(16));

    chips_ = lv_obj_create(content());
    lv_obj_remove_style_all(chips_);
    lv_obj_set_size(chips_, view::kScreenWidth - ui::px(8), ui::px(16));
    lv_obj_set_flex_flow(chips_, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(chips_, ui::px(3), 0);
    lv_obj_set_flex_align(chips_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(chips_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(chips_, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(30));

    footer_ = lv_label_create(content());
    lv_obj_set_style_text_font(footer_, font10, 0);
    lv_obj_set_style_text_color(footer_, tok.ink_dim, 0);
    lv_obj_set_width(footer_, view::kScreenWidth - ui::px(8));
    lv_obj_align(footer_, LV_ALIGN_BOTTOM_LEFT, ui::px(4), -ui::px(1));

    body_ = lv_obj_create(content());
    lv_obj_remove_style_all(body_);
    lv_obj_set_width(body_, view::kScreenWidth);
    // No flex on the scroll parent — a single wrapped label (see rebuild_ui).
    lv_obj_set_style_pad_hor(body_, ui::px(4), 0);
    lv_obj_set_scroll_dir(body_, LV_DIR_VER);
    lv_obj_add_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(body_, LV_SCROLLBAR_MODE_OFF);

    const std::string word = view_model().model().work_output();
    load_lemma(word.empty() ? "dictionary" : word, false);
}

void DictionaryEntryScreen::load_lemma(const std::string& lemma, bool push_current) {
    if (push_current && !entry_.lemma.empty()) {
        nav_stack_.push_back(entry_.lemma);
    }
    tools::dictionary::Entry next;
    if (!tools::dictionary::exact(lemma, next) || next.senses.empty()) {
        entry_ = {};
        entry_.lemma = lemma;
        entry_.senses.clear();
    } else {
        entry_ = std::move(next);
    }
    tools::dictionary::remember_lookup(entry_.lemma);
    pos_filter_ = PosFilter::All;
    rebuild_filters();
    rebuild_ui();
}

void DictionaryEntryScreen::rebuild_filters() {
    filtered_.clear();
    word_links_.clear();
    const char want = filter_pos_char(pos_filter_);
    for (int i = 0; i < static_cast<int>(entry_.senses.size()); ++i) {
        if (want == 0 || static_cast<char>(entry_.senses[static_cast<size_t>(i)].pos) == want) {
            filtered_.push_back(i);
        }
    }
    for (int fi = 0; fi < static_cast<int>(filtered_.size()); ++fi) {
        const auto& sense = entry_.senses[static_cast<size_t>(filtered_[static_cast<size_t>(fi)])];
        for (const auto& w : sense.synonyms) word_links_.push_back({w, fi + 1});
        for (const auto& w : sense.antonyms) word_links_.push_back({w, fi + 1});
    }
}

void DictionaryEntryScreen::rebuild_ui() {
    const auto tok = tokens();
    const lv_font_t* font12 = assets().load_standard_font(12);
    if (!font12) font12 = KVX_FONT(12);
    const lv_font_t* font10 = assets().load_standard_font(10);
    if (!font10) font10 = KVX_FONT(12);
    const lv_font_t* italic = assets().load_font("NotoSans-Italic.ttf", 11);
    if (!italic) italic = font10;

    if (headword_) view::set_label_text(headword_, entry_.lemma.c_str());

    const bool have_pron = !entry_.pronunciation.empty();
    if (pron_) {
        if (have_pron) {
            lv_obj_clear_flag(pron_, LV_OBJ_FLAG_HIDDEN);
            view::set_label_text(pron_, entry_.pronunciation.c_str());
        } else {
            lv_obj_add_flag(pron_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    const int chips_y = have_pron ? ui::px(30) : ui::px(16);
    if (chips_) lv_obj_set_y(chips_, chips_y);

    while (chips_ && lv_obj_get_child_count(chips_) > 0) {
        lv_obj_delete(lv_obj_get_child(chips_, 0));
    }
    if (chips_) {
        const PosFilter order[] = {PosFilter::All, PosFilter::Noun, PosFilter::Verb, PosFilter::Adj,
                                   PosFilter::Adv};
        for (PosFilter f : order) {
            make_chip(chips_, filter_label(f), f == pos_filter_, tok, font10);
        }
    }

    const int body_y = chips_y + ui::px(18);
    const int body_h = std::max(ui::px(20), view::kContentHeight - body_y - ui::px(12));
    if (body_) {
        lv_obj_set_pos(body_, 0, body_y);
        lv_obj_set_size(body_, view::kScreenWidth, body_h);
        while (lv_obj_get_child_count(body_) > 0) {
            lv_obj_delete(lv_obj_get_child(body_, 0));
        }
        lv_obj_scroll_to_y(body_, 0, LV_ANIM_OFF);
    }

    if (entry_.senses.empty()) {
        if (body_) {
            auto* note = lv_label_create(body_);
            view::set_label_text(note, tr("No entry found"));
            lv_obj_set_style_text_font(note, font12, 0);
            lv_obj_set_style_text_color(note, tok.ink_dim, 0);
        }
        if (footer_) lv_label_set_text(footer_, "");
        return;
    }

    if (filtered_.empty()) {
        if (body_) {
            auto* note = lv_label_create(body_);
            view::set_label_text(note, tr("No senses for this POS"));
            lv_obj_set_style_text_font(note, font12, 0);
            lv_obj_set_style_text_color(note, tok.ink_dim, 0);
        }
        if (footer_) lv_label_set_text(footer_, tr("0 filtered"));
        return;
    }

    // One wrapped label inside the scroll box — avoids flex children expanding to
    // ~viewport height (huge blank gaps between senses).
    if (body_) {
        std::string text;
        auto append_line = [&](const std::string& line) {
            if (line.empty()) return;
            if (!text.empty()) text.push_back('\n');
            text += line;
        };
        auto append_blank = [&]() {
            if (!text.empty() && text.back() != '\n') text.push_back('\n');
        };

        if (!entry_.translations.empty()) {
            append_line(std::string("EN  ") + entry_.translations.front()); // i18n-ignore: dictionary text
            append_blank();
        }
        for (const auto& hit : tools::dictionary::cross_lookups(entry_.lemma)) {
            const std::string title =
                hit.lang.empty() ? hit.pack_id
                                 : (hit.name_en.empty() ? hit.lang : hit.name_en + " (" + hit.lang + ")");
            std::string gloss;
            if (!hit.entry.translations.empty()) gloss = hit.entry.translations.front();
            else if (!hit.entry.senses.empty()) gloss = hit.entry.senses.front().definition;
            else gloss = hit.entry.lemma;
            append_line(title + "  " + gloss);
        }
        if (!text.empty() && !filtered_.empty()) append_blank();

        for (int fi = 0; fi < static_cast<int>(filtered_.size()); ++fi) {
            if (fi) append_blank();
            const int sense_i = filtered_[static_cast<size_t>(fi)];
            const auto& sense = entry_.senses[static_cast<size_t>(sense_i)];
            append_line(std::to_string(fi + 1) + "  " + pos_word(sense.pos));
            append_line(sense.definition);
            if (!sense.example.empty()) append_line(std::string("a. ") + sense.example); // i18n-ignore: dictionary text
            auto join_words = [](const char* prefix, const std::vector<std::string>& words) {
                if (words.empty()) return std::string();
                std::string line = prefix;
                line += ' ';
                for (size_t wi = 0; wi < words.size(); ++wi) {
                    if (wi) line += ", ";
                    line += words[wi];
                }
                return line;
            };
            append_line(join_words(tr("Syn"), sense.synonyms));
            append_line(join_words(tr("Ant"), sense.antonyms));
        }

        auto* lab = lv_label_create(body_);
        lv_obj_set_style_base_dir(lab, LV_BASE_DIR_LTR, 0); // the words of the dictionary
        lv_label_set_text(lab, text.c_str());
        lv_obj_set_style_text_font(lab, font12, 0);
        lv_obj_set_style_text_color(lab, tok.ink, 0);
        lv_obj_set_width(lab, view::kScreenWidth - ui::px(12));
        lv_obj_set_height(lab, LV_SIZE_CONTENT);
        lv_label_set_long_mode(lab, LV_LABEL_LONG_WRAP);
        lv_obj_align(lab, LV_ALIGN_TOP_LEFT, 0, 0);
        lv_obj_add_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(body_, LV_DIR_VER);
        lv_obj_scroll_to_y(body_, 0, LV_ANIM_OFF);
        lv_obj_update_layout(body_);
    }

    if (footer_) {
        const int n = static_cast<int>(filtered_.size());
        const char* text = pos_filter_ == PosFilter::All ? trn("%d sense · F/X scroll", "%d senses · F/X scroll", n)
                                                         : tr("%d filtered · F/X scroll");
        lv_label_set_text(footer_, sfmt(text, n).c_str());
    }
}

void DictionaryEntryScreen::scroll_body(int dy) {
    if (!body_) return;
    lv_obj_scroll_by(body_, 0, dy, LV_ANIM_OFF);
}

void DictionaryEntryScreen::move_pos_filter(int delta) {
    int cur = static_cast<int>(pos_filter_);
    cur = (cur + delta + 5) % 5;
    pos_filter_ = static_cast<PosFilter>(cur);
    rebuild_filters();
    rebuild_ui();
}

void DictionaryEntryScreen::pop_nav() {
    if (nav_stack_.empty()) {
        view_model().go_back();
        return;
    }
    const std::string prev = nav_stack_.back();
    nav_stack_.pop_back();
    tools::dictionary::Entry next;
    if (tools::dictionary::exact(prev, next)) {
        entry_ = std::move(next);
    } else {
        entry_ = {};
        entry_.lemma = prev;
    }
    pos_filter_ = PosFilter::All;
    rebuild_filters();
    rebuild_ui();
}

void DictionaryEntryScreen::copy_definition() {
    if (filtered_.empty()) return;
    // Copy the first filtered sense (plain scroll view has no focused block).
    const int sense_i = filtered_.front();
    const auto& sense = entry_.senses[static_cast<size_t>(sense_i)];
    std::ostringstream ss;
    ss << entry_.lemma << " (" << pos_word(sense.pos) << ")\n" << sense.definition;
    if (!sense.example.empty()) ss << "\na. " << sense.example; // i18n-ignore: dictionary text
    tools::clipboard_set(ss.str());
    show_toast(tr("Copied"));
}

void DictionaryEntryScreen::speak_current() {
    if (entry_.sam_phonemes.empty()) return;
    queue_speak(entry_.sam_phonemes, true);
    show_toast(tr("Speaking…"));
}

void DictionaryEntryScreen::show_credit() {
    const std::string title = tools::dictionary::credit_title();
    credit_.show(title.c_str(), tools::dictionary::credit_body());
}

void DictionaryEntryScreen::open_menu() {
    const bool bookmarked = tools::dictionary::is_bookmarked(entry_.lemma);
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({tr("Copy definition"), view::ICON_INFO, [this]() { copy_definition(); }});
    acts.push_back({bookmarked ? tr("Remove bookmark") : tr("Bookmark"), view::ICON_MENU_DICT,
                    [this, bookmarked]() {
                        if (bookmarked) tools::dictionary::remove_bookmark(entry_.lemma);
                        else tools::dictionary::add_bookmark(entry_.lemma);
                        show_toast(bookmarked ? tr("Bookmark removed") : tr("Bookmarked"));
                    }});
    if (!entry_.sam_phonemes.empty()) {
        acts.push_back({tr("Speak"), view::ICON_SPEAKER, [this]() { speak_current(); }});
    }
    if (tools::dictionary::using_pack()) {
        acts.push_back({tr("Add to deck"), view::ICON_MENU_DICT, [this]() {
                            if (tools::dictionary_flashcards::add_lemma_to_deck(entry_.lemma)) {
                                show_toast(tr("Added to deck"));
                            } else {
                                show_toast("Could not add"); // i18n-ignore: error
                            }
                        }});
    }
    // Up to 8 related lemmas so Enter-nav still works without sense-block selection.
    int added = 0;
    for (const auto& link : word_links_) {
        if (added >= 8) break;
        const std::string lemma = link.lemma;
        acts.push_back({std::string("-> ") + lemma, view::ICON_MENU_DICT,
                        [this, lemma]() { load_lemma(lemma, true); }});
        ++added;
    }
    acts.push_back({tools::dictionary::using_pack() ? tr("Pack credit") : tr("WordNet credit"),
                    view::ICON_INFO, [this]() { show_credit(); }});
    open_context_menu(entry_.lemma, std::move(acts));
}

bool DictionaryEntryScreen::handle_key(uint32_t key) {
    if (credit_.visible()) return credit_.handle_key(key);

    if (key == LV_KEY_ESC) {
        view_model().go_back();
        return true;
    }
    if (key == LV_KEY_BACKSPACE || key == 8) {
        pop_nav();
        return true;
    }
    if (key == LV_KEY_UP || key == 'f' || key == 'F') {
        scroll_body(kScrollStep);
        return true;
    }
    if (key == LV_KEY_DOWN || key == 'x' || key == 'X') {
        scroll_body(-kScrollStep);
        return true;
    }
    if (view::mirror_key(root(), key) == LV_KEY_LEFT) {
        move_pos_filter(-1);
        return true;
    }
    if (view::mirror_key(root(), key) == LV_KEY_RIGHT) {
        move_pos_filter(1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n') {
        if (!entry_.sam_phonemes.empty()) speak_current();
        return true;
    }
    if (key == platform::kKeyTab) {
        open_menu();
        return true;
    }
    return KvxScreen::handle_key(key);
}

const char* DictionaryEntryScreen::typing_hint() const {
    // nullptr → menus map bare F/X to up/down (scroll).
    return nullptr;
}

std::array<view::widgets::ActionSlot, 5> DictionaryEntryScreen::nav_actions() {
    std::array<view::widgets::ActionSlot, 5> slots{{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_CARET_UP, [this]() { scroll_body(kScrollStep); }},
        {nullptr, {}},
        {view::ICON_CARET_DOWN, [this]() { scroll_body(-kScrollStep); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
    if (!entry_.sam_phonemes.empty()) {
        slots[2] = {view::ICON_SPEAKER, [this]() { speak_current(); }};
    }
    return slots;
}

} // namespace screen

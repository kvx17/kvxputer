#include "dictionary_entry_screen.h"

#include "asset_manager.h"
#include "clipboard.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "sam_tts.h"
#include "theme.h"
#include "ui_const.h"

#include <cstdio>
#include <sstream>

namespace screen {
namespace {

constexpr int kScrollStep = 24;

const char* pos_word(tools::dictionary::Pos p) {
    switch (p) {
    case tools::dictionary::Pos::Noun: return "noun";
    case tools::dictionary::Pos::Verb: return "verb";
    case tools::dictionary::Pos::Adj: return "adj";
    case tools::dictionary::Pos::Adv: return "adv";
    }
    return "?";
}

lv_obj_t* make_chip(lv_obj_t* parent, const char* text, bool active, const view::KvxTokens& tok,
                    const lv_font_t* font) {
    auto* chip = lv_obj_create(parent);
    lv_obj_remove_style_all(chip);
    lv_obj_set_style_radius(chip, 3, 0);
    lv_obj_set_style_pad_hor(chip, 4, 0);
    lv_obj_set_style_pad_ver(chip, 1, 0);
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
        FILE* pipe = popen("aplay -q -t raw -f S16_LE -r 22050 -c 1 2>/dev/null", "w");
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
    switch (f) {
    case PosFilter::All: return "All";
    case PosFilter::Noun: return "Noun";
    case PosFilter::Verb: return "Verb";
    case PosFilter::Adj: return "Adj";
    case PosFilter::Adv: return "Adv";
    }
    return "All";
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
    if (!font14) font14 = &lv_font_montserrat_14;
    const lv_font_t* font12 = assets().load_standard_font(12);
    if (!font12) font12 = &lv_font_montserrat_12;
    const lv_font_t* font10 = assets().load_standard_font(10);
    if (!font10) font10 = &lv_font_montserrat_12;
    const lv_font_t* italic = assets().load_font("NotoSans-Italic.ttf", 11);
    if (!italic) italic = font10;

    headword_ = lv_label_create(content());
    lv_obj_set_style_text_font(headword_, font14, 0);
    lv_obj_set_style_text_color(headword_, tok.ink, 0);
    lv_obj_set_width(headword_, view::kScreenWidth - 8);
    lv_label_set_long_mode(headword_, LV_LABEL_LONG_DOT);
    lv_obj_align(headword_, LV_ALIGN_TOP_LEFT, 4, 0);

    pron_ = lv_label_create(content());
    lv_obj_set_style_text_font(pron_, italic, 0);
    lv_obj_set_style_text_color(pron_, tok.accent, 0);
    lv_obj_set_width(pron_, view::kScreenWidth - 8);
    lv_label_set_long_mode(pron_, LV_LABEL_LONG_DOT);
    lv_obj_align(pron_, LV_ALIGN_TOP_LEFT, 4, 16);

    chips_ = lv_obj_create(content());
    lv_obj_remove_style_all(chips_);
    lv_obj_set_size(chips_, view::kScreenWidth - 8, 16);
    lv_obj_set_flex_flow(chips_, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(chips_, 3, 0);
    lv_obj_set_flex_align(chips_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(chips_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(chips_, LV_ALIGN_TOP_LEFT, 4, 30);

    footer_ = lv_label_create(content());
    lv_obj_set_style_text_font(footer_, font10, 0);
    lv_obj_set_style_text_color(footer_, tok.ink_dim, 0);
    lv_obj_set_width(footer_, view::kScreenWidth - 8);
    lv_obj_align(footer_, LV_ALIGN_BOTTOM_LEFT, 4, -1);

    body_ = lv_obj_create(content());
    lv_obj_remove_style_all(body_);
    lv_obj_set_width(body_, view::kScreenWidth);
    lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(body_, 4, 0);
    lv_obj_set_style_pad_hor(body_, 4, 0);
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
    if (!font12) font12 = &lv_font_montserrat_12;
    const lv_font_t* font10 = assets().load_standard_font(10);
    if (!font10) font10 = &lv_font_montserrat_12;
    const lv_font_t* italic = assets().load_font("NotoSans-Italic.ttf", 11);
    if (!italic) italic = font10;

    if (headword_) lv_label_set_text(headword_, entry_.lemma.c_str());

    const bool have_pron = !entry_.pronunciation.empty();
    if (pron_) {
        if (have_pron) {
            lv_obj_clear_flag(pron_, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(pron_, entry_.pronunciation.c_str());
        } else {
            lv_obj_add_flag(pron_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    const int chips_y = have_pron ? 30 : 16;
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

    const int body_y = chips_y + 18;
    const int body_h = std::max(20, view::kContentHeight - body_y - 12);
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
            lv_label_set_text(note, "No entry found");
            lv_obj_set_style_text_font(note, font12, 0);
            lv_obj_set_style_text_color(note, tok.ink_dim, 0);
        }
        if (footer_) lv_label_set_text(footer_, "");
        return;
    }

    if (filtered_.empty()) {
        if (body_) {
            auto* note = lv_label_create(body_);
            lv_label_set_text(note, "No senses for this POS");
            lv_obj_set_style_text_font(note, font12, 0);
            lv_obj_set_style_text_color(note, tok.ink_dim, 0);
        }
        if (footer_) lv_label_set_text(footer_, "0 filtered");
        return;
    }

    for (int fi = 0; fi < static_cast<int>(filtered_.size()); ++fi) {
        const int sense_i = filtered_[static_cast<size_t>(fi)];
        const auto& sense = entry_.senses[static_cast<size_t>(sense_i)];

        auto* block = lv_obj_create(body_);
        lv_obj_remove_style_all(block);
        lv_obj_set_width(block, view::kScreenWidth - 8);
        lv_obj_set_flex_flow(block, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(block, 1, 0);
        lv_obj_set_style_pad_hor(block, 0, 0);
        lv_obj_clear_flag(block, LV_OBJ_FLAG_SCROLLABLE);

        auto* hdr = lv_label_create(block);
        char hdr_buf[48];
        std::snprintf(hdr_buf, sizeof(hdr_buf), "%d  %s", fi + 1, pos_word(sense.pos));
        lv_label_set_text(hdr, hdr_buf);
        lv_obj_set_style_text_font(hdr, font10, 0);
        lv_obj_set_style_text_color(hdr, tok.accent, 0);

        auto* def = lv_label_create(block);
        lv_label_set_text(def, sense.definition.c_str());
        lv_obj_set_width(def, view::kScreenWidth - 16);
        lv_obj_set_style_text_font(def, font12, 0);
        lv_obj_set_style_text_color(def, tok.ink, 0);
        lv_label_set_long_mode(def, LV_LABEL_LONG_WRAP);

        if (!sense.example.empty()) {
            auto* ex = lv_label_create(block);
            const std::string line = std::string("a. ") + sense.example;
            lv_label_set_text(ex, line.c_str());
            lv_obj_set_width(ex, view::kScreenWidth - 16);
            lv_obj_set_style_text_font(ex, font10, 0);
            lv_obj_set_style_text_color(ex, tok.ink_dim, 0);
            lv_label_set_long_mode(ex, LV_LABEL_LONG_WRAP);
        }

        auto add_word_row = [&](const char* prefix, const std::vector<std::string>& words) {
            if (words.empty()) return;
            std::string line = prefix;
            line += ' ';
            for (size_t wi = 0; wi < words.size(); ++wi) {
                if (wi) line += ", ";
                line += words[wi];
            }
            auto* lab = lv_label_create(block);
            lv_label_set_text(lab, line.c_str());
            lv_obj_set_width(lab, view::kScreenWidth - 16);
            lv_obj_set_style_text_font(lab, font10, 0);
            lv_obj_set_style_text_color(lab, tok.ink_dim, 0);
            lv_label_set_long_mode(lab, LV_LABEL_LONG_WRAP);
        };

        add_word_row("Syn", sense.synonyms);
        add_word_row("Ant", sense.antonyms);
    }

    if (footer_) {
        char buf[48];
        if (pos_filter_ == PosFilter::All) {
            std::snprintf(buf, sizeof(buf), "%d senses", static_cast<int>(filtered_.size()));
        } else {
            std::snprintf(buf, sizeof(buf), "%d filtered", static_cast<int>(filtered_.size()));
        }
        lv_label_set_text(footer_, buf);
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
    if (!sense.example.empty()) ss << "\na. " << sense.example;
    tools::clipboard_set(ss.str());
    show_toast("Copied");
}

void DictionaryEntryScreen::speak_current() {
    if (!entry_.sam_phonemes.empty()) {
        queue_speak(entry_.sam_phonemes, true);
    } else {
        queue_speak(entry_.lemma, false);
    }
    show_toast("Speaking…");
}

void DictionaryEntryScreen::show_credit() {
    const std::string path = tools::dictionary::license_path_hint();
    std::string body = "Princeton WordNet 3.0\n\nLicense:\n";
    body += path;
    body += "\n\nPronunciations from the CMU Pronouncing Dictionary when available.";
    credit_.show("WordNet", body);
}

void DictionaryEntryScreen::open_menu() {
    const bool bookmarked = tools::dictionary::is_bookmarked(entry_.lemma);
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({"Copy definition", view::ICON_INFO, [this]() { copy_definition(); }});
    acts.push_back({bookmarked ? "Remove bookmark" : "Bookmark", view::ICON_MENU_DICT,
                    [this, bookmarked]() {
                        if (bookmarked) tools::dictionary::remove_bookmark(entry_.lemma);
                        else tools::dictionary::add_bookmark(entry_.lemma);
                        show_toast(bookmarked ? "Bookmark removed" : "Bookmarked");
                    }});
    acts.push_back({"Speak", view::ICON_SPEAKER, [this]() { speak_current(); }});
    // Up to 8 related lemmas so Enter-nav still works without sense-block selection.
    int added = 0;
    for (const auto& link : word_links_) {
        if (added >= 8) break;
        const std::string lemma = link.lemma;
        acts.push_back({std::string("→ ") + lemma, view::ICON_MENU_DICT,
                        [this, lemma]() { load_lemma(lemma, true); }});
        ++added;
    }
    acts.push_back({"WordNet credit", view::ICON_INFO, [this]() { show_credit(); }});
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
    if (key == LV_KEY_UP) {
        scroll_body(kScrollStep);
        return true;
    }
    if (key == LV_KEY_DOWN) {
        scroll_body(-kScrollStep);
        return true;
    }
    if (key == LV_KEY_LEFT) {
        move_pos_filter(-1);
        return true;
    }
    if (key == LV_KEY_RIGHT) {
        move_pos_filter(1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n') {
        speak_current();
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
    return {{
        {view::ICON_ARROW_BACK, [this]() { view_model().go_back(); }},
        {view::ICON_CARET_UP, [this]() { scroll_body(kScrollStep); }},
        {view::ICON_SPEAKER, [this]() { speak_current(); }},
        {view::ICON_CARET_DOWN, [this]() { scroll_body(-kScrollStep); }},
        {view::ICON_HOUSE, [this]() { view_model().go_home(); }},
    }};
}

} // namespace screen

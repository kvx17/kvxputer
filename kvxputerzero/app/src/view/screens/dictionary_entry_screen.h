#pragma once

#include "calc_help_modal.h"
#include "dictionary.h"
#include "kvx_screen.h"

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace screen {

class DictionaryEntryScreen final : public KvxScreen {
public:
    DictionaryEntryScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~DictionaryEntryScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    const char* typing_hint() const override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class PosFilter { All = 0, Noun, Verb, Adj, Adv };

    // Flat list of synonym/antonym lemmas for Left/Right + Enter (no sense-block selection).
    struct WordLink {
        std::string lemma;
        int sense_ord{0}; // 1-based among filtered senses (for footer)
    };

    void load_lemma(const std::string& lemma, bool push_current);
    void rebuild_filters();
    void rebuild_ui();
    void scroll_body(int dy);
    void move_pos_filter(int delta);
    void pop_nav();
    void open_menu();
    void copy_definition();
    void speak_current();
    void show_credit();
    const char* filter_label(PosFilter f) const;
    char filter_pos_char(PosFilter f) const;

    void speaker_main();
    void queue_speak(std::string text, bool phonetic);

    tools::dictionary::Entry entry_;
    std::vector<std::string> nav_stack_;
    std::vector<int> filtered_; // indices into entry_.senses
    std::vector<WordLink> word_links_;
    PosFilter pos_filter_{PosFilter::All};

    lv_obj_t* headword_{nullptr};
    lv_obj_t* pron_{nullptr};
    lv_obj_t* chips_{nullptr};
    lv_obj_t* body_{nullptr};
    lv_obj_t* footer_{nullptr};
    view::widgets::CalcHelpModal credit_;

    std::mutex speak_mu_;
    std::condition_variable speak_cv_;
    std::thread speak_thread_;
    std::string speak_text_;
    bool speak_phonetic_{false};
    bool speak_pending_{false};
    bool speak_stop_{false};
    std::size_t speak_gen_{0};
};

} // namespace screen

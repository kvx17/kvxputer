#pragma once

#include "dictionary.h"
#include "dictionary_packs.h"
#include "dictionary_word_lists.h"
#include "kvx_screen.h"

#include <string>
#include <vector>

namespace screen {

class DictionaryFlashcardsScreen final : public KvxScreen {
public:
    DictionaryFlashcardsScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~DictionaryFlashcardsScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    const char* typing_hint() const override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class Mode {
        ModeSelect,   // Definition / Word / Practice list / Manage lists
        LangPick,     // 1 or 2 languages (+ download)
        ListPick,     // practice which list
        ListsManage,  // browse/create/delete lists
        ListDetail,   // words in a list + add
        Setup,
        Review,
        Done,
        NameList,     // type new list name
    };
    enum class StudyKind { Definition, Word };

    enum class PickKind { Header, Installed, Available, Action, ListRow, WordRow };

    struct PickRow {
        PickKind kind{PickKind::Header};
        std::string label;
        std::string id; // pack id or list id or lemma
        tools::dictionary_packs::InstalledPack installed;
        tools::dictionary_packs::PackInfo available;
    };

    void rebuild_mode_select();
    void rebuild_lang_pick();
    void rebuild_list_pick();
    void rebuild_lists_manage();
    void rebuild_list_detail();
    void rebuild_name_list();
    void rebuild_setup();
    void rebuild_review();

    void move_sel(int delta);
    void activate();
    bool begin_from_lang_pick(bool start_now); // validate langs; optionally start deck
    void start_review();
    void flip_card();
    void scroll_review(int dy);
    void advance_card();          // next word (no list change)
    void hide_card();             // Don't show again
    void mark_learned();          // Learned list + don't show again
    void finish_deck_if_done();
    void open_review_menu();
    void open_add_to_list_menu();
    void load_progress();
    void save_progress();
    void refresh_stats();
    bool font_can_draw(const std::string& text);
    void refresh_lang_data();
    void start_download_selected();
    void poll_download();
    static void tick_cb(lv_timer_t* timer);

    std::string pack_code(const std::string& id) const;
    void skip_headers(int delta);

    Mode mode_{Mode::ModeSelect};
    StudyKind study_{StudyKind::Definition};
    lv_obj_t* body_{nullptr};
    lv_obj_t* stats_{nullptr};
    lv_timer_t* tick_{nullptr};
    tools::dictionary_packs::DownloadState dl_;

    std::vector<PickRow> rows_;
    int sel_{0};

    std::string lang_a_; // definition lang, or word prompt pack
    std::string lang_b_; // word answer pack
    std::string practice_list_id_;
    std::string detail_list_id_;
    std::string name_buf_;
    std::string pending_add_lang_;
    std::string pending_add_lemma_;
    bool naming_new_list_{false};
    bool adding_word_to_list_{false};
    bool return_to_review_{false};

    int setup_sel_{0};
    int word_cap_{1000};
    int direction_{0}; // Word mode: 0 A→B, 1 B→A (A=prompt pack)
    int pos_filter_{0};
    int daily_new_{10};

    struct Card {
        std::string lemma;
        std::string lang;
        std::string front;
        std::string front_pron;
        std::string back;     // answer word (Word) or definition (Definition)
        std::string back_def; // dictionary definition in answer language (Word mode)
        std::string example;
        int box{1};
        int due_day{0};
        bool from_hand{false};
        bool is_new{false};
    };
    std::vector<Card> queue_;
    size_t qi_{0};
    bool showing_back_{false};
    int due_count_{0};
    int learned_count_{0};
    int streak_{0};
    std::string pack_lang_;
    std::string pack_tier_;
};

} // namespace screen

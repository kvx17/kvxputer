#pragma once

#include "action_bar.h"
#include "kvx_screen.h"
#include "pda_lib.h"

#include <array>
#include <string>
#include <vector>

namespace screen {

class PdaListScreen final : public KvxScreen {
public:
    PdaListScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    const char* typing_hint() const override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class PassPrompt : uint8_t { None, New1, New2 };

    void reload();
    void refresh();
    void move_selection(int delta);
    void activate();
    void create_new();
    void open_item_actions();
    void leave_vault(bool home);
    void maybe_offer_import();
    void open_vault_menu();
    void begin_change_pass();
    void cancel_change_pass();
    void finish_change_pass();
    void ensure_pass_modal();
    void show_pass_modal();
    void hide_pass_modal();
    void update_pass_modal_copy();

    std::vector<std::string> labels_;
    bool empty_{false}; // the only row says that the list is empty
    std::vector<tools::pda::NoteRef> notes_;
    std::vector<std::string> memos_;
    std::vector<tools::pda::Task> tasks_;
    std::vector<tools::pda::Contact> contacts_;
    std::vector<tools::pda::Alarm> alarms_;
    std::string filter_;
    bool import_prompted_{false};
    PassPrompt pass_prompt_{PassPrompt::None};
    std::string pending_pass_;

    lv_obj_t* pass_overlay_{nullptr};
    lv_obj_t* pass_title_{nullptr};
    lv_obj_t* pass_note_{nullptr};
    lv_obj_t* pass_ta_{nullptr};

    std::string subtitle(size_t i);
    lv_obj_t* list_{nullptr};
    lv_obj_t* empty_card_{nullptr}; // large: centred "nothing here yet" message
    std::vector<lv_obj_t*> rows_;
    int selected_ = 0;
};

} // namespace screen

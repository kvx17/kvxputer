#pragma once

#include "action_bar.h"
#include "kvx_screen.h"

#include <array>
#include <string>

namespace screen {

class PdaHubScreen final : public KvxScreen {
public:
    PdaHubScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    const char* typing_hint() const override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class VaultPrompt : uint8_t { None, Unlock, Create1, Create2 };

    void refresh();
    void move(int drow, int dcol);
    void activate();
    void open_bound(int key1to8);
    void open_vault_menu();
    void begin_vault_prompt();
    void cancel_vault_prompt();
    void finish_vault_prompt();
    void ensure_vault_modal();
    void show_vault_modal();
    void hide_vault_modal();
    void update_vault_modal_copy();

    lv_obj_t* tiles_[8]{};
    lv_obj_t* tile_icons_[8]{};
    lv_obj_t* tile_labels_[8]{};
    lv_obj_t* tile_digits_[8]{};
    lv_obj_t* footer_{nullptr};

    lv_obj_t* vault_overlay_{nullptr};
    lv_obj_t* vault_title_{nullptr};
    lv_obj_t* vault_note_{nullptr};
    lv_obj_t* unlock_ta_{nullptr};
    VaultPrompt vault_prompt_{VaultPrompt::None};
    std::string pending_pass_;
    int selected_ = 0;
};

} // namespace screen

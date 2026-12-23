#pragma once

#include "ai_code.h"
#include "kvx_screen.h"

#include <string>
#include <vector>

namespace screen {

class AiCodeScreen final : public KvxScreen {
public:
    AiCodeScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~AiCodeScreen() override = default;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    void on_shown() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;
    const char* typing_hint() const override;

private:
    void rebuild_list();
    void move_selection(int delta);
    void open_selected();
    void start_new_name();
    void commit_new();
    void confirm_delete();

    lv_obj_t* list_{nullptr};
    lv_obj_t* status_{nullptr};
    lv_obj_t* name_input_{nullptr};
    std::vector<lv_obj_t*> rows_;
    std::vector<std::string> projects_;
    int selected_{0};
    bool naming_{false};
};

} // namespace screen
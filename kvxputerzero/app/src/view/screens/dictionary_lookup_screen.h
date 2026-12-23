#pragma once

#include "kvx_screen.h"

#include <string>
#include <vector>

namespace screen {

class DictionaryLookupScreen final : public KvxScreen {
public:
    DictionaryLookupScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    const char* typing_hint() const override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class Mode { Recent, Prefix, Suggest, EmptyBlob, Note };

    void rebuild();
    void move_selection(int delta);
    void activate();
    void open_row_menu();
    void speak_lemma(const std::string& lemma);
    int visible_rows() const;

    lv_obj_t* input_{nullptr};
    lv_obj_t* list_{nullptr};
    lv_obj_t* heading_{nullptr};
    std::string query_;
    std::vector<std::string> shown_;
    Mode mode_{Mode::Recent};
    int selected_ = 0;
    int visible_ = 5;
};

} // namespace screen

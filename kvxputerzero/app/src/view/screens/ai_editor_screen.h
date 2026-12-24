#pragma once

#include "kvx_screen.h"

#include <string>

namespace screen {

class AiCodeEditorScreen final : public KvxScreen {
public:
    AiCodeEditorScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~AiCodeEditorScreen() override = default;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    void on_shown() override;
    bool handle_key(uint32_t key) override;
    const char* typing_hint() const override;

private:
    void save();
    void discard_confirm();
    void save_run_confirm();

    lv_obj_t* input_ta_{nullptr};
    std::string rel_;
    std::string loaded_;
    bool dirty_{false};
};

} // namespace screen
#pragma once

#include "action_bar.h"
#include "kvx_screen.h"

#include <array>
#include <string>

namespace screen {

// Small multiline editor for a text file under a filesystem root. Size-capped so
// a huge file is never loaded whole. Save writes via a temp file in the same
// directory, then renames only if the destination still passes the root checks.
class FileTextScreen final : public KvxScreen {
public:
    static constexpr size_t kMaxBytes = 32 * 1024;

    FileTextScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, std::string root,
                   std::string rel, std::string initial_text);

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    const char* typing_hint() const override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    bool save();
    bool save_to_rel(const std::string& rel, const std::string& body);
    void open_file_menu();
    void begin_save_as();
    void finish_save_as();
    void cancel_save_as();
    void request_leave(bool home);
    bool is_dirty() const;
    std::string current_text() const;
    void refresh_header();

    std::string root_;
    std::string rel_;
    std::string saved_text_;
    lv_obj_t* header_bar_{nullptr};
    lv_obj_t* input_ta_{nullptr};
    lv_obj_t* save_as_ta_{nullptr};
    bool save_as_mode_{false};
};

} // namespace screen

#pragma once

#include "camera_settings.h"
#include "kvx_screen.h"

#include <string>
#include <vector>

namespace screen {

// Camera options: photo/video resolution caps, JPEG quality, save folders and a
// self-timer. Reached from the Camera screen's gear slot / 'S'. Persists to the
// shared camera config (camera.cfg); the Camera screen reloads it when rebuilt on
// return. Folder rows open an inline path editor.
class CameraSettingsScreen final : public KvxScreen {
public:
    CameraSettingsScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~CameraSettingsScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;
    const char* typing_hint() const override;

private:
    enum Row {
        RPhotoSize = 0,
        RPhotoQuality,
        RPhotoDir,
        RVideoSize,
        RVideoQuality,
        RVideoDir,
        RTimer,
        RSounds,
        RMultiExposure,
        RMeStrength,
        RMeGrain,
        RMeFade,
        RReset,
        RowCount,
    };

    void rebuild();
    void move_sel(int delta);
    void adjust(int delta);     // cycle the selected preset value
    void activate();            // Enter on the selected row
    void begin_edit(int target);
    void commit_edit();
    void cancel_edit();

    platform::CameraConfig cfg_;
    int sel_{0};
    bool editing_{false};
    int edit_target_{-1};       // RPhotoDir or RVideoDir

    lv_obj_t* list_{nullptr};
    lv_obj_t* input_{nullptr};
    lv_obj_t* hint_{nullptr};
    std::vector<lv_obj_t*> rows_;

    const lv_font_t* font_{nullptr};
    const lv_font_t* icon_font_{nullptr};
};

} // namespace screen

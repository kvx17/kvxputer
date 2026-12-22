#pragma once

#include "cvss_score.h"
#include "kvx_screen.h"

#include <array>
#include <string>
#include <vector>

namespace screen {

// Interactive CVSS v3.1 base-score calculator. Pick each of the 8 metrics (up/down to
// move, left/right or Enter to cycle its value); the score, severity and vector update
// live. Can start seeded from an existing vector string.
class CvssCalcScreen final : public KvxScreen {
public:
    CvssCalcScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets,
                   const std::string& seed_vector = {});

protected:
    void build() override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    void cycle(int dir);  // change current metric's option
    void refresh();

    std::string sel_;  // one option id per metric, in metrics31() order
    int cur_{0};       // selected metric index 0..7
    const lv_font_t* font_{nullptr};
    const lv_font_t* small_{nullptr};
    lv_obj_t* score_{nullptr};
    lv_obj_t* severity_{nullptr};
    lv_obj_t* vector_{nullptr};
    std::vector<lv_obj_t*> rows_;  // one label per metric
};

} // namespace screen

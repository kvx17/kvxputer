#pragma once

#include "kvx_screen.h"
#include "matrix_rain.h"
#include "matrix_rain_hd.h"

namespace screen {

class MatrixScreen final : public KvxScreen {
public:
    MatrixScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~MatrixScreen() override;

protected:
    void build() override;
    bool handle_key(uint32_t key) override;

private:
    static void on_tick(lv_timer_t* timer);
    void finish();

#if KVX_UI_LARGE
    view::MatrixRainHd rain_;
#else
    view::MatrixRain rain_;
#endif
    lv_timer_t* tick_ = nullptr;
    bool finished_ = false;
};

} // namespace screen

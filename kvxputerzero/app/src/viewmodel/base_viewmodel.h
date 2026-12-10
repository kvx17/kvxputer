#pragma once

#include "base_model.h"
#include "home_layout.h"
#include "subjects.h"

#include "lvgl.h"

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace viewmodel {

class BaseViewModel {
public:
    BaseViewModel();
    ~BaseViewModel();

    BaseViewModel(const BaseViewModel&) = delete;
    BaseViewModel& operator=(const BaseViewModel&) = delete;

    lv_subject_t* title_subject();
    lv_subject_t* dark_mode_subject();
    lv_subject_t* current_page_subject();
    lv_subject_t* channel_index_subject();
    lv_subject_t* menu_index_subject();
    lv_subject_t* pri_color_subject();
    lv_subject_t* sec_color_subject();
    lv_subject_t* bg_color_subject();
    lv_subject_t* quit_requested_subject();

    lv_subject_t* greeting_subject();
    lv_subject_t* counter_subject();
    lv_subject_t* bold_text_subject();
    lv_subject_t* info_visible_subject();

    bool is_dark_mode() const;
    void set_dark_mode(bool enabled);
    void toggle_dark_mode();

    model::AppPage current_page() const;
    void show_page(model::AppPage page);
    void go_home();
    void go_back();

    int channel_index() const;
    void set_channel_index(int index);
    void move_channel(int delta);
    void open_selected_channel();

    void open_tool_menu();
    void open_tool(model::ToolId id, std::string param = {});
    void open_discovery();
    void open_search();
    void open_shortcut_menu();
    void open_shortcut_list();
    void begin_shortcut_bind(bool hold, std::string launch_id = {});
    void choose_shortcut_target(std::string id);

    // Home grid layout (Favorites/layout.json).
    model::HomeLayout& home_layout();
    const model::HomeLayout& home_layout() const;
    void reload_home_layout_if_changed();
    void commit_home_layout();
    void reset_home_layout();
    void open_home_layout();
    void open_home_layout_table();

    int home_page() const { return home_page_; }
    int home_slot() const { return home_slot_; }
    void set_home_cursor(int page, int slot);
    void ensure_home_cursor_valid();
    bool home_on_favorites_page() const;
    // Launch id for the tile under the home cursor, or empty.
    std::string home_selected_launch_id() const;
    // Catalog channel index for the home cursor when on a channel tile, else -1.
    int home_selected_catalog_index() const;

    bool home_rearrange() const { return home_rearrange_; }
    void begin_home_rearrange(bool pickup_selected = false);
    void cancel_home_rearrange();
    bool confirm_home_rearrange();
    model::HomeLayout& home_draft();
    const model::HomeLayout& home_draft() const;

    // ChannelGridScreen registers so Esc+1+Tab+Bksp can enter rearrange while home is shown.
    using HomeRearrangeListener = std::function<void(bool pickup_selected)>;
    void set_home_rearrange_listener(HomeRearrangeListener fn) { home_rearrange_listener_ = std::move(fn); }
    void request_home_rearrange(bool pickup_selected = false);

    // True while the home Tab panel or a home context menu is open — Esc/Tab must
    // reach the screen instead of starting quit/lock holds.
    using HomeOverlayCheck = std::function<bool()>;
    void set_home_overlay_check(HomeOverlayCheck fn) { home_overlay_check_ = std::move(fn); }
    bool home_overlay_active() const { return home_overlay_check_ && home_overlay_check_(); }
    bool commit_shortcut(uint32_t key);
    void remove_shortcut(uint32_t key, bool hold);
    void clear_shortcuts();
    bool launch_target_id(const std::string& id);
    void remember_search(const std::string& id);
    model::ToolId active_tool_id() const;
    const std::string& tool_param() const;
    const std::string& discovery_filter() const;
    void set_discovery_filter(std::string value);

    int menu_index() const;
    void set_menu_index(int index);
    void move_menu(int delta);
    // Session cursor for a menu list. 0 when that menu has not been opened.
    int menu_cursor(const std::string& key) const;
    void set_menu_cursor(const std::string& key, int index);

    void open_codec_menu();
    void open_codec_op(int op);
    void open_eng_calc_menu();
    void open_eng_calc_group(int group);
    void open_eng_calc_op(int op);
    // Opens an op with no Calculators group (Tools / shortcuts). Esc → Tools.
    void open_standalone_eng_calc(int op);
    void open_life_counter(int game);
    void open_timer();
    // Opens the shared chronometer. `return_to` is where Esc goes (ClockSubMenu or Timer).
    void open_chronometer(model::AppPage return_to = model::AppPage::ClockSubMenu);
    void open_clock_world();
    void open_matrix();
    void open_flashlight();
    void open_keys();
    void open_counter();
    void open_guitar_chords();
    void open_audio_bypass();
    void open_metronome();
    void open_audio();
    void open_qr_scan();
    void open_level();
    void open_weather();
    void open_weather_settings();
    void open_motion();
    void open_system_info();
    void open_config_menu();
    void open_color_picker(model::ColorTarget target);
    void open_color_hex();
    void open_about();
    void reset_colors();

    void open_passgen();
    void open_totp_menu();
    void open_totp_show();
    void open_totp_add();
    void open_totp_help();
    void open_combo_menu();
    void open_combo_work();
    void open_combo_help();
    void open_qr_menu();
    void open_qr_custom();
    void open_qr_save();
    void open_qr_pix();
    void open_qr_remove();
    void open_qr_view();
    void open_qr_useful_links();
    void open_barcode_menu();
    void open_barcode_work(int type);
    void open_barcode_view();
    void set_qr_view_data(std::vector<uint8_t> modules, int size, std::string payload);
    void set_barcode_view_data(std::string bits, std::string label, std::string payload);

    void open_pda_hub();
    void open_pda_channel(int channel);
    void open_pda_list(model::PdaKind kind);
    void open_pda_edit(model::PdaEditMode mode, bool multiline = false);
    void open_pda_view();
    void open_pda_calendar();
    void open_pda_day();
    void open_pda_world_clock();
    void open_pda_rebind();
    void open_pda_stock_calc();
    void open_calculator();
    void open_dictionary();
    void open_dictionary_lookup();
    void open_dictionary_entry(const std::string& word);
    void open_dictionary_languages();
    void open_dictionary_manage();
    void open_dictionary_flashcards();
    void open_brightness();
    void open_dim_time();
    void open_sound_menu();
    void open_power_menu();
    void persist_pda_config();

    model::ColorTarget color_target() const;
    uint32_t pri_color() const;
    uint32_t sec_color() const;
    uint32_t bg_color() const;
    void set_pri_color(uint32_t rgb);
    void set_sec_color(uint32_t rgb);
    void set_bg_color(uint32_t rgb);
    void persist_theme();

    int codec_op() const;
    int eng_calc_op() const;
    int eng_calc_group() const;
    int timer_seconds() const;
    void set_timer_seconds(int seconds);

    const std::string& work_input() const;
    void set_work_input(std::string value);
    const std::string& work_output() const;
    void set_work_output(std::string value);

    int barcode_type() const;
    model::GlyphKind glyph_kind() const;
    const std::string& glyph_payload() const;
    const std::string& glyph_bits() const;
    const std::string& glyph_label() const;
    bool glyph_invert() const;
    void set_glyph_invert(bool invert);
    const std::vector<uint8_t>& qr_modules() const;
    int qr_size() const;
    int totp_index() const;
    void set_totp_index(int index);

    const model::ChannelDesc& current_channel() const;
    model::BaseModel& model();

    void request_quit();

    void show_apple_page();
    void show_butter_page();
    void toggle_page();
    void increment_counter();
    void decrement_counter();
    void toggle_bold_text();
    void toggle_info();

private:
    void publish_all();

    model::BaseModel model_;
    model::HomeLayout home_layout_;
    model::HomeLayout home_draft_;
    model::HomeLayout home_rearrange_snapshot_;
    bool home_rearrange_ = false;
    bool home_boot_applied_ = false;
    int home_page_ = 0;
    int home_slot_ = 0;
    HomeRearrangeListener home_rearrange_listener_;
    HomeOverlayCheck home_overlay_check_;
    reactive::StringSubject<32> title_subject_;
    reactive::StringSubject<32> greeting_subject_;
    reactive::BoolSubject dark_mode_subject_;
    reactive::IntSubject current_page_subject_;
    reactive::IntSubject channel_index_subject_;
    reactive::IntSubject menu_index_subject_;
    std::unordered_map<std::string, int> menu_cursors_;
    model::AppPage chrono_return_{model::AppPage::ClockSubMenu};
    reactive::IntSubject pri_color_subject_;
    reactive::IntSubject sec_color_subject_;
    reactive::IntSubject bg_color_subject_;
    reactive::IntSubject counter_subject_;
    reactive::BoolSubject bold_text_subject_;
    reactive::BoolSubject info_visible_subject_;
    reactive::BoolSubject quit_requested_subject_;
};

} // namespace viewmodel

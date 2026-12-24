#include "screen_manager.h"

#include "barcode_lib.h"
#include "backlight.h"
#include "calculator_screen.h"
#include "dictionary_entry_screen.h"
#include "dictionary_flashcards_screen.h"
#include "dictionary_languages_screen.h"
#include "dictionary_lookup_screen.h"
#include "dictionary_manage_screen.h"
#include "camera_screen.h"
#include "camera_settings_screen.h"
#include "channel_grid_screen.h"
#include "channel_registry.h"
#include "device_traits.h"
#include "home_layout_screen.h"
#include "home_layout_table_screen.h"
#include "clock_face_screen.h"
#include "clock_world_screen.h"
#include "gallery_screen.h"
#include "codec_lib.h"
#include "about_screen.h"
#include "combo_lib.h"
#include "doc_screen.h"
#include "eng_calc_lib.h"
#include "eng_calc_screen.h"
#include "life_counter_screen.h"
#include "glyph_screen.h"
#include "kvx_style.h"
#include "launch_catalog.h"
#include "menu_icons.h"
#include "linux_input.h"
#include "search_screen.h"
#include "shortcut_capture_screen.h"
#include "shortcut_pick_screen.h"
#include "matrix_screen.h"
#include "flashlight_screen.h"
#include "keys_screen.h"
#include "audio_bypass_screen.h"
#include "ai_catalog.h"
#include "ai_chat_screen.h"
#include "ai_code_screen.h"
#include "ai_editor_screen.h"
#include "ai_models_screen.h"
#include "ai_project_screen.h"
#include "ai_run_screen.h"
#include "ai_vision_screen.h"
#include "elevate.h"
#include "prompt_screen.h"
#include "counter_screen.h"
#include "guitar_chords_screen.h"
#include "metronome_screen.h"
#include "audio_screen.h"
#include "qr_scan_screen.h"
#include "level_screen.h"
#include "weather_screen.h"
#include "weather_settings_screen.h"
#include "motion_screen.h"
#include "system_screen.h"
#include "options_list_screen.h"
#include "passgen_screen.h"
#include "pda_calendar_screen.h"
#include "pda_edit_screen.h"
#include "pda_hub_screen.h"
#include "pda_lib.h"
#include "pda_list_screen.h"
#include "pda_view_screen.h"
#include "pda_world_clock_screen.h"
#include "power_ctrl.h"
#include "preset_links.h"
#include "qr_lib.h"
#include "chronometer_screen.h"
#include "timer_screen.h"
#include "tool_screens.h"
#include "totp_lib.h"
#include "totp_show_screen.h"
#include "ui_const.h"
#include "work_screen.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <cctype>
#include <sstream>
#include <vector>

namespace app {
namespace {

// -1 idle, 0 disable power mode, 1 enable. Consumed by AppPage::AiPowerAuth.
int g_ai_power_pending = -1;

void flush_requested_page_async(void* user_data) {
    auto* manager = static_cast<ScreenManager*>(user_data);
    if (manager) manager->flush_requested_page();
}

void current_page_observer(lv_observer_t* observer, lv_subject_t* subject) {
    auto* manager = static_cast<ScreenManager*>(lv_observer_get_target(observer));
    if (!manager) return;
    manager->request_page(static_cast<model::AppPage>(lv_subject_get_int(subject)));
}

std::string trim_copy(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && s[i] == ' ') ++i;
    return s.substr(i);
}

bool split_two(const std::string& in, std::string& a, std::string& b) {
    const auto sp = in.find(' ');
    if (sp == std::string::npos) return false;
    a = trim_copy(in.substr(0, sp));
    b = trim_copy(in.substr(sp + 1));
    return !a.empty() && !b.empty();
}

bool open_qr(viewmodel::BaseViewModel& vm, const std::string& payload, std::string& error) {
    tools::qr::Matrix matrix;
    if (!tools::qr::encode_text(payload, matrix, error)) return false;
    vm.set_qr_view_data(std::move(matrix.modules), matrix.size, payload);
    vm.open_qr_view();
    return true;
}

bool open_barcode(viewmodel::BaseViewModel& vm, std::string& error) {
    using tools::barcode::BarcodeType;
    const auto type = static_cast<BarcodeType>(vm.barcode_type());
    std::string bits;
    std::string label;
    if (!tools::barcode::encode(type, vm.work_input(), bits, label, error)) return false;
    vm.set_barcode_view_data(std::move(bits), std::move(label), vm.work_input());
    vm.open_barcode_view();
    return true;
}

bool parse_hex_color(std::string in, uint32_t& out) {
    in = trim_copy(std::move(in));
    if (!in.empty() && in[0] == '#') in.erase(0, 1);
    if (in.size() == 8 && (in[0] == '0') && (in[1] == 'x' || in[1] == 'X')) in = in.substr(2);
    if (in.size() != 6) return false;
    for (char c : in) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    }
    try {
        out = static_cast<uint32_t>(std::stoul(in, nullptr, 16)) & 0xFFFFFFu;
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace

ScreenManager::ScreenManager(viewmodel::BaseViewModel& view_model, AssetManager& assets)
    : view_model_(view_model), assets_(assets) {}

ScreenManager::~ScreenManager() {
    lv_async_call_cancel(flush_requested_page_async, this);
    if (page_observer_) {
        lv_observer_remove(page_observer_);
        page_observer_ = nullptr;
    }
    // Drop the active screen before other members die so AI workers join after
    // llama_server_shutdown() has already unblocked them.
    current_screen_.reset();
}

void ScreenManager::start() {
    if (page_observer_) return;
    page_observer_ = lv_subject_add_observer_with_target(view_model_.current_page_subject(),
                                                         current_page_observer, this, nullptr);
    // Load before the main loop. The boot splash removes the active screen, and the
    // first input tick would otherwise touch a null screen and halt on the LVGL assert.
    request_page(view_model_.current_page());
    flush_requested_page();
}

void ScreenManager::request_page(model::AppPage page) {
    if (page_switch_scheduled_ && page != requested_page_) {
        // e.g. theme bounce ConfigMenu → home coalesces to home; still rebuild.
        force_reload_ = true;
    }
    requested_page_ = page;
    if (page_switch_scheduled_) return;
    page_switch_scheduled_ = lv_async_call(flush_requested_page_async, this) == LV_RESULT_OK;
}

void ScreenManager::reload_current() {
    if (!has_loaded_page_) return;
    force_reload_ = true;
    requested_page_ = loaded_page_;
    if (page_switch_scheduled_) return;
    page_switch_scheduled_ = lv_async_call(flush_requested_page_async, this) == LV_RESULT_OK;
}

void ScreenManager::flush_requested_page() {
    page_switch_scheduled_ = false;
    if (has_loaded_page_ && requested_page_ == loaded_page_ && !force_reload_) return;
    force_reload_ = false;
    load_screen(make_screen(requested_page_));
    loaded_page_ = requested_page_;
    has_loaded_page_ = true;
}

lv_obj_t* ScreenManager::current_screen() const {
    return current_screen_ ? current_screen_->root() : nullptr;
}

void ScreenManager::load_screen(std::unique_ptr<screen::KvxScreen> next_screen) {
    if (!next_screen || !next_screen->root()) return;
    // The select that opened this page is often still down. Drop its release so it
    // cannot click whatever landed under the pointer or the keypad focus.
    for (lv_indev_t* indev = lv_indev_get_next(nullptr); indev; indev = lv_indev_get_next(indev)) {
        lv_indev_wait_release(indev);
    }
    lv_screen_load(next_screen->root());
    // Assign first so the previous screen's destructor runs (closes listeners) before
    // the new screen starts workers in on_shown().
    current_screen_ = std::move(next_screen);
    platform::set_text_entry(current_screen_->accepts_text());
    current_screen_->on_shown();
}

std::unique_ptr<screen::KvxScreen> ScreenManager::make_screen(model::AppPage page) {
    using screen::MenuEntry;
    using screen::OptionsListScreen;

    switch (page) {
    case model::AppPage::ChannelGrid:
        return std::make_unique<screen::ChannelGridScreen>(view_model_, assets_);

    case model::AppPage::ChannelMenu: {
        std::vector<MenuEntry> entries;
        auto add = [&](MenuEntry e) { entries.push_back(std::move(e)); };
        add({tr("Calculator"), [this]() { view_model_.open_calculator(); }, view::ICON_PDA_CALC, 0,
             "tool:calculator"});
        add({tr("Calculators"), [this]() { view_model_.open_eng_calc_menu(); }, view::ICON_PDA_CALC, 0, "page:engcalc"});
        add({tr("Dictionary"), [this]() { view_model_.open_dictionary(); }, view::ICON_MENU_DICT, 0,
             "tool:dictionary"});
        add({tr("Vendor MAC Search"),
             [this]() {
                 view_model_.open_standalone_eng_calc(static_cast<int>(tools::engcalc::Op::Oui));
             },
             view::ICON_CH_ETH, 0, "page:mac_vendor"});
        add({tr("Elements"), [this]() { view_model_.open_tool(model::ToolId::Elements); }, view::ICON_CH_TOOLS, 0,
             "tool:elements"});
        add({tr("Pocket CVSS"), [this]() { view_model_.open_tool(model::ToolId::PocketCvss); }, view::ICON_CH_TOOLS,
             0, "tool:cvss"});
        add({tr("Codec / Hash"), [this]() { view_model_.open_codec_menu(); }, view::ICON_MENU_CODEC, 0, "page:codec"});
        add({tr("Passgen"), [this]() { view_model_.open_passgen(); }, view::ICON_MENU_PASSGEN, 0, "page:passgen"});
        add({tr("TOTP"), [this]() { view_model_.open_totp_menu(); }, view::ICON_MENU_TOTP, 0, "page:totp"});
        add({tr("Combo"), [this]() { view_model_.open_combo_menu(); }, view::ICON_MENU_COMBO, 0, "page:combo"});
        add({tr("QRCodes"), [this]() { view_model_.open_qr_menu(); }, view::ICON_MENU_QR, 0, "page:qr"});
        add({tr("Barcode"), [this]() { view_model_.open_barcode_menu(); }, view::ICON_MENU_BARCODE, 0, "page:barcode"});
        add({tr("PDA"), [this]() { view_model_.open_pda_hub(); }, view::ICON_MENU_PDA, 0, "page:pda"});
        add({tr("Timer"), [this]() { view_model_.open_timer(); }, view::ICON_MENU_TIMER, 0, "page:timer"});
        add({tr("Chronometer"), [this]() { view_model_.open_chronometer(model::AppPage::ChannelMenu); },
             view::ICON_MENU_TIMER, 0, "page:chronometer"});
        add({tr("Matrix"), [this]() { view_model_.open_matrix(); }, view::ICON_CH_SCRIPTS, 0x39FF14, "page:matrix"});
        add({tr("Flashlight"), [this]() { view_model_.open_flashlight(); }, view::ICON_FLASHLIGHT});
        add({tr("Keys"), [this]() { view_model_.open_keys(); }, view::ICON_CH_TOOLS});
        add({tr("Counter"), [this]() { view_model_.open_counter(); }, view::ICON_MENU_COMBO, 0, "page:counter"});
        add({tr("QR Scan"), [this]() { view_model_.open_qr_scan(); }, view::ICON_MENU_QR});
        if (platform::kDevice.has_imu) {
            add({tr("Level"), [this]() { view_model_.open_level(); }, view::ICON_COMPASS});
            add({tr("Motion"), [this]() { view_model_.open_motion(); }, view::ICON_CH_TOOLS});
        }
        add({tr("System"), [this]() { view_model_.open_system_info(); }, view::ICON_LINUX_LOGO});
        add({tr("Tone Dialer"), [this]() { view_model_.open_tool(model::ToolId::Dtmf); },
             view::tool_icon(model::ToolId::Dtmf), 0, "tool:dtmf"});
        add({tr("Morse"), [this]() { view_model_.open_tool(model::ToolId::Morse); },
             view::tool_icon(model::ToolId::Morse), 0, "tool:morse"});
        add({tr("Text to SAM"), [this]() { view_model_.open_tool(model::ToolId::TextToSam); },
             view::tool_icon(model::ToolId::TextToSam), 0, "tool:text2sam"});
        add({tr("MQTT"), [this]() { view_model_.open_tool(model::ToolId::Mqtt); },
             view::tool_icon(model::ToolId::Mqtt), 0, "tool:mqtt"});
        add({tr("Drone ID"), [this]() { view_model_.open_tool(model::ToolId::DroneId); },
             view::tool_icon(model::ToolId::DroneId), 0, "tool:drone_id"});
        if (platform::kDevice.has_1wire) {
            add({tr("iButton"), [this]() { view_model_.open_tool(model::ToolId::IButtonHint); },
                 view::tool_icon(model::ToolId::IButtonHint), 0, "tool:ibutton"});
        }
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Tools"), std::move(entries));
    }

    case model::AppPage::MultimediaMenu: {
        std::vector<MenuEntry> entries;
        auto add = [&](MenuEntry e) { entries.push_back(std::move(e)); };
        // Audio Bypass hidden from the menu for now: the A2DP sink works at the
        // protocol level (pair/connect/metadata/controls all fine) but audio
        // delivery is unreliable on this board (A2DP RTP packet loss / Wi-Fi+BT
        // 2.4 GHz coexistence under investigation). Re-enable once resolved.
        // add({tr("Audio Bypass"), [this]() { view_model_.open_audio_bypass(); }, view::ICON_SPEAKER, 0,
        //      "page:audio_bypass"});
        add({tr("Media Player"), [this]() { view_model_.open_tool(model::ToolId::MediaPlayer); },
             view::tool_icon(model::ToolId::MediaPlayer), 0, "tool:media_player"});
        add({tr("World Radios"), [this]() { view_model_.open_tool(model::ToolId::WorldRadio); },
             view::tool_icon(model::ToolId::WorldRadio), 0, "tool:world_radio"});
        add({tr("Guitar Chords"), [this]() { view_model_.open_guitar_chords(); }, view::ICON_SPEAKER, 0,
             "page:guitar"});
        add({tr("Metronome"), [this]() { view_model_.open_metronome(); }, view::ICON_METRONOME});
        add({tr("Audio"), [this]() { view_model_.open_audio(); }, view::ICON_SPEAKER});
        add({tr("Microphone"), [this]() { view_model_.open_tool(model::ToolId::Microphone); },
             view::tool_icon(model::ToolId::Microphone), 0, "tool:microphone"});
        add({tr("Gallery"), [this]() { view_model_.show_page(model::AppPage::Gallery); },
             view::ICON_CH_GALLERY});
        add({tr("Camera"), [this]() { view_model_.show_page(model::AppPage::Camera); },
             view::ICON_CH_CAMERA});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Multimedia"),
                                                   std::move(entries));
    }

    case model::AppPage::AiMenu: {
        std::vector<MenuEntry> entries;
        auto add = [&](MenuEntry e) { entries.push_back(std::move(e)); };
        add({tr("Code"), [this]() { view_model_.show_page(model::AppPage::AiCode); }, view::ICON_CH_SCRIPTS,
             0, "page:ai_code"});
        add({tr("Chat"), [this]() { view_model_.show_page(model::AppPage::AiChat); }, view::ICON_CHATS, 0,
             "page:ai_chat"});
        add({tr("Vision"), [this]() { view_model_.show_page(model::AppPage::AiVision); },
             view::ICON_CH_CAMERA, 0, "page:ai_vision"});
        add({tr("Models"), [this]() { view_model_.show_page(model::AppPage::AiModels); },
             view::ICON_DATABASE, 0, "page:ai_models"});
        add({tr("Settings"), [this]() { view_model_.show_page(model::AppPage::AiSettings); },
             view::ICON_CH_CONFIG, 0, "page:ai_settings"});
        add({tr("LLM Chat"), [this]() { view_model_.open_tool(model::ToolId::LlmChat); },
             view::tool_icon(model::ToolId::LlmChat), 0, "tool:llm_chat"});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("AI"), std::move(entries));
    }

    case model::AppPage::AiCode:
        return std::make_unique<screen::AiCodeScreen>(view_model_, assets_);
    case model::AppPage::AiCodeProject:
        return std::make_unique<screen::AiCodeProjectScreen>(view_model_, assets_);
    case model::AppPage::AiCodeEditor:
        return std::make_unique<screen::AiCodeEditorScreen>(view_model_, assets_);
    case model::AppPage::AiCodeRun:
        return std::make_unique<screen::AiCodeRunScreen>(view_model_, assets_);
    case model::AppPage::AiChat:
        return std::make_unique<screen::AiChatScreen>(view_model_, assets_);
    case model::AppPage::AiVision:
        return std::make_unique<screen::AiVisionScreen>(view_model_, assets_);
    case model::AppPage::AiModels:
        return std::make_unique<screen::AiModelsScreen>(view_model_, assets_);

    case model::AppPage::AiSettings: {
        std::vector<MenuEntry> entries;
        auto add = [&](MenuEntry e) { entries.push_back(std::move(e)); };
        const std::string models_dir = tools::ai_models_dir();
        const std::string active = tools::ai_active_model_key();
        std::string shown_dir = models_dir;
        if (const char* home = std::getenv("HOME"); home && *home && shown_dir.rfind(home, 0) == 0)
            shown_dir = "~" + shown_dir.substr(std::strlen(home));
        add({platform::kDevice.has_caps_bus ? tr("Models folder (SD)") : tr("Models folder"), nullptr,
             view::ICON_CH_FILES, 0, "", shown_dir});
        add({tr("Active model"), [this]() { view_model_.show_page(model::AppPage::AiModels); },
             view::ICON_DATABASE, 0, "", active.empty() ? std::string(tr("(none)")) : active});
        // RAM note and Power mode (gpu_mem in config.txt) are about the 512 MB Cardputer Zero.
        const bool power_mode = platform::kDevice.has_gpu_mem_power_mode;
        const bool power_on = power_mode && tools::ai_power_mode_active();
        if (power_mode) {
            add({tr("RAM note"), [this]() { view_model_.show_page(model::AppPage::AiRamNote); },
                 view::ICON_MEMORY});
            add({power_on ? tr("Power mode: ON") : tr("Power mode: OFF"), nullptr, view::ICON_BAT_CHARGING,
                 power_on ? 0x39FF14u : 0u});
        }
        const bool flip = tools::ai_camera_flip();
        add({flip ? tr("Camera flip: ON") : tr("Camera flip: OFF"),
             [this]() {
                 tools::ai_set_camera_flip(!tools::ai_camera_flip());
                 view_model_.show_page(model::AppPage::AiSettings);
             },
             view::ICON_CH_CAMERA});
        auto screen =
            std::make_unique<OptionsListScreen>(view_model_, assets_, tr("AI Settings"), std::move(entries));
        const int power_idx = power_mode ? 3 : -1;
        screen->set_context_provider(
            [this, power_idx, power_on](int idx) -> std::vector<view::widgets::ContextAction> {
                if (idx != power_idx) return {};
                std::vector<view::widgets::ContextAction> acts;
                if (!power_on) {
                    acts.push_back({.label = tr("Enable (camera off)…"),
                                    .on_select = [this]() {
                                        g_ai_power_pending = 1;
                                        view_model_.show_page(model::AppPage::AiPowerAuth);
                                    }});
                } else {
                    acts.push_back({.label = tr("Disable Power mode…"),
                                    .on_select = [this]() {
                                        g_ai_power_pending = 0;
                                        view_model_.show_page(model::AppPage::AiPowerAuth);
                                    }});
                }
                return acts;
            });
        return screen;
    }

    case model::AppPage::AiRamNote:
        return std::make_unique<screen::DocScreen>(
            view_model_, assets_, tr("RAM"),
            tr("Stock Cardputer Zero shows ~352 MB with gpu_mem=128; only ~90 MB models stay "
            "resident with this app loaded.\n\n"
            "Power mode sets gpu_mem=16 (~462 MB visible) so a ~350 MB model can fit. The "
            "camera stays off until you turn Power mode off. Needs admin password and a "
            "reboot.\n\n"
            "Larger models (~470 MB) can run from storage at ~1 token/s."));

    case model::AppPage::AiPowerAuth: {
        const bool enable = g_ai_power_pending != 0;
        const std::string title = enable ? tr("Enable Power mode") : tr("Disable Power mode");
        const std::string hint =
            enable ? tr("Admin password. Sets gpu_mem=16; camera off until disabled. Reboot after.")
                   : tr("Admin password. Restores previous gpu_mem. Reboot after.");
        return std::make_unique<screen::PromptScreen>(
            view_model_, assets_, title, hint, "",
            [this, enable](const std::string& pw) {
                g_ai_power_pending = -1;
                std::string err;
                if (!platform::accept_root_password(pw, err)) {
                    view_model_.show_page(model::AppPage::AiSettings);
                    return;
                }
                // Second confirm via applying only after password; script is the real change.
                const std::string script =
                    enable ? tools::ai_power_mode_enable_script() : tools::ai_power_mode_disable_script();
                if (script.empty()) {
                    view_model_.show_page(model::AppPage::AiSettings);
                    return;
                }
                std::string out;
                if (!platform::sudo_exec({"/bin/sh", "-c", script}, out, err)) {
                    view_model_.show_page(model::AppPage::AiSettings);
                    return;
                }
                view_model_.show_page(model::AppPage::AiRamNote);
            },
            true);
    }

    case model::AppPage::AudioBypass:
        return std::make_unique<screen::AudioBypassScreen>(view_model_, assets_);

    case model::AppPage::ToolMenu:
        return make_channel_tool_menu(view_model_, assets_);

    case model::AppPage::Discovery:
        return make_discovery_screen(view_model_, assets_);

    case model::AppPage::Search:
        return std::make_unique<screen::SearchScreen>(view_model_, assets_);

    case model::AppPage::ShortcutMenu: {
        // Add actions sit on top; existing bindings live under a submenu; Clear
        // is double-confirmed via the shared context menu.
        const int n_short = static_cast<int>(view_model_.model().shortcuts().size());
        std::vector<MenuEntry> entries;
        entries.push_back({tr("Add tap shortcut"), [this]() { view_model_.begin_shortcut_bind(false); },
                           view::ICON_PLUS});
        entries.push_back({tr("Add hold shortcut"), [this]() { view_model_.begin_shortcut_bind(true); },
                           view::ICON_PLAY});
        if (n_short > 0) {
            entries.push_back({sfmt(tr("Existing Shortcuts (%d)"), n_short),
                               [this]() { view_model_.open_shortcut_list(); }, view::ICON_CH_TOOLS});
            entries.push_back({tr("Clear shortcuts"), nullptr, view::ICON_MINUS, 0xFF4A4A});
        }
        const int clear_idx = n_short > 0 ? static_cast<int>(entries.size()) - 1 : -1;
        auto screen =
            std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Shortcuts"), std::move(entries));
        auto* raw = screen.get();
        // Only the Clear row opens a menu; the Add/Existing rows keep their action.
        screen->set_context_provider(
            [this, raw, clear_idx](int idx) -> std::vector<view::widgets::ContextAction> {
                if (clear_idx < 0 || idx != clear_idx) return {};
                std::vector<view::widgets::ContextAction> first;
                first.push_back({tr("Clear ALL shortcuts"), view::ICON_MINUS,
                                 [this, raw]() {
                                     std::vector<view::widgets::ContextAction> second;
                                     second.push_back({tr("Yes, delete them all"), view::ICON_MINUS,
                                                       [this]() { view_model_.clear_shortcuts(); }, true});
                                     second.push_back({tr("Cancel"), view::ICON_ARROW_BACK, []() {}});
                                     raw->open_context_menu(tr("Really clear ALL? Cannot be undone"),
                                                            std::move(second));
                                 },
                                 true});
                first.push_back({tr("Cancel"), view::ICON_ARROW_BACK, []() {}});
                return first;
            });
        return screen;
    }

    case model::AppPage::ShortcutList: {
        struct SC {
            uint32_t key;
            bool hold;
            std::string label;
        };
        std::vector<SC> list;
        std::vector<MenuEntry> entries;
        for (const auto& b : view_model_.model().shortcuts()) {
            const auto* target = model::find_launch_target(b.target_id);
            const std::string name = target ? tr(target->label.c_str()) : b.target_id;
            // Key name, then the app it opens.
            const std::string label = sfmt(b.hold ? tr("Hold %s  %s") : tr("Tap %s  %s"),
                                           platform::shortcut_key_label(b.key).c_str(), name.c_str());
            entries.push_back({label, nullptr, view::ICON_CH_TOOLS});
            list.push_back({b.key, b.hold, label});
        }
        if (entries.empty()) entries.push_back({tr("(no shortcuts yet)"), nullptr, view::ICON_INFO});
        auto screen = std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Existing Shortcuts"),
                                                          std::move(entries));
        auto* raw = screen.get();
        auto delete_confirm = [this, raw, list](int idx) {
            if (idx < 0 || idx >= static_cast<int>(list.size())) return;
            const SC sc = list[static_cast<size_t>(idx)];
            std::vector<view::widgets::ContextAction> acts;
            // i18n: max 174 px at 14
            acts.push_back({tr("Delete shortcut"), view::ICON_MINUS,
                            [this, sc]() { view_model_.remove_shortcut(sc.key, sc.hold); }, true});
            acts.push_back({tr("Cancel"), view::ICON_ARROW_BACK, []() {}});
            raw->open_context_menu(sfmt(tr("Delete \"%s\"?"), sc.label.c_str()), std::move(acts));
        };
        // Click / Enter on a shortcut opens its action menu; Backspace jumps to delete.
        screen->set_context_provider(
            [this, list, delete_confirm](int idx) -> std::vector<view::widgets::ContextAction> {
                if (idx < 0 || idx >= static_cast<int>(list.size())) return {};
                const SC sc = list[static_cast<size_t>(idx)];
                std::vector<view::widgets::ContextAction> acts;
                // i18n: max 174 px at 14
                acts.push_back({tr("Edit (rebind)"), view::ICON_PDA_NOTES, [this, sc]() {
                                    view_model_.remove_shortcut(sc.key, sc.hold);
                                    view_model_.begin_shortcut_bind(sc.hold);
                                }});
                acts.push_back(
                    {tr("Delete"), view::ICON_MINUS, [delete_confirm, idx]() { delete_confirm(idx); }, true});
                return acts;
            });
        screen->set_backspace_handler([delete_confirm](int idx) { delete_confirm(idx); });
        return screen;
    }

    case model::AppPage::ShortcutPick:
        return std::make_unique<screen::ShortcutPickScreen>(view_model_, assets_);

    case model::AppPage::ShortcutCapture:
        return std::make_unique<screen::ShortcutCaptureScreen>(view_model_, assets_);

    case model::AppPage::ToolRun:
    case model::AppPage::ToolPrompt:
        return make_tool_run_screen(view_model_, assets_);

    case model::AppPage::Placeholder: {
        const auto& ch = view_model_.current_channel();
        const char* msg = tr(ch.placeholder ? ch.placeholder : N_("Coming soon"));
        return std::make_unique<screen::DocScreen>(view_model_, assets_, tr(ch.label), std::string(msg));
    }

    case model::AppPage::CodecMenu: {
        std::vector<MenuEntry> entries;
        for (int i = 0; i <= static_cast<int>(tools::codec::Op::Sha256); ++i) {
            auto op = static_cast<tools::codec::Op>(i);
            entries.push_back({tr(tools::codec::op_label(op)), [this, i]() { view_model_.open_codec_op(i); }});
        }
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Codec"), std::move(entries));
    }

    case model::AppPage::CodecWork: {
        auto op = static_cast<tools::codec::Op>(view_model_.codec_op());
        return std::make_unique<screen::WorkScreen>(
            view_model_, assets_, tr(tools::codec::op_label(op)), tr("Typed text · Enter runs"),
            [op](const std::string& in, bool& ok) { return tools::codec::run(op, in, ok); });
    }

    case model::AppPage::EngCalcMenu: {
        std::vector<MenuEntry> entries;
        for (int i = 0; i < static_cast<int>(tools::engcalc::Group::Count); ++i) {
            const auto group = static_cast<tools::engcalc::Group>(i);
            entries.push_back({tr(tools::engcalc::group_label(group)),
                               [this, i]() { view_model_.open_eng_calc_group(i); }});
        }
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Calcs"), std::move(entries));
    }

    case model::AppPage::EngCalcGroup: {
        const auto group = static_cast<tools::engcalc::Group>(view_model_.eng_calc_group());
        const int group_i = view_model_.eng_calc_group();
        std::vector<MenuEntry> entries;
        if (group_i >= 0 && group_i < static_cast<int>(tools::engcalc::Group::Count)) {
            const int n = tools::engcalc::group_size(group);
            for (int i = 0; i < n; ++i) {
                const int id = tools::engcalc::group_item_id(group, i);
                const char* label = tr(tools::engcalc::group_item_label(group, i));
                if (id >= tools::engcalc::kMenuLifeBase) {
                    const int game = id - tools::engcalc::kMenuLifeBase;
                    entries.push_back({label, [this, game]() { view_model_.open_life_counter(game); }});
                } else {
                    entries.push_back({label, [this, id]() { view_model_.open_eng_calc_op(id); }});
                }
            }
        }
        const char* title = (group_i >= 0 && group_i < static_cast<int>(tools::engcalc::Group::Count))
                                ? tr(tools::engcalc::group_label(group))
                                : tr("Calcs");
        return std::make_unique<OptionsListScreen>(view_model_, assets_, title, std::move(entries));
    }

    case model::AppPage::EngCalcWork: {
        auto op = static_cast<tools::engcalc::Op>(view_model_.eng_calc_op());
        return std::make_unique<screen::EngCalcScreen>(view_model_, assets_, op);
    }

    case model::AppPage::LifeCounter:
        return std::make_unique<screen::LifeCounterScreen>(
            view_model_, assets_, static_cast<screen::LifeGame>(view_model_.eng_calc_op()));

    case model::AppPage::Timer:
        return std::make_unique<screen::TimerScreen>(view_model_, assets_);

    case model::AppPage::Chronometer:
        return std::make_unique<screen::ChronometerScreen>(view_model_, assets_);

    case model::AppPage::ClockFace:
        return std::make_unique<screen::ClockFaceScreen>(view_model_, assets_, false);

    case model::AppPage::ChargeFace:
        return std::make_unique<screen::ClockFaceScreen>(view_model_, assets_, true);

    case model::AppPage::Camera:
        return std::make_unique<screen::CameraScreen>(view_model_, assets_);

    case model::AppPage::Gallery:
        return std::make_unique<screen::GalleryScreen>(view_model_, assets_);

    case model::AppPage::ClockSubMenu: {
        std::vector<MenuEntry> entries;
        entries.push_back({tr("World Clock"), [this]() { view_model_.open_clock_world(); }, view::ICON_PDA_WORLD});
        entries.push_back({tr("Timer"), [this]() { view_model_.open_timer(); }, view::ICON_MENU_TIMER});
        entries.push_back({tr("Chronometer"), [this]() { view_model_.open_chronometer(model::AppPage::ClockSubMenu); },
                          view::ICON_MENU_TIMER});
        entries.push_back({tr("Exit"), [this]() { view_model_.go_home(); }, view::ICON_SIGN_OUT});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Clock"), std::move(entries));
    }

    case model::AppPage::ClockWorld:
        return std::make_unique<screen::ClockWorldScreen>(view_model_, assets_);

    case model::AppPage::Matrix:
        return std::make_unique<screen::MatrixScreen>(view_model_, assets_);

    case model::AppPage::Flashlight:
        return std::make_unique<screen::FlashlightScreen>(view_model_, assets_);

    case model::AppPage::Keys:
        return std::make_unique<screen::KeysScreen>(view_model_, assets_);

    case model::AppPage::Counter:
        return std::make_unique<screen::CounterScreen>(view_model_, assets_);
    case model::AppPage::GuitarChords:
        return std::make_unique<screen::GuitarChordsScreen>(view_model_, assets_);

    case model::AppPage::Metronome:
        return std::make_unique<screen::MetronomeScreen>(view_model_, assets_);

    case model::AppPage::AudioAnalyzer:
        return std::make_unique<screen::AudioScreen>(view_model_, assets_);

    case model::AppPage::QrScan:
        return std::make_unique<screen::QrScanScreen>(view_model_, assets_);

    case model::AppPage::Level:
        return std::make_unique<screen::LevelScreen>(view_model_, assets_);

    case model::AppPage::Motion:
        return std::make_unique<screen::MotionScreen>(view_model_, assets_);

    case model::AppPage::SystemInfo:
        return std::make_unique<screen::SystemScreen>(view_model_, assets_);

    case model::AppPage::Weather:
        return std::make_unique<screen::WeatherScreen>(view_model_, assets_);

    case model::AppPage::WeatherSettings:
        return std::make_unique<screen::WeatherSettingsScreen>(view_model_, assets_);

    case model::AppPage::CameraSettings:
        return std::make_unique<screen::CameraSettingsScreen>(view_model_, assets_);

    case model::AppPage::Passgen:
        return std::make_unique<screen::PassgenScreen>(view_model_, assets_);

    case model::AppPage::TotpMenu: {
        std::vector<MenuEntry> entries;
        entries.push_back({tr("Help"), [this]() { view_model_.open_totp_help(); }});
        entries.push_back({tr("Show codes"), [this]() { view_model_.open_totp_show(); }});
        entries.push_back({tr("Add account"), [this]() { view_model_.open_totp_add(); }});
        {
            std::vector<tools::totp::Account> accounts;
            std::string error;
            tools::totp::load_accounts(accounts, error);
            for (const auto& acc : accounts) {
                const std::string name = acc.name;
                entries.push_back({sfmt(tr("Del %s"), name.c_str()), [this, name]() {
                                       std::vector<tools::totp::Account> all;
                                       std::string err;
                                       if (!tools::totp::load_accounts(all, err)) return;
                                       std::vector<tools::totp::Account> kept;
                                       for (auto& a : all) {
                                           if (a.name != name) kept.push_back(std::move(a));
                                       }
                                       tools::totp::save_accounts(kept, err);
                                       view_model_.open_totp_menu();
                                   }});
            }
        }
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("TOTP"), std::move(entries));
    }

    case model::AppPage::TotpShow:
        return std::make_unique<screen::TotpShowScreen>(view_model_, assets_);

    case model::AppPage::TotpAdd:
        return std::make_unique<screen::WorkScreen>(
            view_model_, assets_, tr("Add TOTP"), tr("name base32secret"),
            [this](const std::string& in, bool& ok) -> std::string {
                std::string name;
                std::string secret;
                if (!split_two(in, name, secret)) {
                    ok = false;
                    return std::string("need: name secret"); // i18n-ignore: error
                }
                std::vector<uint8_t> key;
                if (!tools::totp::base32_decode(secret, key)) {
                    ok = false;
                    return std::string("bad base32 secret"); // i18n-ignore: error
                }
                std::vector<tools::totp::Account> accounts;
                std::string error;
                if (!tools::totp::load_accounts(accounts, error)) {
                    ok = false;
                    return error;
                }
                accounts.push_back({name, secret});
                if (!tools::totp::save_accounts(accounts, error)) {
                    ok = false;
                    return error;
                }
                ok = true;
                view_model_.open_totp_menu();
                return std::string(tr("saved to encrypted vault"));
            });

    case model::AppPage::TotpHelp: {
        std::vector<MenuEntry> entries;
        entries.push_back({tr("RFC 6238 · 6 digits · 30s"), []() {}});
        entries.push_back({tr("Storage: encrypted vault (PDA Tab)"), []() {}});
        entries.push_back({tr("Unlock vault before adding accounts"), []() {}});
        entries.push_back({tr("Needs correct system time"), []() {}});
        entries.push_back({tr("Back"), [this]() { view_model_.go_back(); }});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("TOTP Help"), std::move(entries));
    }

    case model::AppPage::ComboMenu: {
        std::vector<MenuEntry> entries;
        entries.push_back({tr("Solve"), [this]() { view_model_.open_combo_work(); }});
        entries.push_back({tr("How to use"), [this]() { view_model_.open_combo_help(); }});
        entries.push_back({tr("About"), [this]() { view_model_.open_combo_help(); }});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Combo"), std::move(entries));
    }

    case model::AppPage::ComboWork:
        return std::make_unique<screen::WorkScreen>(
            view_model_, assets_, tr("Combo"), tr(tools::combo::input_hint()),
            [](const std::string& in, bool& ok) { return tools::combo::solve_line(in, ok); });

    case model::AppPage::ComboHelp: {
        std::vector<MenuEntry> entries;
        entries.push_back({tr("Master-style lock helper"), []() {}});
        entries.push_back({tr("Enter two stuck points 0-39"), []() {}});
        entries.push_back({tr("and resistance 0.0-39.5"), []() {}});
        entries.push_back({tr("Back"), [this]() { view_model_.go_back(); }});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Combo Help"), std::move(entries));
    }

    case model::AppPage::QrMenu: {
        std::vector<MenuEntry> entries;
        std::vector<tools::qr::SavedEntry> saved;
        std::string error;
        tools::qr::load_saved(saved, error);
        for (const auto& e : saved) {
            const std::string content = e.content;
            entries.push_back({e.name, [this, content]() {
                                   std::string error;
                                   open_qr(view_model_, content, error);
                               }});
        }
        entries.push_back({tools::links::kRepoLabel, [this]() {
                               std::string error;
                               open_qr(view_model_, tools::links::kRepoUrl, error);
                           }});
        entries.push_back({tools::links::kGithubLabel, [this]() {
                               std::string error;
                               open_qr(view_model_, tools::links::kGithubUrl, error);
                           }});
        entries.push_back({tr("Useful Links..."), [this]() { view_model_.open_qr_useful_links(); }});
        entries.push_back({tr("PIX"), [this]() { view_model_.open_qr_pix(); }});
        entries.push_back({tr("Custom"), [this]() { view_model_.open_qr_custom(); }});
        entries.push_back({tr("Save&Display"), [this]() { view_model_.open_qr_save(); }});
        entries.push_back({tr("Remove"), [this]() { view_model_.open_qr_remove(); }});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("QRCodes"), std::move(entries));
    }

    case model::AppPage::QrUsefulLinks: {
        std::vector<MenuEntry> entries;
        for (size_t i = 0; i < tools::links::kUsefulCount; ++i) {
            const char* url = tools::links::kUseful[i];
            entries.push_back({tools::links::short_label(url), [this, u = std::string(url)]() {
                                   std::string error;
                                   open_qr(view_model_, u, error);
                               }});
        }
        entries.push_back({tr("Back"), [this]() { view_model_.go_back(); }});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Useful Links"),
                                                   std::move(entries));
    }

    case model::AppPage::QrCustom:
        return std::make_unique<screen::WorkScreen>(
            view_model_, assets_, tr("QR Custom"), tr("text · Enter shows QR"),
            [this](const std::string& in, bool& ok) -> std::string {
                view_model_.set_work_input(in);
                std::string error;
                ok = open_qr(view_model_, in, error);
                return ok ? std::string() : error;
            });

    case model::AppPage::QrSave:
        return std::make_unique<screen::WorkScreen>(
            view_model_, assets_, tr("Save QR"), tr("name content"),
            [this](const std::string& in, bool& ok) -> std::string {
                std::string name;
                std::string content;
                if (!split_two(in, name, content)) {
                    ok = false;
                    return std::string("need: name content"); // i18n-ignore: error
                }
                std::string error;
                if (!tools::qr::add_saved(name, content, error)) {
                    ok = false;
                    return error;
                }
                ok = open_qr(view_model_, content, error);
                return ok ? std::string(tr("saved")) : error;
            });

    case model::AppPage::QrPix:
        return std::make_unique<screen::WorkScreen>(
            view_model_, assets_, tr("PIX QR"), tr("key amount"),
            [this](const std::string& in, bool& ok) -> std::string {
                std::string key;
                std::string amount;
                if (!split_two(in, key, amount)) {
                    ok = false;
                    return std::string("need: key amount"); // i18n-ignore: error
                }
                std::string error;
                const std::string payload = tools::qr::build_pix(key, amount, error);
                if (payload.empty()) {
                    ok = false;
                    return error;
                }
                ok = open_qr(view_model_, payload, error);
                return ok ? std::string(tr("ok")) : error;
            });

    case model::AppPage::QrView:
    case model::AppPage::BarcodeView:
        return std::make_unique<screen::GlyphScreen>(view_model_, assets_);

    case model::AppPage::QrRemove: {
        std::vector<MenuEntry> entries;
        std::vector<tools::qr::SavedEntry> saved;
        std::string error;
        tools::qr::load_saved(saved, error);
        for (const auto& e : saved) {
            const std::string name = e.name;
            entries.push_back({name, [this, name]() {
                                   std::string err;
                                   tools::qr::remove_saved(name, err);
                                   view_model_.open_qr_menu();
                               }});
        }
        if (entries.empty()) entries.push_back({tr("Nothing to remove"), [this]() { view_model_.go_back(); }});
        entries.push_back({tr("Back"), [this]() { view_model_.go_back(); }});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Remove QR"), std::move(entries));
    }

    case model::AppPage::BarcodeMenu: {
        std::vector<MenuEntry> entries;
        for (int i = 0; i <= static_cast<int>(tools::barcode::BarcodeType::UpcA); ++i) {
            auto type = static_cast<tools::barcode::BarcodeType>(i);
            entries.push_back(
                {tools::barcode::type_label(type), [this, i]() { view_model_.open_barcode_work(i); }});
        }
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Barcode"), std::move(entries));
    }

    case model::AppPage::BarcodeWork: {
        auto type = static_cast<tools::barcode::BarcodeType>(view_model_.barcode_type());
        return std::make_unique<screen::WorkScreen>(
            view_model_, assets_, tools::barcode::type_label(type), tr("data · Enter draws"),
            [this](const std::string& in, bool& ok) -> std::string {
                view_model_.set_work_input(in);
                std::string error;
                ok = open_barcode(view_model_, error);
                return ok ? std::string() : error;
            });
    }

    case model::AppPage::Language: {
        const std::string current = view_model_.model().language();
        std::vector<MenuEntry> entries;
        int selected = 0;
        for (const auto& l : i18n::kLanguages) {
            const std::string code = l.code;
            const bool active = code == current;
            if (active) selected = static_cast<int>(entries.size());
            MenuEntry e{l.name, [this, code]() {
                            view_model_.model().set_language(code);
                            view_model_.model().save_user_config();
                            assets_.load_language(code);
                            reload_current();
                        }, view::ICON_GLOBE};
            e.active = active;
            if (active) e.inline_icons = {view::ICON_CHECK};
            entries.push_back(std::move(e));
        }
        view_model_.set_menu_cursor(
            "page:" + std::to_string(static_cast<int>(model::AppPage::Language)) + ":" + tr("Language"), selected);
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Language"), std::move(entries));
    }

    case model::AppPage::ConfigMenu: {
        std::vector<MenuEntry> entries;
        {
            // Always shows the English word too, so anyone can find the way back.
            std::string label = tr("Language");
            if (label != "Language") label += " / Language";
            entries.push_back({label, [this]() { view_model_.show_page(model::AppPage::Language); },
                               view::ICON_GLOBE});
        }
        entries.push_back({tr("Main color"),
                           [this]() { view_model_.open_color_picker(model::ColorTarget::Primary); },
                           view::ICON_MENU_MAIN_CLR,
                           view_model_.pri_color()});
        entries.push_back({tr("Accent color"),
                           [this]() { view_model_.open_color_picker(model::ColorTarget::Accent); },
                           view::ICON_MENU_ACCENT,
                           view_model_.sec_color()});
        entries.push_back({tr("Background"),
                           [this]() { view_model_.open_color_picker(model::ColorTarget::Background); },
                           view::ICON_MENU_BG,
                           view_model_.bg_color()});
        entries.push_back({tr("Reset colors"), [this]() {
                               view_model_.reset_colors();
                               view_model_.go_home();
                           }, view::ICON_MENU_RESET});
        entries.push_back({tr("Brightness"), [this]() { view_model_.open_brightness(); }, view::ICON_SUN_BRIGHT});
        {
            const int dim = view_model_.model().dim_seconds();
            const std::string dim_label =
                dim <= 0 ? std::string(tr("Dim time: Off")) : sfmt(tr("Dim time: %ds"), dim);
            entries.push_back({dim_label, [this]() { view_model_.open_dim_time(); }, view::ICON_MOON});
        }
        entries.push_back({tr("Sound"), [this]() { view_model_.open_sound_menu(); }, view::ICON_SPEAKER});
        {
            const bool meters = view_model_.model().status_meters();
            const std::string label = meters ? tr("Status meters: On") : tr("Status meters: Off");
            entries.push_back({label,
                               [this]() {
                                   view_model_.model().set_status_meters(!view_model_.model().status_meters());
                                   view_model_.persist_theme();
                                   view_model_.show_page(model::AppPage::ConfigMenu);
                               },
                               view::ICON_CPU});
        }
        entries.push_back({tr("Power"), [this]() { view_model_.open_power_menu(); }, view::ICON_BAT_CHARGING});
        entries.push_back({tr("Shortcuts"), [this]() { view_model_.open_shortcut_menu(); }, view::ICON_OPTION});
        entries.push_back({tr("Home layout"), [this]() { view_model_.open_home_layout(); }, view::ICON_CH_TOOLS});
        entries.push_back({tr("About"), [this]() { view_model_.open_about(); }, view::ICON_MENU_ABOUT});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Config"), std::move(entries));
    }

    case model::AppPage::HomeLayout:
        return std::make_unique<screen::HomeLayoutScreen>(view_model_, assets_);

    case model::AppPage::HomeLayoutTable:
        return std::make_unique<screen::HomeLayoutTableScreen>(view_model_, assets_);

    case model::AppPage::ColorPicker: {
        const auto target = view_model_.color_target();
        std::vector<MenuEntry> entries;
        struct Swatch {
            const char* name;
            uint32_t rgb;
        };
        const Swatch* swatches = nullptr;
        size_t swatch_count = 0;
        const char* title = tr("Main color");
        if (target == model::ColorTarget::Accent) {
            title = tr("Accent color");
            static const Swatch kAccent[] = {
                {N_("Green (default)"), model::kSecFrom565},
                {N_("Purple"), model::kPriFrom565},
                {N_("Cyan"), 0x20E0E0},
                {N_("Orange"), 0xF0A020},
                {N_("White"), 0xE0E0E0},
                {N_("Red"), 0xE03050},
                {N_("Blue"), 0x2080F0},
            };
            swatches = kAccent;
            swatch_count = sizeof(kAccent) / sizeof(kAccent[0]);
        } else if (target == model::ColorTarget::Background) {
            title = tr("Background");
            static const Swatch kBg[] = {
                {N_("Black (default)"), model::kBgDefault},
                {N_("Near black"), 0x101018},
                {N_("Purple tint"), 0x1A1020},
                {N_("Light gray"), 0xF2F2F2},
            };
            swatches = kBg;
            swatch_count = sizeof(kBg) / sizeof(kBg[0]);
        } else {
            static const Swatch kMain[] = {
                {N_("White (default)"), model::kPriDefault},
                {N_("Purple"), model::kPriFrom565},
                {N_("Green"), model::kSecFrom565},
                {N_("Blue"), 0x2080F0},
                {N_("Orange"), 0xF0A020},
                {N_("Cyan"), 0x20E0E0},
                {N_("Red"), 0xE03050},
            };
            swatches = kMain;
            swatch_count = sizeof(kMain) / sizeof(kMain[0]);
        }
        for (size_t i = 0; i < swatch_count; ++i) {
            const auto s = swatches[i];
            entries.push_back({tr(s.name),
                               [this, target, rgb = s.rgb]() {
                                   if (target == model::ColorTarget::Accent) {
                                       view_model_.set_sec_color(rgb);
                                   } else if (target == model::ColorTarget::Background) {
                                       view_model_.set_bg_color(rgb);
                                   } else {
                                       view_model_.set_pri_color(rgb);
                                   }
                                   view_model_.persist_theme();
                                   view_model_.go_back();
                               },
                               nullptr,
                               s.rgb});
        }
        entries.push_back({tr("Custom hex..."), [this]() { view_model_.open_color_hex(); },
                           view::ICON_PALETTE});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, title, std::move(entries));
    }

    case model::AppPage::ColorHex: {
        const auto target = view_model_.color_target();
        const char* title = tr("Main hex");
        if (target == model::ColorTarget::Accent) title = tr("Accent hex");
        else if (target == model::ColorTarget::Background) title = tr("Background hex");
        return std::make_unique<screen::WorkScreen>(
            view_model_, assets_, title, tr("RRGGBB or #RRGGBB · Enter applies"),
            [this, target](const std::string& in, bool& ok) {
                uint32_t rgb = 0;
                if (!parse_hex_color(in, rgb)) {
                    ok = false;
                    return std::string("Invalid hex"); // i18n-ignore: error
                }
                if (target == model::ColorTarget::Accent) {
                    view_model_.set_sec_color(rgb);
                } else if (target == model::ColorTarget::Background) {
                    view_model_.set_bg_color(rgb);
                } else {
                    view_model_.set_pri_color(rgb);
                }
                view_model_.persist_theme();
                ok = true;
                view_model_.show_page(model::AppPage::ColorPicker);
                return std::string(tr("Applied"));
            });
    }

    case model::AppPage::About:
        return std::make_unique<screen::AboutScreen>(view_model_, assets_);

    case model::AppPage::PdaHub:
        return std::make_unique<screen::PdaHubScreen>(view_model_, assets_);

    case model::AppPage::PdaList:
        return std::make_unique<screen::PdaListScreen>(view_model_, assets_);

    case model::AppPage::PdaEdit:
        return std::make_unique<screen::PdaEditScreen>(view_model_, assets_);

    case model::AppPage::PdaView:
        return std::make_unique<screen::PdaViewScreen>(view_model_, assets_);

    case model::AppPage::PdaCalendar:
        return std::make_unique<screen::PdaCalendarScreen>(view_model_, assets_);

    case model::AppPage::PdaDay:
        return std::make_unique<screen::PdaDayScreen>(view_model_, assets_);

    case model::AppPage::PdaWorldClock:
        return std::make_unique<screen::PdaWorldClockScreen>(view_model_, assets_);

    case model::AppPage::PdaRebind: {
        if (view_model_.model().work_output() == "__rebind_pick__") {
            const int key = view_model_.model().pda_rebind_key();
            std::vector<MenuEntry> ch;
            for (int c = 0; c < 8; ++c) {
                const int channel = c;
                ch.push_back({tr(tools::pda::channel_label(static_cast<tools::pda::Channel>(c))), [this, key, channel]() {
                                  view_model_.model().set_pda_key_bind(key, static_cast<uint8_t>(channel));
                                  view_model_.persist_pda_config();
                                  view_model_.model().set_work_output("");
                                  view_model_.open_pda_hub();
                              }});
            }
            ch.push_back({tr("Cancel"), [this]() {
                              view_model_.model().set_work_output("");
                              view_model_.open_pda_hub();
                          }});
            const std::string title = sfmt(tr("Key %d opens"), key);
            return std::make_unique<OptionsListScreen>(view_model_, assets_, title, std::move(ch));
        }
        std::vector<MenuEntry> entries;
        for (int k = 1; k <= 8; ++k) {
            entries.push_back({sfmt(tr("Key %d"), k), [this, k]() {
                                   view_model_.model().set_pda_rebind_key(k);
                                   view_model_.model().set_work_output("__rebind_pick__");
                                   view_model_.show_page(model::AppPage::PdaRebind);
                               }});
        }
        entries.push_back({tr("Cancel"), [this]() { view_model_.open_pda_hub(); }});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Rebind"), std::move(entries));
    }

    case model::AppPage::Calculator:
        return std::make_unique<screen::CalculatorScreen>(view_model_, assets_);

    case model::AppPage::DictionaryHub: {
        std::vector<MenuEntry> entries;
        entries.push_back({tr("Search Word"), [this]() { view_model_.open_dictionary_lookup(); },
                           view::ICON_MENU_DICT});
        entries.push_back({tr("Flash Cards"), [this]() { view_model_.open_dictionary_flashcards(); },
                           view::ICON_MENU_DICT});
        entries.push_back({tr("Manage Languages"), [this]() { view_model_.open_dictionary_manage(); },
                           view::ICON_INFO});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Dictionary"),
                                                   std::move(entries));
    }

    case model::AppPage::DictionaryLookup:
        return std::make_unique<screen::DictionaryLookupScreen>(view_model_, assets_);

    case model::AppPage::DictionaryEntry:
        return std::make_unique<screen::DictionaryEntryScreen>(view_model_, assets_);

    case model::AppPage::DictionaryLanguages:
        return std::make_unique<screen::DictionaryManageScreen>(view_model_, assets_);

    case model::AppPage::DictionaryManage:
        return std::make_unique<screen::DictionaryManageScreen>(view_model_, assets_);

    case model::AppPage::DictionaryFlashcards:
        return std::make_unique<screen::DictionaryFlashcardsScreen>(view_model_, assets_);

    case model::AppPage::FilesBrowser:
    case model::AppPage::MediaPlayer:
        return std::make_unique<screen::ChannelGridScreen>(view_model_, assets_);

    case model::AppPage::Brightness: {
        int32_t pct = 50;
        platform::read_brightness_percent(pct);
        std::vector<MenuEntry> entries;
        if (ui::kLarge && platform::brightness_max_level() == 1) { // CM5 panel; compact keeps its list
            // On/off backlight: every percentage would just mean "on". Off is left to the
            // idle timer (Dim time), which wakes on the next key or tap.
            entries.push_back({tr("This screen's backlight is on/off only"), []() {}});
            entries.push_back({tr("Use Dim time to turn it off when idle"),
                               [this]() { view_model_.show_page(model::AppPage::DimTime); }});
            entries.push_back({tr("Back"), [this]() { view_model_.go_back(); }});
            return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Brightness"), std::move(entries));
        }
        entries.push_back({sfmt(tr("Now %d%%"), static_cast<int>(pct)), []() {}});
        for (int step : {10, 20, 30, 40, 50, 60, 70, 80, 90, 100}) {
            entries.push_back({std::to_string(step) + "%", [this, step]() {
                                   platform::write_brightness_percent(step);
                                   view_model_.show_page(model::AppPage::Brightness);
                               }});
        }
        entries.push_back({tr("Back"), [this]() { view_model_.go_back(); }});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Brightness"), std::move(entries));
    }

    case model::AppPage::DimTime: {
        const int cur = view_model_.model().dim_seconds();
        // Idle time before the panel dims; it turns off 5 seconds after that.
        static constexpr int kChoices[] = {0, 15, 30, 60};
        auto label = [](int s) -> std::string {
            if (s == 0) return tr("Off");
            return sfmt(tr("%ds"), s);
        };
        int selected = 0;
        for (int i = 0; i < 4; ++i) {
            if (kChoices[i] == cur) selected = i;
        }
        // OptionsListScreen restores the highlight from this key. Point it at
        // the saved choice so confirming a row lands on that row after reload.
        view_model_.set_menu_cursor(
            "page:" + std::to_string(static_cast<int>(model::AppPage::DimTime)) + ":" + tr("Dim time"),
            selected);
        std::vector<MenuEntry> entries;
        for (int s : kChoices) {
            const std::string mark = (s == cur) ? " *" : "";
            entries.push_back({label(s) + mark, [this, s]() {
                                   view_model_.model().set_dim_seconds(s);
                                   view_model_.model().save_user_config();
                                   // Same page: show_page() would not rebuild, so the
                                   // asterisk would stay on the previous choice.
                                   reload_current();
                               }});
        }
        entries.push_back({tr("Back"), [this]() { view_model_.go_back(); }});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Dim time"), std::move(entries));
    }

    case model::AppPage::SoundMenu: {
        const bool on = view_model_.model().sound_enabled();
        const int vol = view_model_.model().sound_volume();
        std::vector<MenuEntry> entries;
        entries.push_back({on ? tr("Sound: ON") : tr("Sound: OFF"), [this]() {
                               view_model_.model().set_sound_enabled(!view_model_.model().sound_enabled());
                               view_model_.model().save_user_config();
                               view_model_.show_page(model::AppPage::SoundMenu);
                           }});
        for (int step : {20, 40, 60, 80, 100}) {
            const std::string mark = (step == vol) ? " *" : "";
            entries.push_back({sfmt(tr("Volume %d%%"), step) + mark, [this, step]() {
                                   view_model_.model().set_sound_volume(step);
                                   view_model_.model().save_user_config();
                                   view_model_.show_page(model::AppPage::SoundMenu);
                               }});
        }
        entries.push_back({tr("Back"), [this]() { view_model_.go_back(); }});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Sound"), std::move(entries));
    }

    case model::AppPage::PowerMenu: {
        std::vector<MenuEntry> entries;
        if (view_model_.model().work_output() == "__confirm_reboot__") {
            entries.push_back({tr("Yes, reboot"), [this]() {
                                   std::string err;
                                   platform::safe_reboot(err);
                                   view_model_.model().set_work_output(err.empty() ? tr("rebooting...") : err);
                                   view_model_.show_page(model::AppPage::PowerMenu);
                               }});
            entries.push_back({tr("No"), [this]() {
                                   view_model_.model().set_work_output("");
                                   view_model_.show_page(model::AppPage::PowerMenu);
                               }});
            return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Reboot?"), std::move(entries));
        }
        if (view_model_.model().work_output() == "__confirm_poweroff__") {
            entries.push_back({tr("Yes, power off"), [this]() {
                                   std::string err;
                                   platform::safe_shutdown(err);
                                   view_model_.model().set_work_output(err.empty() ? tr("powering off...") : err);
                                   view_model_.show_page(model::AppPage::PowerMenu);
                               }});
            entries.push_back({tr("No"), [this]() {
                                   view_model_.model().set_work_output("");
                                   view_model_.show_page(model::AppPage::PowerMenu);
                               }});
            return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Power off?"), std::move(entries));
        }
        if (!view_model_.model().work_output().empty() &&
            view_model_.model().work_output().rfind("__", 0) != 0) {
            entries.push_back({view_model_.model().work_output(), []() {}});
        }
        entries.push_back({tr("Restart"), [this]() {
                               view_model_.model().set_work_output("__confirm_reboot__");
                               view_model_.show_page(model::AppPage::PowerMenu);
                           }});
        entries.push_back({tr("Power Off"), [this]() {
                               view_model_.model().set_work_output("__confirm_poweroff__");
                               view_model_.show_page(model::AppPage::PowerMenu);
                           }});
        entries.push_back({tr("Back"), [this]() {
                               view_model_.model().set_work_output("");
                               view_model_.go_back();
                           }});
        return std::make_unique<OptionsListScreen>(view_model_, assets_, tr("Power"), std::move(entries));
    }
    }

    return std::make_unique<screen::ChannelGridScreen>(view_model_, assets_);
}

} // namespace app

#include "base_viewmodel.h"

#include "launch_catalog.h"
#include "vault_lib.h"
#include "world_radio_session.h"

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace viewmodel {
namespace {

int page_to_int(model::AppPage page) {
    return static_cast<int>(page);
}

} // namespace

BaseViewModel::BaseViewModel()
    : home_layout_(model::HomeLayout::load()),
      home_draft_(home_layout_),
      title_subject_(model_.app_title()),
      greeting_subject_(""),
      dark_mode_subject_(model_.dark_mode()),
      current_page_subject_(page_to_int(model_.current_page())),
      channel_index_subject_(model_.channel_index()),
      menu_index_subject_(model_.menu_index()),
      pri_color_subject_(static_cast<int>(model_.pri_color())),
      sec_color_subject_(static_cast<int>(model_.sec_color())),
      bg_color_subject_(static_cast<int>(model_.bg_color())),
      counter_subject_(0),
      bold_text_subject_(false),
      info_visible_subject_(false),
      quit_requested_subject_(false) {
    home_page_ = home_layout_.boot_absolute_page();
    home_slot_ = 0;
    home_boot_applied_ = true;
    ensure_home_cursor_valid();
}

BaseViewModel::~BaseViewModel() = default;

lv_subject_t* BaseViewModel::title_subject() {
    return title_subject_.native();
}

lv_subject_t* BaseViewModel::greeting_subject() {
    return greeting_subject_.native();
}

lv_subject_t* BaseViewModel::dark_mode_subject() {
    return dark_mode_subject_.native();
}

lv_subject_t* BaseViewModel::current_page_subject() {
    return current_page_subject_.native();
}

lv_subject_t* BaseViewModel::channel_index_subject() {
    return channel_index_subject_.native();
}

lv_subject_t* BaseViewModel::menu_index_subject() {
    return menu_index_subject_.native();
}

lv_subject_t* BaseViewModel::pri_color_subject() {
    return pri_color_subject_.native();
}

lv_subject_t* BaseViewModel::sec_color_subject() {
    return sec_color_subject_.native();
}

lv_subject_t* BaseViewModel::bg_color_subject() {
    return bg_color_subject_.native();
}

lv_subject_t* BaseViewModel::counter_subject() {
    return counter_subject_.native();
}

lv_subject_t* BaseViewModel::bold_text_subject() {
    return bold_text_subject_.native();
}

lv_subject_t* BaseViewModel::info_visible_subject() {
    return info_visible_subject_.native();
}

lv_subject_t* BaseViewModel::quit_requested_subject() {
    return quit_requested_subject_.native();
}

bool BaseViewModel::is_dark_mode() const {
    return model_.dark_mode();
}

void BaseViewModel::set_dark_mode(bool enabled) {
    model_.set_dark_mode(enabled);
    // KvxScreens paint from pri/sec/bg tokens, not LVGL's dark flag alone.
    if (enabled) {
        if (model_.bg_color() == 0xFFFFFF || model_.bg_color() == 0xF0F0F0 ||
            model_.bg_color() == 0xF5F5F5) {
            model_.set_bg_color(model::kBgDefault);
        }
    } else if (model_.bg_color() == 0x000000 || model_.bg_color() == model::kBgDefault) {
        model_.set_bg_color(0xF0F0F0);
    }
    model_.save_user_config();
    publish_all();
}

void BaseViewModel::toggle_dark_mode() {
    set_dark_mode(!model_.dark_mode());
}

model::AppPage BaseViewModel::current_page() const {
    return model_.current_page();
}

void BaseViewModel::show_page(model::AppPage page) {
    model_.set_current_page(page);
    publish_all();
}

void BaseViewModel::go_home() {
    show_page(model::AppPage::ChannelGrid);
}

void BaseViewModel::go_back() {
    switch (model_.current_page()) {
    case model::AppPage::ChannelGrid:
        request_quit();
        break;
    case model::AppPage::CodecWork:
        show_page(model::AppPage::CodecMenu);
        break;
    case model::AppPage::EngCalcWork:
    case model::AppPage::LifeCounter:
        // Group set when opened via Calculators → group → op. Tools → Vendor MAC
        // (and similar) leave group at -1 and should return to the Tools menu.
        if (model_.eng_calc_group() >= 0) {
            show_page(model::AppPage::EngCalcGroup);
        } else {
            show_page(model::AppPage::ChannelMenu);
        }
        break;
    case model::AppPage::EngCalcGroup:
        show_page(model::AppPage::EngCalcMenu);
        break;
    case model::AppPage::ColorHex:
        show_page(model::AppPage::ColorPicker);
        break;
    case model::AppPage::ColorPicker:
    case model::AppPage::About:
        show_page(model::AppPage::ConfigMenu);
        break;
    case model::AppPage::TotpShow:
    case model::AppPage::TotpAdd:
    case model::AppPage::TotpHelp:
        show_page(model::AppPage::TotpMenu);
        break;
    case model::AppPage::ComboWork:
    case model::AppPage::ComboHelp:
        show_page(model::AppPage::ComboMenu);
        break;
    case model::AppPage::QrCustom:
    case model::AppPage::QrSave:
    case model::AppPage::QrPix:
    case model::AppPage::QrView:
    case model::AppPage::QrRemove:
    case model::AppPage::QrUsefulLinks:
        show_page(model::AppPage::QrMenu);
        break;
    case model::AppPage::BarcodeWork:
    case model::AppPage::BarcodeView:
        show_page(model::AppPage::BarcodeMenu);
        break;
    case model::AppPage::PdaEdit:
        if (model_.pda_path() == "__calendar__" || model_.pda_path() == "__cal_edit__" ||
            model_.work_output().rfind("__cal__", 0) == 0) {
            model_.set_work_output("");
            model_.set_pda_path("");
            show_page(model::AppPage::PdaDay);
        } else {
            show_page(model::AppPage::PdaList);
        }
        break;
    case model::AppPage::PdaView:
        show_page(model::AppPage::PdaList);
        break;
    case model::AppPage::PdaDay:
        show_page(model::AppPage::PdaCalendar);
        break;
    case model::AppPage::PdaList:
        if (tools::vault::notes_mode()) {
            tools::vault::set_notes_mode(false);
            tools::vault::lock();
        }
        show_page(model::AppPage::PdaHub);
        break;
    case model::AppPage::PdaCalendar:
    case model::AppPage::PdaWorldClock:
    case model::AppPage::PdaRebind:
        show_page(model::AppPage::PdaHub);
        break;
    case model::AppPage::Calculator:
        if (model_.pda_path() == "__from_pda__") {
            model_.set_pda_path("");
            show_page(model::AppPage::PdaHub);
        } else {
            show_page(model::AppPage::ChannelMenu);
        }
        break;
    case model::AppPage::DictionaryEntry:
        show_page(model::AppPage::DictionaryLookup);
        break;
    case model::AppPage::DictionaryLanguages:
    case model::AppPage::DictionaryManage:
    case model::AppPage::DictionaryFlashcards:
    case model::AppPage::DictionaryLookup:
        show_page(model::AppPage::DictionaryHub);
        break;
    case model::AppPage::DictionaryHub:
        show_page(model::AppPage::ChannelMenu);
        break;
    case model::AppPage::Brightness:
    case model::AppPage::DimTime:
    case model::AppPage::Language:
    case model::AppPage::SoundMenu:
    case model::AppPage::PowerMenu:
        show_page(model::AppPage::ConfigMenu);
        break;
    case model::AppPage::PdaHub:
        // PDA is both a main-menu channel and a Tools entry; return to whichever.
        if (model_.current_channel().kind == model::ChannelKind::PdaFill) {
            show_page(model::AppPage::ChannelGrid);
        } else {
            show_page(model::AppPage::ChannelMenu);
        }
        break;
    case model::AppPage::ClockSubMenu:
        show_page(model::AppPage::ClockFace);
        break;
    case model::AppPage::ClockWorld:
        show_page(model::AppPage::ClockSubMenu);
        break;
    case model::AppPage::Timer:
        if (model_.current_channel().kind == model::ChannelKind::ClockFill) {
            show_page(model::AppPage::ClockSubMenu);
        } else {
            show_page(model::AppPage::ChannelMenu);
        }
        break;
    case model::AppPage::Chronometer:
        show_page(chrono_return_);
        break;
    case model::AppPage::ClockFace:
    case model::AppPage::ChargeFace:
    case model::AppPage::Camera:
    case model::AppPage::Gallery:
        show_page(model::AppPage::ChannelGrid);
        break;
    case model::AppPage::Matrix:
        show_page(model::AppPage::ChannelMenu);
        break;
    case model::AppPage::AudioBypass:
    case model::AppPage::GuitarChords:
        show_page(model::AppPage::MultimediaMenu);
        break;
    case model::AppPage::MultimediaMenu:
        show_page(model::AppPage::ChannelGrid);
        break;
    case model::AppPage::AiMenu:
        show_page(model::AppPage::ChannelGrid);
        break;
    case model::AppPage::AiCode:
    case model::AppPage::AiChat:
    case model::AppPage::AiVision:
    case model::AppPage::AiModels:
    case model::AppPage::AiSettings:
        show_page(model::AppPage::AiMenu);
        break;
    case model::AppPage::AiRamNote:
    case model::AppPage::AiPowerAuth:
        show_page(model::AppPage::AiSettings);
        break;
    case model::AppPage::AiCodeProject:
        show_page(model::AppPage::AiCode);
        break;
    case model::AppPage::AiCodeEditor:
    case model::AppPage::AiCodeRun:
        show_page(model::AppPage::AiCodeProject);
        break;
    case model::AppPage::Flashlight:
    case model::AppPage::Keys:
    case model::AppPage::Counter:
    case model::AppPage::Metronome:
    case model::AppPage::AudioAnalyzer:
    case model::AppPage::QrScan:
    case model::AppPage::Motion:
    case model::AppPage::SystemInfo:
        show_page(model::AppPage::ChannelMenu);
        break;
    case model::AppPage::Level:
        // Level is both a main-menu channel and a Tools entry; return to whichever.
        if (model_.current_channel().kind == model::ChannelKind::LevelFill) {
            show_page(model::AppPage::ChannelGrid);
        } else {
            show_page(model::AppPage::ChannelMenu);
        }
        break;
    case model::AppPage::Weather:
        // Weather is a main-menu channel only.
        show_page(model::AppPage::ChannelGrid);
        break;
    case model::AppPage::WeatherSettings:
        show_page(model::AppPage::Weather);
        break;
    case model::AppPage::CameraSettings:
        show_page(model::AppPage::Camera);
        break;
    case model::AppPage::ToolRun:
    case model::AppPage::ToolPrompt: {
        // Captured-nets list opened from Kvxgotchi: Esc / key 4 resume the paused
        // session instead of dropping to the tool menu.
        if (model_.active_tool_id() == model::ToolId::CheckHandshakes &&
            model_.tool_param().rfind("from:gotchi", 0) == 0) {
            open_tool(model::ToolId::WifiKvxgotchi, "resume");
            return;
        }
        // IR Learn is a wizard: Esc walks back one step instead of jumping out.
        if (model_.active_tool_id() == model::ToolId::IrLearn) {
            const std::string& p = model_.tool_param();
            const std::string stage = p.substr(0, p.find(':'));
            if (stage == "namebtn") {
                open_tool(model::ToolId::IrLearn, "confirm");
                return;
            }
            if (stage == "confirm" || stage == "listen" || stage == "finish") {
                open_tool(model::ToolId::IrLearn, "");  // back to the Learn menu
                return;
            }
            // stage == "" (Learn menu): fall through to leave the tool.
        }
        // World Radios: Esc walks back one stage.
        if (model_.active_tool_id() == model::ToolId::WorldRadio) {
            const std::string& p = model_.tool_param();
            const std::string stage = p.substr(0, p.find(':'));
            if (stage == "qname" || stage == "qplace" || stage == "qtag" || stage == "countries") {
                open_tool(model::ToolId::WorldRadio, "search");
                return;
            }
            if (stage == "results") {
                const std::string& mode = platform::world_radio_session().results_mode;
                if (mode == "country") {
                    open_tool(model::ToolId::WorldRadio, "countries");
                    return;
                }
                if (mode == "geo") {
                    open_tool(model::ToolId::WorldRadio, "globe");
                    return;
                }
                open_tool(model::ToolId::WorldRadio, "search");
                return;
            }
            if (stage == "search" || stage == "globe" || stage == "fav" || stage == "settings") {
                open_tool(model::ToolId::WorldRadio, "home");
                return;
            }
            if (!stage.empty() && stage != "home") {
                open_tool(model::ToolId::WorldRadio, "home");
                return;
            }
            platform::world_radio_leave();
        }
        // Files browser: Esc walks up the tree instead of leaving the tool.
        if (model_.active_tool_id() == model::ToolId::FilesBrowser) {
            const std::string& p = model_.tool_param();
            const auto colon = p.find(':');
            const std::string stage = colon == std::string::npos ? p : p.substr(0, colon);
            std::string arg = colon == std::string::npos ? std::string() : p.substr(colon + 1);
            // dorename / paste may carry "|extra" — strip it for path walk.
            const auto bar = arg.find('|');
            if (bar != std::string::npos) arg = arg.substr(0, bar);

            auto parent_rel = [](const std::string& rel) -> std::string {
                if (rel.empty()) return {};
                const auto slash = rel.find_last_of('/');
                if (slash == std::string::npos) return {};
                return rel.substr(0, slash);
            };
            auto split_root_rel = [](const std::string& a, std::string& root, std::string& rel) {
                root.clear();
                rel.clear();
                if (a.empty()) return false;
                const auto c = a.find(':');
                if (c == std::string::npos) {
                    root = a;
                    return true;
                }
                root = a.substr(0, c);
                rel = a.substr(c + 1);
                return !root.empty();
            };
            auto join_root_rel = [](const std::string& root, const std::string& rel) {
                if (rel.empty()) return root;
                return root + ":" + rel;
            };

            if (stage.empty() || stage == "roots") {
                // Root list — leave the tool (fall through).
            } else if (stage == "browse") {
                std::string root, rel;
                if (split_root_rel(arg, root, rel)) {
                    if (!rel.empty()) {
                        open_tool(model::ToolId::FilesBrowser, "browse:" + join_root_rel(root, parent_rel(rel)));
                        return;
                    }
                    open_tool(model::ToolId::FilesBrowser, "");
                    return;
                }
            } else if (stage == "preview" || stage == "file" || stage == "edit" || stage == "rename" ||
                       stage == "dorename" || stage == "confirmdel" || stage == "dodel" || stage == "props" ||
                       stage == "paste" || stage == "sheet" || stage == "sheetedit") {
                std::string root, rel;
                if (split_root_rel(arg, root, rel)) {
                    open_tool(model::ToolId::FilesBrowser,
                              "browse:" + join_root_rel(root, stage == "paste" ? rel : parent_rel(rel)));
                    return;
                }
            }
        }
        // Elements: Esc from an element card returns to the periodic table, not out of the tool.
        if (model_.active_tool_id() == model::ToolId::Elements) {
            const std::string& p = model_.tool_param();
            const std::string stage = p.substr(0, p.find(':'));
            if (stage == "detail") {
                open_tool(model::ToolId::Elements, "");  // back to the table
                return;
            }
            // table ("") or list: fall through to leave the tool.
        }
        // Pocket CVSS: Esc from any sub-screen returns to the tool's home menu.
        if (model_.active_tool_id() == model::ToolId::PocketCvss) {
            const std::string& p = model_.tool_param();
            const std::string stage = p.substr(0, p.find(':'));
            if (!stage.empty()) {
                open_tool(model::ToolId::PocketCvss, "");  // back to the home menu
                return;
            }
            // home (""): fall through to leave the tool.
        }
        // Discovery library: Esc / key 4 from map or list-detail → sheet;
        // detail opened from the map returns to that map highlight.
        if (model_.active_tool_id() == model::ToolId::DiscoveredNetworks ||
            model_.active_tool_id() == model::ToolId::DiscoveredDevices) {
            const std::string& p = model_.tool_param();
            const std::string stage = p.substr(0, p.find(':'));
            if (stage == "mapdetail") {
                const auto colon = p.find(':');
                const std::string id = colon == std::string::npos ? std::string{} : p.substr(colon + 1);
                open_tool(model_.active_tool_id(), id.empty() ? "map:" : ("map:" + id));
                return;
            }
            if (stage == "map" || stage == "detail") {
                open_tool(model_.active_tool_id(), "");
                return;
            }
        }
        // Nested tool steps store stage in tool_param; Esc returns to the channel tool menu
        // (or Tools / Discovery), not the previous sub-step.
        if (model_.current_channel().kind == model::ChannelKind::DiscoveryFill) {
            show_page(model::AppPage::Discovery);
        } else if (model_.current_channel().kind == model::ChannelKind::ToolsFill) {
            show_page(model::AppPage::ChannelMenu);
        } else {
            show_page(model::AppPage::ToolMenu);
        }
        break;
    }
    case model::AppPage::ToolMenu:
    case model::AppPage::Discovery:
    case model::AppPage::Search:
        show_page(model::AppPage::ChannelGrid);
        break;
    case model::AppPage::ShortcutCapture:
    case model::AppPage::ShortcutPick:
    case model::AppPage::ShortcutList:
        show_page(model::AppPage::ShortcutMenu);
        break;
    case model::AppPage::ShortcutMenu:
    case model::AppPage::HomeLayout:
        show_page(model::AppPage::ConfigMenu);
        break;
    case model::AppPage::HomeLayoutTable:
        show_page(model::AppPage::HomeLayout);
        break;
    case model::AppPage::CodecMenu:
    case model::AppPage::EngCalcMenu:
    case model::AppPage::Passgen:
    case model::AppPage::TotpMenu:
    case model::AppPage::ComboMenu:
    case model::AppPage::QrMenu:
    case model::AppPage::BarcodeMenu:
        show_page(model::AppPage::ChannelMenu);
        break;
    case model::AppPage::ConfigMenu:
    case model::AppPage::ChannelMenu:
    case model::AppPage::Placeholder:
        show_page(model::AppPage::ChannelGrid);
        break;
    default:
        show_page(model::AppPage::ChannelGrid);
        break;
    }
}

int BaseViewModel::channel_index() const {
    return model_.channel_index();
}

void BaseViewModel::set_channel_index(int index) {
    model_.set_channel_index(index);
    channel_index_subject_.set(model_.channel_index());
}

void BaseViewModel::move_channel(int delta) {
    const int count = static_cast<int>(model::kChannelCount);
    int next = (model_.channel_index() + delta) % count;
    if (next < 0) next += count;
    set_channel_index(next);
}

void BaseViewModel::open_selected_channel() {
    const auto& ch = model_.current_channel();
    switch (ch.kind) {
    case model::ChannelKind::ToolsFill:
        show_page(model::AppPage::ChannelMenu);
        break;
    case model::ChannelKind::MultimediaFill:
        show_page(model::AppPage::MultimediaMenu);
        break;
    case model::ChannelKind::AiFill:
        show_page(model::AppPage::AiMenu);
        break;
    case model::ChannelKind::ConfigFill:
        show_page(model::AppPage::ConfigMenu);
        break;
    case model::ChannelKind::ClockFill:
        show_page(model::AppPage::ClockFace);
        break;
    case model::ChannelKind::ChargeFill:
        show_page(model::AppPage::ChargeFace);
        break;
    case model::ChannelKind::CameraFill:
        show_page(model::AppPage::Camera);
        break;
    case model::ChannelKind::GalleryFill:
        show_page(model::AppPage::Gallery);
        break;
    case model::ChannelKind::ChannelFill:
        open_tool_menu();
        break;
    case model::ChannelKind::DiscoveryFill:
        model_.set_discovery_filter("");
        open_discovery();
        break;
    case model::ChannelKind::LevelFill:
        show_page(model::AppPage::Level);
        break;
    case model::ChannelKind::WeatherFill:
        show_page(model::AppPage::Weather);
        break;
    case model::ChannelKind::PdaFill:
        open_pda_hub();
        break;
    case model::ChannelKind::ComingSoon:
    case model::ChannelKind::UseStock:
        show_page(model::AppPage::Placeholder);
        break;
    }
}

void BaseViewModel::open_tool_menu() {
    show_page(model::AppPage::ToolMenu);
}

void BaseViewModel::open_tool(model::ToolId id, std::string param) {
    if (id == model::ToolId::Calculator) {
        open_calculator();
        return;
    }
    if (id == model::ToolId::Dictionary) {
        open_dictionary();
        return;
    }
    // Tool screens all use ToolRun/ToolPrompt. ScreenManager skips a rebuild when the
    // AppPage enum is unchanged, so nested tool→tool opens (NFC Classic… → Dict, etc.)
    // must bounce between ToolRun and ToolPrompt to force a new screen.
    const auto prev = model_.current_page();
    model_.set_active_tool_id(id);
    model_.set_tool_param(std::move(param));
    if (prev == model::AppPage::ToolRun) {
        show_page(model::AppPage::ToolPrompt);
        return;
    }
    if (prev == model::AppPage::ToolPrompt) {
        show_page(model::AppPage::ToolRun);
        return;
    }
    show_page(model::AppPage::ToolRun);
}

void BaseViewModel::open_discovery() {
    show_page(model::AppPage::Discovery);
}

void BaseViewModel::open_search() {
    show_page(model::AppPage::Search);
}

void BaseViewModel::open_shortcut_menu() {
    show_page(model::AppPage::ShortcutMenu);
}

void BaseViewModel::open_shortcut_list() {
    show_page(model::AppPage::ShortcutList);
}

void BaseViewModel::begin_shortcut_bind(bool hold, std::string launch_id) {
    model_.set_shortcut_bind_hold(hold);
    if (!launch_id.empty() && model::find_launch_target(launch_id)) {
        choose_shortcut_target(std::move(launch_id));
        return;
    }
    model_.set_shortcut_bind_target("");
    show_page(model::AppPage::ShortcutPick);
}

model::HomeLayout& BaseViewModel::home_layout() {
    return home_layout_;
}

const model::HomeLayout& BaseViewModel::home_layout() const {
    return home_layout_;
}

void BaseViewModel::reload_home_layout_if_changed() {
    const auto fresh = model::HomeLayout::load();
    if (!home_layout_.file_present && !fresh.file_present) return;
    if (home_layout_.file_present && fresh.file_present &&
        home_layout_.mtime_ns == fresh.mtime_ns) {
        return;
    }
    home_layout_ = fresh;
    home_draft_ = home_layout_;
    if (!home_boot_applied_) {
        home_page_ = home_layout_.boot_absolute_page();
        home_slot_ = 0;
        home_boot_applied_ = true;
    }
    ensure_home_cursor_valid();
}

void BaseViewModel::commit_home_layout() {
    home_layout_.normalize();
    home_layout_.save();
    home_layout_ = model::HomeLayout::load();
    home_draft_ = home_layout_;
    ensure_home_cursor_valid();
}

void BaseViewModel::reset_home_layout() {
    home_layout_ = model::HomeLayout::catalog_default();
    home_layout_.file_present = true;
    home_layout_.save();
    home_layout_ = model::HomeLayout::load();
    home_draft_ = home_layout_;
    home_page_ = home_layout_.absolute_page_for_channel_page(0);
    home_slot_ = 0;
    ensure_home_cursor_valid();
    go_home();
}

void BaseViewModel::open_home_layout() {
    home_draft_ = home_layout_;
    if (!home_draft_.file_present) {
        home_draft_ = model::HomeLayout::catalog_default();
        home_draft_.file_present = true;
    }
    show_page(model::AppPage::HomeLayout);
}

void BaseViewModel::open_home_layout_table() {
    show_page(model::AppPage::HomeLayoutTable);
}

void BaseViewModel::set_home_cursor(int page, int slot) {
    home_page_ = page;
    home_slot_ = slot;
    ensure_home_cursor_valid();
}

void BaseViewModel::ensure_home_cursor_valid() {
    const auto& L = home_rearrange_ ? home_draft_ : home_layout_;
    const int pages = std::max(1, L.total_page_count());
    if (home_page_ < 0) home_page_ = 0;
    if (home_page_ >= pages) home_page_ = pages - 1;
    const int slots = std::max(1, L.slots());
    if (home_slot_ < 0) home_slot_ = 0;
    if (home_slot_ >= slots) home_slot_ = slots - 1;

    // Keep the cursor on a live tile (favorites count or visible channels on page).
    const int ch_page = L.channel_page_for(home_page_);
    if (ch_page < 0) {
        if (!L.favorites.empty()) {
            home_slot_ = std::min(home_slot_, static_cast<int>(L.favorites.size()) - 1);
        } else {
            home_slot_ = 0;
        }
    } else {
        const auto vis = L.visible_channel_ids();
        const int base = ch_page * slots;
        const int live = std::max(0, static_cast<int>(vis.size()) - base);
        if (live > 0) home_slot_ = std::min(home_slot_, live - 1);
        else home_slot_ = 0;
    }

    const int cat = home_selected_catalog_index();
    if (cat >= 0) set_channel_index(cat);

    // Persist last channel page when on a channel page and not rearranging.
    if (!home_rearrange_ && L.file_present) {
        if (ch_page >= 0 && home_layout_.last_page != ch_page) {
            home_layout_.last_page = ch_page;
            home_layout_.save();
            home_layout_.mtime_ns = model::HomeLayout::load().mtime_ns;
        }
    }
}

bool BaseViewModel::home_on_favorites_page() const {
    const auto& L = home_rearrange_ ? home_draft_ : home_layout_;
    return L.channel_page_for(home_page_) < 0;
}

std::string BaseViewModel::home_selected_launch_id() const {
    const auto& L = home_rearrange_ ? home_draft_ : home_layout_;
    const int ch_page = L.channel_page_for(home_page_);
    if (ch_page < 0) {
        if (home_slot_ >= 0 && home_slot_ < static_cast<int>(L.favorites.size())) {
            return L.favorites[static_cast<size_t>(home_slot_)];
        }
        return {};
    }
    const auto visible = L.visible_channel_ids();
    const size_t idx = static_cast<size_t>(ch_page * L.slots() + home_slot_);
    if (idx >= visible.size()) return {};
    return model::HomeLayout::channel_launch_id(visible[idx]);
}

int BaseViewModel::home_selected_catalog_index() const {
    const auto& L = home_rearrange_ ? home_draft_ : home_layout_;
    const int ch_page = L.channel_page_for(home_page_);
    if (ch_page < 0) return -1;
    const auto visible = L.visible_channel_ids();
    const size_t idx = static_cast<size_t>(ch_page * L.slots() + home_slot_);
    if (idx >= visible.size()) return -1;
    return model::HomeLayout::catalog_index(visible[idx]);
}

void BaseViewModel::begin_home_rearrange(bool pickup_selected) {
    (void)pickup_selected;
    // Remember the channel page so enabling Favorites does not dump the user on
    // an empty Favorites page.
    const int prev_abs = home_page_;
    const int prev_ch = home_layout_.file_present ? home_layout_.channel_page_for(prev_abs)
                                                  : prev_abs;
    home_draft_ = home_layout_;
    if (!home_draft_.file_present) {
        home_draft_ = model::HomeLayout::catalog_default();
        home_draft_.file_present = true;
    }
    home_rearrange_snapshot_ = home_draft_;
    home_rearrange_ = true;
    // Stay on a channel page (or keep Favorites if we were already there with pins).
    if (prev_ch < 0 && !home_draft_.favorites.empty()) {
        home_page_ = 0;
    } else {
        home_page_ = home_draft_.absolute_page_for_channel_page(std::max(0, prev_ch));
    }
    ensure_home_cursor_valid();
}

void BaseViewModel::request_home_rearrange(bool pickup_selected) {
    if (home_rearrange_listener_) home_rearrange_listener_(pickup_selected);
    else begin_home_rearrange(pickup_selected);
}

void BaseViewModel::cancel_home_rearrange() {
    if (!home_rearrange_) return;
    home_draft_ = home_rearrange_snapshot_;
    home_rearrange_ = false;
    ensure_home_cursor_valid();
}

bool BaseViewModel::confirm_home_rearrange() {
    if (!home_rearrange_) return false;
    home_layout_ = home_draft_;
    home_layout_.file_present = true;
    home_layout_.save();
    home_layout_ = model::HomeLayout::load();
    home_draft_ = home_layout_;
    home_rearrange_ = false;
    ensure_home_cursor_valid();
    return true;
}

model::HomeLayout& BaseViewModel::home_draft() {
    return home_draft_;
}

const model::HomeLayout& BaseViewModel::home_draft() const {
    return home_draft_;
}

void BaseViewModel::choose_shortcut_target(std::string id) {
    model_.set_shortcut_bind_target(std::move(id));
    show_page(model::AppPage::ShortcutCapture);
}

bool BaseViewModel::commit_shortcut(uint32_t key) {
    if (model_.shortcut_bind_target().empty()) return false;
    model_.set_shortcut(key, model_.shortcut_bind_hold(), model_.shortcut_bind_target());
    model_.save_user_config();
    show_page(model::AppPage::ShortcutMenu);
    return true;
}

void BaseViewModel::remove_shortcut(uint32_t key, bool hold) {
    model_.set_shortcut(key, hold, "");
    model_.save_user_config();
    show_page(model::AppPage::ConfigMenu);
    show_page(model::AppPage::ShortcutMenu);
}

void BaseViewModel::clear_shortcuts() {
    model_.clear_shortcuts();
    model_.save_user_config();
    show_page(model::AppPage::ConfigMenu);
    show_page(model::AppPage::ShortcutMenu);
}

bool BaseViewModel::launch_target_id(const std::string& id) {
    const auto* target = model::find_launch_target(id);
    if (!target) return false;
    if (target->channel_index >= 0) set_channel_index(target->channel_index);
    switch (target->kind) {
    case model::LaunchKind::Channel:
        open_selected_channel();
        break;
    case model::LaunchKind::Tool:
        open_tool(target->tool);
        break;
    case model::LaunchKind::Page:
        if (target->page == model::AppPage::ColorPicker) {
            auto which = model::ColorTarget::Primary;
            if (target->aux == 1) which = model::ColorTarget::Accent;
            else if (target->aux == 2) which = model::ColorTarget::Background;
            open_color_picker(which);
        } else if (target->page == model::AppPage::Calculator) {
            open_calculator();
        } else if (target->page == model::AppPage::EngCalcWork) {
            open_standalone_eng_calc(target->aux);
        } else if (target->page == model::AppPage::PdaHub) {
            open_pda_hub();
        } else {
            show_page(target->page);
        }
        break;
    }
    return true;
}

void BaseViewModel::remember_search(const std::string& id) {
    model_.push_recent_search(id);
    model_.save_user_config();
}

model::ToolId BaseViewModel::active_tool_id() const {
    return model_.active_tool_id();
}

const std::string& BaseViewModel::tool_param() const {
    return model_.tool_param();
}

const std::string& BaseViewModel::discovery_filter() const {
    return model_.discovery_filter();
}

void BaseViewModel::set_discovery_filter(std::string value) {
    model_.set_discovery_filter(std::move(value));
}

int BaseViewModel::menu_index() const {
    return model_.menu_index();
}

void BaseViewModel::set_menu_index(int index) {
    model_.set_menu_index(index);
    menu_index_subject_.set(model_.menu_index());
}

void BaseViewModel::move_menu(int delta) {
    set_menu_index(model_.menu_index() + delta);
}

int BaseViewModel::menu_cursor(const std::string& key) const {
    const auto it = menu_cursors_.find(key);
    return it == menu_cursors_.end() ? 0 : it->second;
}

void BaseViewModel::set_menu_cursor(const std::string& key, int index) {
    if (key.empty()) return;
    menu_cursors_[key] = index < 0 ? 0 : index;
}

void BaseViewModel::open_codec_menu() {
    show_page(model::AppPage::CodecMenu);
}

void BaseViewModel::open_codec_op(int op) {
    model_.set_codec_op(op);
    model_.set_work_input("");
    model_.set_work_output("");
    show_page(model::AppPage::CodecWork);
}

void BaseViewModel::open_eng_calc_menu() {
    model_.set_eng_calc_group(-1);
    show_page(model::AppPage::EngCalcMenu);
}

void BaseViewModel::open_eng_calc_group(int group) {
    model_.set_eng_calc_group(group);
    show_page(model::AppPage::EngCalcGroup);
}

void BaseViewModel::open_eng_calc_op(int op) {
    model_.set_eng_calc_op(op);
    // EngCalcScreen restores last input from ~/.config/kvxputerzero/calc/.
    model_.set_work_input("");
    model_.set_work_output("");
    show_page(model::AppPage::EngCalcWork);
}

void BaseViewModel::open_standalone_eng_calc(int op) {
    model_.set_eng_calc_group(-1);
    open_eng_calc_op(op);
}

void BaseViewModel::open_life_counter(int game) {
    model_.set_eng_calc_op(game);
    show_page(model::AppPage::LifeCounter);
}

void BaseViewModel::open_timer() {
    show_page(model::AppPage::Timer);
}

void BaseViewModel::open_chronometer(model::AppPage return_to) {
    chrono_return_ = return_to;
    show_page(model::AppPage::Chronometer);
}

void BaseViewModel::open_clock_world() {
    show_page(model::AppPage::ClockWorld);
}

void BaseViewModel::open_matrix() {
    show_page(model::AppPage::Matrix);
}

void BaseViewModel::open_flashlight() {
    show_page(model::AppPage::Flashlight);
}

void BaseViewModel::open_keys() {
    show_page(model::AppPage::Keys);
}

void BaseViewModel::open_counter() {
    show_page(model::AppPage::Counter);
}

void BaseViewModel::open_guitar_chords() {
    show_page(model::AppPage::GuitarChords);
}

void BaseViewModel::open_audio_bypass() {
    show_page(model::AppPage::AudioBypass);
}

void BaseViewModel::open_metronome() {
    show_page(model::AppPage::Metronome);
}

void BaseViewModel::open_audio() {
    show_page(model::AppPage::AudioAnalyzer);
}

void BaseViewModel::open_qr_scan() {
    show_page(model::AppPage::QrScan);
}

void BaseViewModel::open_level() {
    show_page(model::AppPage::Level);
}

void BaseViewModel::open_weather() {
    show_page(model::AppPage::Weather);
}

void BaseViewModel::open_weather_settings() {
    show_page(model::AppPage::WeatherSettings);
}

void BaseViewModel::open_motion() {
    show_page(model::AppPage::Motion);
}

void BaseViewModel::open_system_info() {
    show_page(model::AppPage::SystemInfo);
}

void BaseViewModel::open_config_menu() {
    show_page(model::AppPage::ConfigMenu);
}

void BaseViewModel::open_color_picker(model::ColorTarget target) {
    model_.set_color_target(target);
    show_page(model::AppPage::ColorPicker);
}

void BaseViewModel::open_color_hex() {
    char buf[16];
    uint32_t rgb = model_.pri_color();
    if (model_.color_target() == model::ColorTarget::Accent) {
        rgb = model_.sec_color();
    } else if (model_.color_target() == model::ColorTarget::Background) {
        rgb = model_.bg_color();
    }
    std::snprintf(buf, sizeof(buf), "%06X", rgb & 0xFFFFFFu);
    model_.set_work_input(buf);
    model_.set_work_output("");
    show_page(model::AppPage::ColorHex);
}

void BaseViewModel::open_about() {
    show_page(model::AppPage::About);
}

void BaseViewModel::reset_colors() {
    model_.reset_colors();
    pri_color_subject_.set(static_cast<int>(model_.pri_color()));
    sec_color_subject_.set(static_cast<int>(model_.sec_color()));
    bg_color_subject_.set(static_cast<int>(model_.bg_color()));
    persist_theme();
}

void BaseViewModel::open_passgen() {
    show_page(model::AppPage::Passgen);
}

void BaseViewModel::open_totp_menu() {
    show_page(model::AppPage::TotpMenu);
}

void BaseViewModel::open_totp_show() {
    show_page(model::AppPage::TotpShow);
}

void BaseViewModel::open_totp_add() {
    model_.set_work_input("");
    model_.set_work_output("");
    show_page(model::AppPage::TotpAdd);
}

void BaseViewModel::open_totp_help() {
    show_page(model::AppPage::TotpHelp);
}

void BaseViewModel::open_combo_menu() {
    show_page(model::AppPage::ComboMenu);
}

void BaseViewModel::open_combo_work() {
    model_.set_work_input("");
    model_.set_work_output("");
    show_page(model::AppPage::ComboWork);
}

void BaseViewModel::open_combo_help() {
    show_page(model::AppPage::ComboHelp);
}

void BaseViewModel::open_qr_menu() {
    show_page(model::AppPage::QrMenu);
}

void BaseViewModel::open_qr_custom() {
    model_.set_work_input("");
    model_.set_work_output("");
    show_page(model::AppPage::QrCustom);
}

void BaseViewModel::open_qr_save() {
    model_.set_work_input("");
    model_.set_work_output("");
    show_page(model::AppPage::QrSave);
}

void BaseViewModel::open_qr_pix() {
    model_.set_work_input("");
    model_.set_work_output("");
    show_page(model::AppPage::QrPix);
}

void BaseViewModel::open_qr_remove() {
    show_page(model::AppPage::QrRemove);
}

void BaseViewModel::open_qr_view() {
    show_page(model::AppPage::QrView);
}

void BaseViewModel::open_qr_useful_links() {
    show_page(model::AppPage::QrUsefulLinks);
}

void BaseViewModel::open_barcode_menu() {
    show_page(model::AppPage::BarcodeMenu);
}

void BaseViewModel::open_barcode_work(int type) {
    model_.set_barcode_type(type);
    model_.set_work_input("");
    model_.set_work_output("");
    show_page(model::AppPage::BarcodeWork);
}

void BaseViewModel::open_barcode_view() {
    show_page(model::AppPage::BarcodeView);
}

void BaseViewModel::open_pda_hub() {
    model_.set_work_output("");
    show_page(model::AppPage::PdaHub);
}

void BaseViewModel::open_pda_channel(int channel) {
    switch (channel) {
    case 0:
        open_pda_list(model::PdaKind::Notes);
        break;
    case 1:
        open_pda_list(model::PdaKind::Memos);
        break;
    case 2:
        open_pda_list(model::PdaKind::Todo);
        break;
    case 3:
        open_pda_calendar();
        break;
    case 4:
        open_pda_list(model::PdaKind::Contacts);
        break;
    case 5:
        open_pda_list(model::PdaKind::Alarms);
        break;
    case 6:
        open_pda_world_clock();
        break;
    case 7:
        open_pda_stock_calc();
        break;
    default:
        break;
    }
}

void BaseViewModel::open_pda_list(model::PdaKind kind) {
    model_.set_pda_kind(kind);
    model_.set_pda_item_index(0);
    show_page(model::AppPage::PdaList);
}

void BaseViewModel::open_pda_edit(model::PdaEditMode mode, bool multiline) {
    model_.set_pda_edit_mode(mode);
    model_.set_pda_multiline(multiline);
    show_page(model::AppPage::PdaEdit);
}

void BaseViewModel::open_pda_view() {
    show_page(model::AppPage::PdaView);
}

void BaseViewModel::open_pda_calendar() {
    const std::time_t now_t = std::time(nullptr);
    std::tm now{};
#if defined(_WIN32)
    localtime_s(&now, &now_t);
#else
    localtime_r(&now_t, &now);
#endif
    int y = now.tm_year + 1900;
    int m = now.tm_mon + 1;
    int d = now.tm_mday;
    if (y < 2000) {
        y = 2025;
        m = 1;
        d = 1;
    }
    model_.set_cal_date(y, m, d);
    show_page(model::AppPage::PdaCalendar);
}

void BaseViewModel::open_pda_day() {
    show_page(model::AppPage::PdaDay);
}

void BaseViewModel::open_pda_world_clock() {
    show_page(model::AppPage::PdaWorldClock);
}

void BaseViewModel::open_pda_rebind() {
    model_.set_work_output("");
    show_page(model::AppPage::PdaRebind);
}

void BaseViewModel::open_pda_stock_calc() {
    model_.set_pda_path("__from_pda__");
    show_page(model::AppPage::Calculator);
}

void BaseViewModel::open_calculator() {
    model_.set_pda_path("");
    show_page(model::AppPage::Calculator);
}

void BaseViewModel::open_dictionary() {
    const std::string key =
        "page:" + std::to_string(static_cast<int>(model::AppPage::DictionaryHub)) + ":" + tr("Dictionary");
    set_menu_cursor(key, 0); // Search Word autoselected
    show_page(model::AppPage::DictionaryHub);
}

void BaseViewModel::open_dictionary_lookup() {
    show_page(model::AppPage::DictionaryLookup);
}

void BaseViewModel::open_dictionary_entry(const std::string& word) {
    model_.set_work_output(word);
    show_page(model::AppPage::DictionaryEntry);
}

void BaseViewModel::open_dictionary_languages() {
    show_page(model::AppPage::DictionaryManage);
}

void BaseViewModel::open_dictionary_manage() {
    show_page(model::AppPage::DictionaryManage);
}

void BaseViewModel::open_dictionary_flashcards() {
    show_page(model::AppPage::DictionaryFlashcards);
}

void BaseViewModel::open_brightness() {
    show_page(model::AppPage::Brightness);
}

void BaseViewModel::open_dim_time() {
    show_page(model::AppPage::DimTime);
}

void BaseViewModel::open_sound_menu() {
    show_page(model::AppPage::SoundMenu);
}

void BaseViewModel::open_power_menu() {
    show_page(model::AppPage::PowerMenu);
}

void BaseViewModel::persist_pda_config() {
    model_.save_user_config();
}

void BaseViewModel::set_qr_view_data(std::vector<uint8_t> modules, int size, std::string payload) {
    model_.set_glyph_kind(model::GlyphKind::Qr);
    model_.set_glyph_payload(std::move(payload));
    model_.set_glyph_invert(true);
    model_.set_qr_modules(std::move(modules), size);
}

void BaseViewModel::set_barcode_view_data(std::string bits, std::string label, std::string payload) {
    model_.set_glyph_kind(model::GlyphKind::Barcode);
    model_.set_glyph_payload(std::move(payload));
    model_.set_glyph_bits(std::move(bits));
    model_.set_glyph_label(std::move(label));
    model_.set_glyph_invert(true);
}

model::ColorTarget BaseViewModel::color_target() const {
    return model_.color_target();
}

uint32_t BaseViewModel::pri_color() const {
    return model_.pri_color();
}

uint32_t BaseViewModel::sec_color() const {
    return model_.sec_color();
}

uint32_t BaseViewModel::bg_color() const {
    return model_.bg_color();
}

void BaseViewModel::set_pri_color(uint32_t rgb) {
    model_.set_pri_color(rgb);
    pri_color_subject_.set(static_cast<int>(model_.pri_color()));
}

void BaseViewModel::set_sec_color(uint32_t rgb) {
    model_.set_sec_color(rgb);
    sec_color_subject_.set(static_cast<int>(model_.sec_color()));
}

void BaseViewModel::set_bg_color(uint32_t rgb) {
    model_.set_bg_color(rgb);
    bg_color_subject_.set(static_cast<int>(model_.bg_color()));
}

void BaseViewModel::persist_theme() {
    model_.save_user_config();
}

int BaseViewModel::codec_op() const {
    return model_.codec_op();
}

int BaseViewModel::eng_calc_op() const {
    return model_.eng_calc_op();
}

int BaseViewModel::eng_calc_group() const {
    return model_.eng_calc_group();
}

int BaseViewModel::timer_seconds() const {
    return model_.timer_seconds();
}

void BaseViewModel::set_timer_seconds(int seconds) {
    model_.set_timer_seconds(seconds);
}

const std::string& BaseViewModel::work_input() const {
    return model_.work_input();
}

void BaseViewModel::set_work_input(std::string value) {
    model_.set_work_input(std::move(value));
}

const std::string& BaseViewModel::work_output() const {
    return model_.work_output();
}

void BaseViewModel::set_work_output(std::string value) {
    model_.set_work_output(std::move(value));
}

int BaseViewModel::barcode_type() const {
    return model_.barcode_type();
}

model::GlyphKind BaseViewModel::glyph_kind() const {
    return model_.glyph_kind();
}

const std::string& BaseViewModel::glyph_payload() const {
    return model_.glyph_payload();
}

const std::string& BaseViewModel::glyph_bits() const {
    return model_.glyph_bits();
}

const std::string& BaseViewModel::glyph_label() const {
    return model_.glyph_label();
}

bool BaseViewModel::glyph_invert() const {
    return model_.glyph_invert();
}

void BaseViewModel::set_glyph_invert(bool invert) {
    model_.set_glyph_invert(invert);
}

const std::vector<uint8_t>& BaseViewModel::qr_modules() const {
    return model_.qr_modules();
}

int BaseViewModel::qr_size() const {
    return model_.qr_size();
}

int BaseViewModel::totp_index() const {
    return model_.totp_index();
}

void BaseViewModel::set_totp_index(int index) {
    model_.set_totp_index(index);
}

const model::ChannelDesc& BaseViewModel::current_channel() const {
    return model_.current_channel();
}

model::BaseModel& BaseViewModel::model() {
    return model_;
}

void BaseViewModel::request_quit() {
    quit_requested_subject_.set(true);
}

void BaseViewModel::show_apple_page() {
    go_home();
}

void BaseViewModel::show_butter_page() {
    go_home();
}

void BaseViewModel::toggle_page() {
    go_home();
}

void BaseViewModel::increment_counter() {}

void BaseViewModel::decrement_counter() {}

void BaseViewModel::toggle_bold_text() {
    bold_text_subject_.toggle();
}

void BaseViewModel::toggle_info() {
    info_visible_subject_.toggle();
}

void BaseViewModel::publish_all() {
    title_subject_.set(model_.app_title());
    dark_mode_subject_.set(model_.dark_mode());
    current_page_subject_.set(page_to_int(model_.current_page()));
    channel_index_subject_.set(model_.channel_index());
    menu_index_subject_.set(model_.menu_index());
    pri_color_subject_.set(static_cast<int>(model_.pri_color()));
    sec_color_subject_.set(static_cast<int>(model_.sec_color()));
    bg_color_subject_.set(static_cast<int>(model_.bg_color()));
}

} // namespace viewmodel

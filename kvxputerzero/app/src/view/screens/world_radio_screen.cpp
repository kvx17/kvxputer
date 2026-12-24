#include "world_radio_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "audio.h"
#include "device_status.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "radio_player.h"
#include "theme.h"
#include "ui_const.h"
#include "world_radio_session.h"

#include "tool_registry.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>

#include "../../platform/world_land_mask.inc"
#include "../../platform/world_capitals.inc"

namespace screen {
namespace {

// Content below the in-screen header is ~116px; keep the disc inside that strip.
constexpr int kGlobeW = ui::px(110);
constexpr int kGlobeH = ui::px(110);
constexpr int kGlobeTop = ui::px(20); // below make_header (18px)
constexpr int kRadii[] = {25, 50, 100, 200, 500, 1000};
constexpr int kRadiusCount = 6;
constexpr int kZoomMin = 1;
constexpr int kZoomMax = 8;


uint16_t pack565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

void put_px(uint8_t* d, int stride, int w, int h, int x, int y, uint16_t c) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    reinterpret_cast<uint16_t*>(d + y * stride)[x] = c;
}

// Natural Earth 110m land, 1° equirectangular bit mask (row 0 = north).
bool is_land(double lat, double lon) {
    while (lon < -180.0) lon += 360.0;
    while (lon >= 180.0) lon -= 360.0;
    lat = std::clamp(lat, -89.999, 89.999);
    const int lon_i = std::clamp(static_cast<int>(lon + 180.0), 0, kLandMaskW - 1);
    const int lat_i = std::clamp(static_cast<int>(90.0 - lat), 0, kLandMaskH - 1);
    const int idx = lat_i * kLandMaskW + lon_i;
    return (kLandMask[idx >> 3] & (1u << (idx & 7))) != 0;
}

struct MiniBtn {
    lv_obj_t* box{nullptr};
    lv_obj_t* icon{nullptr};
    lv_obj_t* key{nullptr};
};

struct MiniPlayer {
    app::AssetManager* assets{nullptr};
    viewmodel::BaseViewModel* vm{nullptr};
    lv_obj_t* root{nullptr};
    lv_obj_t* panel{nullptr};
    lv_obj_t* name{nullptr};
    lv_obj_t* detail{nullptr};
    lv_obj_t* state{nullptr};
    lv_obj_t* icy{nullptr};
    lv_obj_t* vol{nullptr};
    MiniBtn prev{};
    MiniBtn play{};
    MiniBtn next{};
    MiniBtn mute{};
    MiniBtn vol_down{};
    MiniBtn vol_up{};
    lv_color_t btn_idle{};
    lv_color_t btn_active{};
    lv_color_t btn_border{};
    MiniBtn* lit{nullptr};
    int lit_ticks{0};
    bool visible{false};
    bool built{false};
};

MiniPlayer& mini() {
    static MiniPlayer m;
    return m;
}

std::string trunc(const std::string& s, size_t n) {
    return i18n::clip(s, n) == s ? s : i18n::clip(s, n - 1) + "…";
}

std::string lower_ascii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void style_mini_btn(MiniBtn& b, bool active) {
    auto& m = mini();
    if (!b.box) return;
    lv_obj_set_style_bg_color(b.box, active ? m.btn_active : m.btn_idle, 0);
    lv_obj_set_style_border_color(b.box, m.btn_border, 0);
    if (b.icon) {
        lv_obj_set_style_text_color(b.icon, active ? m.btn_idle : m.btn_border, 0);
    }
}

void flash_mini_btn(MiniBtn& b) {
    auto& m = mini();
    if (m.lit && m.lit != &b) style_mini_btn(*m.lit, false);
    m.lit = &b;
    m.lit_ticks = 3; // ~750ms at 250ms poll
    style_mini_btn(b, true);
}

void tick_mini_btn_flash() {
    auto& m = mini();
    if (!m.lit || m.lit_ticks <= 0) return;
    if (--m.lit_ticks > 0) return;
    style_mini_btn(*m.lit, false);
    m.lit = nullptr;
}

MiniBtn make_mini_btn(lv_obj_t* parent, const view::KvxTokens& tok, const lv_font_t* icon_font,
                      const lv_font_t* key_font, const char* icon, const char* key_label, int x,
                      int y) {
    MiniBtn b;
    b.box = lv_obj_create(parent);
    lv_obj_remove_style_all(b.box);
    lv_obj_set_size(b.box, ui::px(36), ui::px(28));
    lv_obj_set_pos(b.box, x, y);
    lv_obj_set_style_bg_color(b.box, tok.bar, 0);
    lv_obj_set_style_bg_opa(b.box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b.box, ui::px(3), 0);
    lv_obj_set_style_border_width(b.box, ui::px(1), 0);
    lv_obj_set_style_border_color(b.box, tok.accent, 0);
    lv_obj_clear_flag(b.box, LV_OBJ_FLAG_SCROLLABLE);

    b.icon = lv_label_create(b.box);
    lv_label_set_text(b.icon, icon);
    lv_obj_set_style_text_font(b.icon, icon_font, 0);
    lv_obj_set_style_text_color(b.icon, tok.accent, 0);
    lv_obj_align(b.icon, LV_ALIGN_TOP_MID, 0, ui::px(1));

    b.key = lv_label_create(b.box);
    lv_label_set_text(b.key, key_label);
    lv_obj_set_style_text_font(b.key, key_font, 0);
    lv_obj_set_style_text_color(b.key, tok.ink_dim, 0);
    lv_obj_align(b.key, LV_ALIGN_BOTTOM_MID, 0, 0);
    return b;
}

} // namespace

void world_radio_mini_ensure(app::AssetManager& assets, viewmodel::BaseViewModel& vm) {
    auto& m = mini();
    m.assets = &assets;
    m.vm = &vm;
    if (m.built) return;

    m.root = lv_obj_create(lv_layer_top());
    lv_obj_set_style_base_dir(m.root, LV_BASE_DIR_LTR, 0); // its buttons follow the order of the keys
    lv_obj_remove_style_all(m.root);
    lv_obj_set_size(m.root, view::kScreenWidth, view::kScreenHeight);
    lv_obj_set_style_bg_color(m.root, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(m.root, LV_OPA_60, 0);
    lv_obj_add_flag(m.root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(m.root, LV_OBJ_FLAG_SCROLLABLE);

    const auto tokens = view::make_tokens(vm.pri_color(), vm.sec_color(), vm.bg_color());
    m.btn_idle = tokens.bar;
    m.btn_active = tokens.accent;
    m.btn_border = tokens.accent;

    m.panel = lv_obj_create(m.root);
    lv_obj_remove_style_all(m.panel);
    lv_obj_set_size(m.panel, ui::px(280), ui::px(148));
    lv_obj_center(m.panel);
    lv_obj_set_style_bg_color(m.panel, tokens.surface, 0);
    lv_obj_set_style_bg_opa(m.panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(m.panel, ui::px(6), 0);
    lv_obj_set_style_border_width(m.panel, ui::px(1), 0);
    lv_obj_set_style_border_color(m.panel, tokens.accent, 0);
    lv_obj_set_style_pad_all(m.panel, ui::px(6), 0);
    lv_obj_clear_flag(m.panel, LV_OBJ_FLAG_SCROLLABLE);

    const lv_font_t* font = assets.load_standard_font(12);
    if (!font) font = KVX_FONT(12);
    const lv_font_t* small = assets.load_standard_font(10);
    if (!small) small = font;
    const lv_font_t* icon_font = assets.load_font("Phosphor-Fill.ttf", 12);
    if (!icon_font) icon_font = font;

    auto mk = [&](lv_obj_t*& out, int y, const lv_font_t* f) {
        out = lv_label_create(m.panel);
        lv_obj_set_width(out, ui::px(264));
        lv_label_set_long_mode(out, LV_LABEL_LONG_DOT);
        lv_obj_set_style_base_dir(out, LV_BASE_DIR_AUTO, 0); // translated or a station
        lv_obj_set_style_text_font(out, f, 0);
        lv_obj_set_style_text_color(out, tokens.ink, 0);
        lv_obj_align(out, LV_ALIGN_TOP_LEFT, ui::px(4), y);
        lv_label_set_text(out, "");
    };
    mk(m.name, 0, font);
    mk(m.detail, 16, small);
    mk(m.state, 30, small);
    mk(m.icy, 44, small);
    mk(m.vol, 58, small);

    // Packed 36×28 buttons: 3-across with 8px gaps, centered in 268px content.
    constexpr int kBtn = ui::px(36);
    constexpr int kGap = ui::px(8);
    constexpr int kRowW = 3 * kBtn + 2 * kGap; // 124
    constexpr int kContentW = ui::px(268);
    const int x0 = (kContentW - kRowW) / 2; // ~72
    const int x1 = x0 + kBtn + kGap;
    const int x2 = x1 + kBtn + kGap;
    constexpr int y0 = ui::px(74);
    constexpr int y1 = 108;

    // Transport: W prev · Q/Space play · E next
    m.prev = make_mini_btn(m.panel, tokens, icon_font, small, view::ICON_SKIP_BACK, "W", x0, y0); // i18n-ignore: key
    m.play = make_mini_btn(m.panel, tokens, icon_font, small, view::ICON_PLAY, "Q", x1, y0); // i18n-ignore: key
    m.next = make_mini_btn(m.panel, tokens, icon_font, small, view::ICON_SKIP_FORWARD, "E", x2, y0); // i18n-ignore: key
    // Volume: A mute · S down · D up
    m.mute = make_mini_btn(m.panel, tokens, icon_font, small, view::ICON_SPEAKER, "A", x0, y1); // i18n-ignore: key
    m.vol_down = make_mini_btn(m.panel, tokens, icon_font, small, view::ICON_MINUS, "S", x1, y1); // i18n-ignore: key
    m.vol_up = make_mini_btn(m.panel, tokens, icon_font, small, view::ICON_PLUS, "D", x2, y1); // i18n-ignore: key

    m.built = true;
}

void world_radio_mini_refresh() {
    auto& m = mini();
    if (!m.built || !m.visible) return;
    const auto st = platform::RadioPlayer::instance().status();
    lv_label_set_text(m.name, st.station.name.empty() ? tr("(no station)") : trunc(st.station.name, 40).c_str());
    char detail[128];
    std::snprintf(detail, sizeof(detail), "%s · %s · %d kbps", // i18n-ignore: unit
                  st.station.country.empty() ? "-" : st.station.country.c_str(),
                  st.station.codec.empty() ? "-" : st.station.codec.c_str(), st.station.bitrate);
    lv_label_set_text(m.detail, detail);

    std::string state = tr(platform::radio_play_state_text(st.state));
    if (st.state == platform::RadioPlayState::Error && !st.error.empty()) state += ": " + st.error;
    lv_label_set_text(m.state, state.c_str());
    lv_label_set_text(m.icy, st.icy_title.empty() ? "" : trunc(st.icy_title, 42).c_str());

    platform::OutputLevel level;
    if (platform::get_output_volume(level)) {
        lv_label_set_text(m.vol, level.muted ? tr("Vol muted · Esc close")
                                             : sfmt(tr("Vol %d%% · Esc close"), level.percent).c_str());
    } else {
        lv_label_set_text(m.vol, tr("Vol n/a · Esc close"));
    }

    if (m.play.icon) {
        const bool paused = st.state == platform::RadioPlayState::Paused ||
                            st.state == platform::RadioPlayState::Stopped;
        lv_label_set_text(m.play.icon, paused ? view::ICON_PLAY : view::ICON_STOP);
    }
}

void world_radio_mini_show() {
    auto& m = mini();
    if (!m.built) return;
    m.visible = true;
    lv_obj_remove_flag(m.root, LV_OBJ_FLAG_HIDDEN);
    world_radio_mini_refresh();
}

void world_radio_mini_hide() {
    auto& m = mini();
    if (!m.built) return;
    m.visible = false;
    lv_obj_add_flag(m.root, LV_OBJ_FLAG_HIDDEN);
}

bool world_radio_mini_visible() { return mini().visible; }

bool world_radio_mini_handle_key(uint32_t key) {
    auto& m = mini();
    if (!m.visible) return false;
    auto& player = platform::RadioPlayer::instance();
    if (key == LV_KEY_ESC) {
        world_radio_mini_hide();
        return true;
    }
    // Q / Space = play-pause, W = previous, E = next (A/S/D = mute / vol− / vol+).
    if (key == 'q' || key == 'Q' || key == ' ') {
        flash_mini_btn(m.play);
        player.toggle_pause();
        world_radio_mini_refresh();
        return true;
    }
    if (key == 'w' || key == 'W') {
        flash_mini_btn(m.prev);
        player.previous();
        world_radio_mini_refresh();
        return true;
    }
    if (key == 'e' || key == 'E') {
        flash_mini_btn(m.next);
        player.next();
        world_radio_mini_refresh();
        return true;
    }
    if (key == 'a' || key == 'A') {
        flash_mini_btn(m.mute);
        platform::OutputLevel level;
        platform::toggle_output_mute(level);
        world_radio_mini_refresh();
        return true;
    }
    if (key == 's' || key == 'S') {
        flash_mini_btn(m.vol_down);
        platform::OutputLevel level;
        platform::adjust_output_volume(-5, level);
        world_radio_mini_refresh();
        return true;
    }
    if (key == 'd' || key == 'D') {
        flash_mini_btn(m.vol_up);
        platform::OutputLevel level;
        platform::adjust_output_volume(5, level);
        world_radio_mini_refresh();
        return true;
    }
    if (key == 'f' || key == 'F') {
        // Swallow bare F while overlay open (conflicts with up-nav letter).
        return true;
    }
    if (key == LV_KEY_ENTER) {
        auto st = player.status();
        if (!st.station.uuid.empty()) {
            platform::world_radio_session_ensure();
            auto& sess = platform::world_radio_session();
            platform::world_radio_toggle_favorite(sess.store, st.station);
            world_radio_mini_refresh();
        }
        return true;
    }
    if (key == LV_KEY_BACKSPACE || key == 8) {
        player.stop();
        world_radio_mini_refresh();
        return true;
    }
    return true; // consume while open
}

void world_radio_mini_shutdown() {
    world_radio_mini_hide();
    auto& m = mini();
    if (m.root) {
        lv_obj_delete(m.root);
        m = MiniPlayer{};
    }
}

WorldRadioScreen::WorldRadioScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets,
                                   WorldRadioMode mode)
    : KvxScreen(view_model, assets), mode_(mode) {
    platform::world_radio_session_ensure();
    world_radio_mini_ensure(assets, view_model);
    platform::world_radio_set_mini_hide_hook(+[]() { world_radio_mini_hide(); });
    init();
}

WorldRadioScreen::~WorldRadioScreen() {
    cancel_ = true;
    if (poll_) {
        lv_timer_delete(poll_);
        poll_ = nullptr;
    }
    if (worker_.joinable()) worker_.join();
    if (draw_buf_) {
        lv_draw_buf_destroy(draw_buf_);
        draw_buf_ = nullptr;
    }
}

void WorldRadioScreen::on_shown() {
    poll_ = lv_timer_create(poll_cb, 250, this);
    if (mode_ == WorldRadioMode::Results) {
        auto& sess = platform::world_radio_session();
        if (sess.need_search) {
            sess.need_search = false;
            sess.results_loading = true;
            const std::string mode = sess.results_mode;
            const std::string query = sess.results_query;
            const std::string title = sess.results_title;
            const std::string snap = sess.globe_snap_name;
            start_search_worker(
                [mode, query, snap](std::string& err) {
                    auto& s = platform::world_radio_session();
                    auto opts = platform::world_radio_search_opts(s.store.settings, 0);
                    if (mode == "name") return platform::radio_search_name(query, opts, err);
                    if (mode == "place") return platform::radio_search_place(query, opts, err);
                    if (mode == "tag") return platform::radio_search_tag(query, opts, err);
                    if (mode == "country") return platform::radio_search_countrycode(query, opts, err);
                    if (mode == "geo") {
                        auto list =
                            platform::radio_search_geo(s.globe_lat, s.globe_lon, s.globe_radius_km, opts, err);
                        // Capitals often lack dense geo tags — fall back to place name.
                        if (list.empty() && !snap.empty()) {
                            err.clear();
                            list = platform::radio_search_place(snap, opts, err);
                        }
                        return list;
                    }
                    err = "bad mode"; // i18n-ignore: error
                    return std::vector<platform::RadioStation>{};
                },
                title.empty() ? tr("Results") : title);
        }
    } else if (mode_ == WorldRadioMode::Countries) {
        auto& sess = platform::world_radio_session();
        if (sess.need_countries || sess.countries.empty()) {
            sess.need_countries = false;
            start_countries_worker();
        }
    }
}

void WorldRadioScreen::poll_cb(lv_timer_t* t) {
    auto* self = static_cast<WorldRadioScreen*>(lv_timer_get_user_data(t));
    if (self) self->on_poll();
}

void WorldRadioScreen::tick_loading_anim() {
    if (!loading_label_) return;
    static const char* frames[] = {"|", "/", "-", "\\"};
    ++loading_tick_;
    lv_label_set_text(loading_label_, frames[loading_tick_ % 4]);
}

void WorldRadioScreen::on_poll() {
    platform::RadioPlayer::instance().poll();
    apply_pending_results();
    apply_pending_countries();
    tick_loading_anim();
    if (world_radio_mini_visible()) {
        world_radio_mini_refresh();
        tick_mini_btn_flash();
    }
}

void WorldRadioScreen::build() {
    filter_input_ = nullptr;
    loading_label_ = nullptr;
    text_entry_ = false;
    platform::set_text_entry(false);
    country_index_.clear();

    font_ = assets().load_standard_font(12);
    if (!font_) font_ = KVX_FONT(12);
    icon_font_ = assets().load_font("Phosphor-Fill.ttf", 14);
    if (!icon_font_) icon_font_ = font_;

    switch (mode_) {
    case WorldRadioMode::Home:
        build_home();
        break;
    case WorldRadioMode::Results:
        build_results();
        break;
    case WorldRadioMode::Countries:
        build_countries();
        break;
    case WorldRadioMode::Globe:
        build_globe();
        break;
    case WorldRadioMode::Favorites:
        build_favorites();
        break;
    case WorldRadioMode::Settings:
        build_settings();
        break;
    }
}

std::string WorldRadioScreen::station_detail(const platform::RadioStation& s) const {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%s · %s · %d", s.countrycode.empty() ? s.country.c_str() : s.countrycode.c_str(),
                  s.codec.c_str(), s.bitrate);
    return buf;
}

void WorldRadioScreen::build_home() {
    make_header(content(), tr("World Radios"));
    list_ = view::make_list(content(), ui::px(18));
    const auto tok = tokens();
    struct Item {
        const char* label;
        const char* icon;
        const char* stage;
    };
    const Item items[] = {
        {tr("Search"), view::ICON_CH_DISCOVERY, "search"},
        {tr("Globe"), view::ICON_PDA_WORLD, "globe"},
        {tr("Favorites"), view::ICON_BADGE_STAR, "fav"},
        {tr("Settings"), view::ICON_CH_CONFIG, "settings"},
    };
    const char* blurbs[] = {tr("Stations by name, place or tag"), tr("Pick a country on the globe"),
                            tr("Saved and recent stations"), tr("Player, volume and data")};
    rows_.clear();
    const lv_font_t* big_icon = ui::kLarge ? assets().load_font("Phosphor-Fill.ttf", 36) : nullptr;
    const lv_font_t* tile_font = ui::kLarge ? assets().load_standard_font(16) : nullptr;
    const lv_font_t* blurb_font = ui::kLarge ? assets().load_standard_font(11) : nullptr;
    if (ui::kLarge) {
        // Large: the same rows (keys and taps unchanged) laid out as a 2x2 grid of big tiles.
        lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_style_pad_column(list_, 8, 0);
        lv_obj_set_style_pad_row(list_, 8, 0);
        lv_obj_update_layout(list_);
    }
    const int cw = lv_obj_get_content_width(list_), ch = lv_obj_get_content_height(list_);
    int n = 0;
    for (const auto& it : items) {
        auto* row = view::make_list_row(list_, it.label, it.icon, ui::kLarge && tile_font ? tile_font : font_,
                                        ui::kLarge && big_icon ? big_icon : icon_font_, tok);
        if (ui::kLarge) {
            lv_obj_set_size(row, (cw - 8) / 2, (ch - 8) / 2);
            lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_row(row, 10, 0);
            lv_obj_set_style_pad_left(row, 0, 0);
            auto* blurb = lv_label_create(row);
            if (blurb_font) lv_obj_set_style_text_font(blurb, blurb_font, 0);
            lv_obj_set_style_text_color(blurb, tok.ink, 0); // readable on idle and selected tiles
            lv_obj_set_style_text_opa(blurb, LV_OPA_70, 0);
            lv_label_set_text(blurb, blurbs[n]);
        }
        rows_.push_back(row);
        ++n;
    }
    selected_ = 0;
    refresh_list_selection();
    // Title
    // BaseModel title is set by ScreenManager from tool — leave it.
}

void WorldRadioScreen::build_results() {
    auto& sess = platform::world_radio_session();
    make_header(content(), sess.results_title.empty() ? tr("Results") : trunc(sess.results_title, 22).c_str());
    list_ = view::make_list(content(), ui::px(18));

    const auto tok = tokens();
    rows_.clear();
    loading_label_ = nullptr;
    if (sess.results_loading || sess.need_search) {
        rows_.push_back(
            view::make_list_row(list_, tr("Searching…"), view::ICON_BADGE_SOON, font_, icon_font_, tok));
        loading_label_ = lv_label_create(content());
        lv_label_set_text(loading_label_, "|");
        lv_obj_set_style_text_font(loading_label_, font_, 0);
        lv_obj_set_style_text_color(loading_label_, tok.accent, 0);
        lv_obj_align(loading_label_, LV_ALIGN_BOTTOM_MID, 0, -ui::px(2));
    } else if (sess.results.empty()) {
        rows_.push_back(view::make_list_row(list_, tr("(no stations)"), view::ICON_INFO, font_, icon_font_, tok));
    } else {
        for (const auto& s : sess.results) {
            auto* row = view::make_list_row(list_, trunc(s.name, 28).c_str(), view::ICON_CH_FM, font_,
                                           icon_font_, tok, 0, station_detail(s).c_str(), font_);
            rows_.push_back(row);
        }
        if (sess.results_has_more) {
            rows_.push_back(view::make_list_row(list_, tr("More…"), view::ICON_PLUS, font_, icon_font_, tok));
        }
    }
    selected_ = 0;
    refresh_list_selection();
}

void WorldRadioScreen::build_countries() {
    auto& sess = platform::world_radio_session();
    make_header(content(), tr("Countries"));
    const auto tok = tokens();

    filter_input_ = view::make_line_input(content(), tok, font_, view::kScreenWidth - ui::px(8));
    view::set_placeholder(filter_input_, tr("Filter countries"));
    lv_textarea_set_text(filter_input_, sess.country_filter.c_str());
    lv_obj_align(filter_input_, LV_ALIGN_TOP_MID, 0, ui::px(20));
    platform::set_text_entry(true);
    text_entry_ = true;

    list_ = view::make_list(content(), ui::px(42));
    rebuild_countries_list();
}

void WorldRadioScreen::refresh_countries_filter() {
    auto& sess = platform::world_radio_session();
    if (!list_ || sess.countries.empty() || sess.countries_loading) {
        rebuild_countries_list();
        return;
    }
    filter_countries_index();
    // Keep the fixed row pool when we still have matches; otherwise rebuild status UI.
    if (country_index_.empty() || !countries_virtual_ ||
        static_cast<int>(rows_.size()) != 5) {
        rebuild_countries_list();
        return;
    }
    selected_ = 0;
    paint_countries_window();
}

void WorldRadioScreen::filter_countries_index() {
    auto& sess = platform::world_radio_session();
    country_index_.clear();
    if (sess.countries.empty()) return;

    // Rebuild search keys once when countries arrive (or size drifted).
    if (sess.country_search_keys.size() != sess.countries.size()) {
        sess.country_search_keys.clear();
        sess.country_search_keys.reserve(sess.countries.size());
        for (const auto& c : sess.countries) {
            sess.country_search_keys.push_back(lower_ascii(c.name) + '\n' + lower_ascii(c.iso2));
        }
    }

    const std::string filter = lower_ascii(sess.country_filter);
    country_index_.reserve(sess.countries.size());
    for (int i = 0; i < static_cast<int>(sess.countries.size()); ++i) {
        if (!filter.empty()) {
            const auto& key = sess.country_search_keys[static_cast<size_t>(i)];
            if (key.find(filter) == std::string::npos) continue;
        }
        country_index_.push_back(i);
    }
}

int WorldRadioScreen::countries_nav_count() const {
    if (mode_ == WorldRadioMode::Countries && countries_virtual_ && !country_index_.empty()) {
        return static_cast<int>(country_index_.size());
    }
    return static_cast<int>(rows_.size());
}

void WorldRadioScreen::paint_countries_window() {
    auto& sess = platform::world_radio_session();
    if (!countries_virtual_ || rows_.empty()) {
        refresh_list_selection();
        return;
    }
    const auto tok = tokens();
    const int n = static_cast<int>(country_index_.size());
    if (n <= 0) {
        // Single "(no matches)" / status row already in rows_.
        refresh_list_selection();
        return;
    }

    constexpr int kVisible = ui::kLarge ? 12 : 5;
    if (selected_ < 0) selected_ = 0;
    if (selected_ >= n) selected_ = n - 1;
    if (n <= kVisible) country_window_ = 0;
    else country_window_ = std::clamp(selected_ - kVisible / 2, 0, n - kVisible);

    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        auto* row = rows_[static_cast<size_t>(i)];
        if (!row) continue;
        const int idx = country_window_ + i;
        if (idx < 0 || idx >= n || i >= kVisible) {
            lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(row, LV_OBJ_FLAG_HIDDEN);
        const int ci = country_index_[static_cast<size_t>(idx)];
        const auto& c = sess.countries[static_cast<size_t>(ci)];
        // Children: icon, name (static), detail (static)
        if (lv_obj_t* name = lv_obj_get_child(row, 1)) {
            view::set_label_text(name, trunc(c.name, 28).c_str());
        }
        if (lv_obj_t* det = lv_obj_get_child(row, 2)) {
            char detail[32];
            std::snprintf(detail, sizeof(detail), "%s · %d", c.iso2.c_str(), c.stationcount);
            lv_label_set_text(det, detail);
        }
        view::apply_row_state(row, idx == selected_, tok);
    }
}

void WorldRadioScreen::rebuild_countries_list() {
    auto& sess = platform::world_radio_session();
    if (!list_) return;
    while (lv_obj_get_child_count(list_) > 0) {
        lv_obj_delete(lv_obj_get_child(list_, 0));
    }
    rows_.clear();
    country_index_.clear();
    countries_virtual_ = false;
    country_window_ = 0;
    loading_label_ = nullptr;
    const auto tok = tokens();

    if (sess.countries_loading || (sess.countries.empty() && sess.countries_error.empty())) {
        rows_.push_back(
            view::make_list_row(list_, tr("Loading countries…"), view::ICON_BADGE_SOON, font_, icon_font_, tok));
        loading_label_ = lv_label_create(content());
        lv_label_set_text(loading_label_, "|");
        lv_obj_set_style_text_font(loading_label_, font_, 0);
        lv_obj_set_style_text_color(loading_label_, tok.accent, 0);
        lv_obj_align(loading_label_, LV_ALIGN_BOTTOM_MID, 0, -ui::px(2));
        selected_ = 0;
        refresh_list_selection();
        return;
    }
    if (sess.countries.empty()) {
        const char* msg = sess.countries_error.empty() ? tr("(no countries)") : sess.countries_error.c_str();
        rows_.push_back(view::make_list_row(list_, trunc(msg, 36).c_str(), view::ICON_INFO, font_,
                                           icon_font_, tok));
        selected_ = 0;
        refresh_list_selection();
        return;
    }

    filter_countries_index();
    if (country_index_.empty()) {
        rows_.push_back(
            view::make_list_row(list_, tr("(no matches)"), view::ICON_INFO, font_, icon_font_, tok));
        selected_ = 0;
        refresh_list_selection();
        return;
    }

    // Fixed pool — filter only repaints labels, never recreates hundreds of rows.
    constexpr int kVisible = ui::kLarge ? 12 : 5;
    countries_virtual_ = true;
    for (int i = 0; i < kVisible; ++i) {
        rows_.push_back(view::make_list_row(list_, "", view::ICON_PDA_WORLD, font_, icon_font_, tok, 0,
                                           "  ·  ", font_));
    }
    if (selected_ >= static_cast<int>(country_index_.size())) selected_ = 0;
    paint_countries_window();
}

void WorldRadioScreen::build_globe() {
    auto& sess = platform::world_radio_session();
    make_header(content(), tr("Globe"));
    canvas_ = lv_canvas_create(content());
    draw_buf_ = lv_draw_buf_create(kGlobeW, kGlobeH, LV_COLOR_FORMAT_RGB565, 0);
    if (draw_buf_) {
        lv_canvas_set_draw_buf(canvas_, draw_buf_);
        lv_obj_set_size(canvas_, kGlobeW, kGlobeH);
        // Top-left under the content header — never overlap the status/title bars.
        lv_obj_align(canvas_, LV_ALIGN_TOP_LEFT, ui::px(2), kGlobeTop);
    }
    globe_info_ = lv_label_create(content());
    lv_obj_set_width(globe_info_, ui::px(196));
    lv_label_set_long_mode(globe_info_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(globe_info_, font_, 0);
    lv_obj_set_style_text_color(globe_info_, tokens().ink, 0);
    lv_obj_align(globe_info_, LV_ALIGN_TOP_LEFT, kGlobeW + ui::px(8), kGlobeTop + ui::px(4));
    snap_to_capital();
    draw_globe();
    (void)sess;
}

void WorldRadioScreen::draw_globe() {
    auto& sess = platform::world_radio_session();
    if (!draw_buf_ || !canvas_) return;
    uint8_t* data = draw_buf_->data;
    const int stride = static_cast<int>(draw_buf_->header.stride);
    const uint16_t ocean = pack565(20, 60, 120);
    const uint16_t land = pack565(40, 120, 50);
    const uint16_t edge = pack565(180, 180, 200);
    const uint16_t cross = pack565(255, 220, 40);
    const uint16_t capital = pack565(255, 90, 60);
    // Rx(+lat) on the view axis maps the crosshair to geographic -lat; negate so
    // sess.globe_lat/lon match what the disc shows (Buenos Aires stays in the south).
    const double lat0 = -sess.globe_lat * M_PI / 180.0;
    const double lon0 = sess.globe_lon * M_PI / 180.0;
    const double cx = (kGlobeW - 1) * 0.5;
    const double cy = (kGlobeH - 1) * 0.5;
    const double R = std::min(cx, cy) - 1.0;
    const double zoom = static_cast<double>(std::clamp(sess.globe_zoom, kZoomMin, kZoomMax));

    for (int y = 0; y < kGlobeH; ++y) {
        for (int x = 0; x < kGlobeW; ++x) {
            // Zoom narrows the spherical cap shown in the disc.
            const double nx = ((x - cx) / R) / zoom;
            const double ny = ((cy - y) / R) / zoom;
            const double rr = nx * nx + ny * ny;
            if (rr > 1.0) {
                put_px(data, stride, kGlobeW, kGlobeH, x, y, pack565(0, 0, 0));
                continue;
            }
            const double nz = std::sqrt(std::max(0.0, 1.0 - rr));
            const double x1 = nx;
            const double y1 = ny * std::cos(lat0) - nz * std::sin(lat0);
            const double z1 = ny * std::sin(lat0) + nz * std::cos(lat0);
            const double x2 = x1 * std::cos(lon0) + z1 * std::sin(lon0);
            const double z2 = -x1 * std::sin(lon0) + z1 * std::cos(lon0);
            const double lat = std::asin(std::clamp(y1, -1.0, 1.0)) * 180.0 / M_PI;
            const double lon = std::atan2(x2, z2) * 180.0 / M_PI;
            uint16_t c = is_land(lat, lon) ? land : ocean;
            if (rr > 0.92) c = edge;
            put_px(data, stride, kGlobeW, kGlobeH, x, y, c);
        }
    }

    auto project_capital = [&](double lat, double lon, int& ox, int& oy) -> bool {
        const double la = lat * M_PI / 180.0;
        const double lo = lon * M_PI / 180.0;
        const double wx = std::cos(la) * std::sin(lo);
        const double wy = std::sin(la);
        const double wz = std::cos(la) * std::cos(lo);
        // Inverse of draw: Ry(-lon0) then Rx(-lat0).
        const double x1 = wx * std::cos(lon0) - wz * std::sin(lon0);
        const double z1 = wx * std::sin(lon0) + wz * std::cos(lon0);
        const double y1 = wy;
        const double x2 = x1;
        const double y2 = y1 * std::cos(lat0) + z1 * std::sin(lat0);
        const double z2 = -y1 * std::sin(lat0) + z1 * std::cos(lat0);
        if (z2 <= 0.05) return false;
        const double nx = x2 * zoom;
        const double ny = y2 * zoom;
        if (nx * nx + ny * ny > 0.98) return false;
        ox = static_cast<int>(std::lround(cx + nx * R));
        oy = static_cast<int>(std::lround(cy - ny * R));
        return true;
    };
    for (int i = 0; i < platform::capitals::kCapitalCount; ++i) {
        const auto& cap = platform::capitals::kCapitals[i];
        int px = 0, py = 0;
        if (!project_capital(cap.lat, cap.lon, px, py)) continue;
        put_px(data, stride, kGlobeW, kGlobeH, px, py, capital);
        put_px(data, stride, kGlobeW, kGlobeH, px + 1, py, capital);
        put_px(data, stride, kGlobeW, kGlobeH, px, py + 1, capital);
    }

    const int mid_x = static_cast<int>(cx);
    const int mid_y = static_cast<int>(cy);
    for (int i = -6; i <= 6; ++i) {
        put_px(data, stride, kGlobeW, kGlobeH, mid_x + i, mid_y, cross);
        put_px(data, stride, kGlobeW, kGlobeH, mid_x, mid_y + i, cross);
    }
    lv_obj_invalidate(canvas_);

    std::string info = sess.globe_snap_name.empty() ? "" : sess.globe_snap_name + "\n";
    info += i18n::ltr(sfmt("%.2f  %.2f", sess.globe_lat, sess.globe_lon)) + "\n";
    info += sfmt(tr("%dkm  Zoom %dx\nArrows move\n5/6 zoom  -/+ km"), sess.globe_radius_km, sess.globe_zoom);
    if (globe_info_) lv_label_set_text(globe_info_, info.c_str());
}

void WorldRadioScreen::build_favorites() {
    auto& sess = platform::world_radio_session();
    make_header(content(), sess.fav_show_recent ? tr("Recent") : tr("Favorites"));
    list_ = view::make_list(content(), ui::px(18));

    const auto& src = sess.fav_show_recent ? sess.store.recents : sess.store.favorites;
    const auto tok = tokens();
    rows_.clear();
    if (src.empty()) {
        auto* row = view::make_list_row(list_, tr("(empty)"), view::ICON_INFO, font_, icon_font_, tok);
        rows_.push_back(row);
    } else {
        for (const auto& s : src) {
            auto* row = view::make_list_row(list_, trunc(s.name, 28).c_str(), view::ICON_BADGE_STAR, font_,
                                           icon_font_, tok, 0, station_detail(s).c_str(), font_);
            rows_.push_back(row);
        }
    }
    selected_ = 0;
    refresh_list_selection();

    // Background refresh favorites uuids.
    if (!sess.fav_show_recent && !sess.store.favorites.empty()) {
        cancel_ = false;
        if (worker_.joinable()) worker_.join();
        worker_ = std::thread([this]() {
            auto& s = platform::world_radio_session();
            bool changed = false;
            for (auto& st : s.store.favorites) {
                if (cancel_) break;
                std::string err;
                auto fresh = platform::radio_by_uuid(st.uuid, err);
                if (!fresh.uuid.empty()) {
                    st = fresh;
                    changed = true;
                }
            }
            if (changed) platform::world_radio_session_save();
        });
    }
}

void WorldRadioScreen::build_settings() {
    auto& sess = platform::world_radio_session();
    auto& set = sess.store.settings;
    make_header(content(), tr("Settings"));
    list_ = view::make_list(content(), ui::px(18));
    const auto tok = tokens();
    auto add = [&](const std::string& label) {
        rows_.push_back(view::make_list_row(list_, label.c_str(), view::ICON_CH_CONFIG, font_, icon_font_, tok));
    };
    // The saved value stays English; radio-browser reads it too.
    [[maybe_unused]] static const char* const kOrders[] = {NC_("sort", "clickcount"), NC_("sort", "votes"),
                                                           NC_("sort", "name"), NC_("sort", "bitrate")};
    add(sfmt(tr("Sort: %s"), trc("sort", set.order.c_str())));
    add(sfmt(tr("Results: %d"), set.limit));
    add(set.hidebroken ? tr("Hide offline: yes") : tr("Hide offline: no"));
    add(sfmt(tr("Globe radius: %d km"), set.globe_radius_km));
    add(set.resume_last ? tr("Resume last: yes") : tr("Resume last: no"));
    add(sfmt(tr("Sleep: %d min"), set.sleep_minutes));
    selected_ = settings_which_;
    refresh_list_selection();
}

void WorldRadioScreen::refresh_list_selection() {
    if (mode_ == WorldRadioMode::Countries && countries_virtual_ && !country_index_.empty()) {
        paint_countries_window();
        return;
    }
    const auto tok = tokens();
    for (size_t i = 0; i < rows_.size(); ++i) {
        view::apply_row_state(rows_[i], static_cast<int>(i) == selected_, tok);
    }
    if (selected_ >= 0 && selected_ < static_cast<int>(rows_.size()) && rows_[static_cast<size_t>(selected_)]) {
        lv_obj_scroll_to_view(rows_[static_cast<size_t>(selected_)], LV_ANIM_OFF);
    }
}

void WorldRadioScreen::leave_tool() {
    platform::world_radio_leave();
    view_model().go_back();
}

void WorldRadioScreen::toggle_mini_player() {
    if (world_radio_mini_visible()) world_radio_mini_hide();
    else world_radio_mini_show();
}

void WorldRadioScreen::play_result(int index) {
    auto& sess = platform::world_radio_session();
    std::vector<platform::RadioStation> list;
    if (mode_ == WorldRadioMode::Results) {
        list = sess.results;
    } else if (mode_ == WorldRadioMode::Favorites) {
        list = sess.fav_show_recent ? sess.store.recents : sess.store.favorites;
    }
    if (index < 0 || index >= static_cast<int>(list.size())) return;
    platform::RadioPlayer::instance().play_list(list, index);
    platform::world_radio_add_recent(sess.store, list[static_cast<size_t>(index)]);
    show_toast(tr("Playing…"));
    world_radio_mini_show();
}

void WorldRadioScreen::activate_row() {
    auto& sess = platform::world_radio_session();
    if (mode_ == WorldRadioMode::Home) {
        const char* stages[] = {"search", "globe", "fav", "settings"};
        if (selected_ >= 0 && selected_ < 4) {
            view_model().open_tool(model::ToolId::WorldRadio, stages[selected_]);
        }
        return;
    }
    if (mode_ == WorldRadioMode::Results) {
        if (sess.results_has_more && selected_ == static_cast<int>(sess.results.size())) {
            const int next_off = static_cast<int>(sess.results.size());
            const std::string mode = sess.results_mode;
            const std::string query = sess.results_query;
            sess.pending_append = true;
            start_search_worker(
                [mode, query, next_off](std::string& err) {
                    auto& s = platform::world_radio_session();
                    auto opts = platform::world_radio_search_opts(s.store.settings, next_off);
                    if (mode == "name") return platform::radio_search_name(query, opts, err);
                    if (mode == "place") return platform::radio_search_place(query, opts, err);
                    if (mode == "tag") return platform::radio_search_tag(query, opts, err);
                    if (mode == "country") return platform::radio_search_countrycode(query, opts, err);
                    if (mode == "geo") {
                        return platform::radio_search_geo(s.globe_lat, s.globe_lon, s.globe_radius_km, opts,
                                                         err);
                    }
                    err = "bad mode"; // i18n-ignore: error
                    return std::vector<platform::RadioStation>{};
                },
                sess.results_title);
            return;
        }
        play_result(selected_);
        return;
    }
    if (mode_ == WorldRadioMode::Countries) {
        if (selected_ < 0 || selected_ >= static_cast<int>(country_index_.size())) return;
        const int ci = country_index_[static_cast<size_t>(selected_)];
        if (ci < 0 || ci >= static_cast<int>(sess.countries.size())) return;
        const auto& c = sess.countries[static_cast<size_t>(ci)];
        sess.results_mode = "country";
        sess.results_query = c.iso2;
        sess.results_title = c.name;
        sess.results.clear();
        sess.results_offset = 0;
        sess.results_has_more = false;
        sess.pending_append = false;
        sess.need_search = true;
        sess.results_loading = true;
        view_model().open_tool(model::ToolId::WorldRadio, "results");
        return;
    }
    if (mode_ == WorldRadioMode::Favorites) {
        play_result(selected_);
        return;
    }
    if (mode_ == WorldRadioMode::Settings) {
        cycle_setting(selected_);
        // rebuild
        view_model().open_tool(model::ToolId::WorldRadio, "settings");
        return;
    }
}

void WorldRadioScreen::open_row_menu() {
    auto& sess = platform::world_radio_session();
    std::vector<view::widgets::ContextAction> acts;
    if (mode_ == WorldRadioMode::Results) {
        if (selected_ < 0 || selected_ >= static_cast<int>(sess.results.size())) return;
        const auto station = sess.results[static_cast<size_t>(selected_)];
        const int idx = selected_;
        acts.push_back({tr("Play"), view::ICON_PLAY, [this, idx]() { play_result(idx); }});
        // i18n: max 168 px at 14
        acts.push_back({tr("Add to favorites"), view::ICON_BADGE_STAR, [station]() {
                            auto& s = platform::world_radio_session();
                            if (!platform::world_radio_is_favorite(s.store, station.uuid)) {
                                platform::world_radio_toggle_favorite(s.store, station);
                            }
                        }});
        acts.push_back({tr("Vote"), view::ICON_CHECK, [this, station]() {
                            std::string err;
                            if (platform::radio_vote(station.uuid, err)) show_toast(tr("Voted"));
                            else show_toast(err.empty() ? "Vote failed" : err); // i18n-ignore: error
                        }});
    } else if (mode_ == WorldRadioMode::Favorites) {
        auto& src = sess.fav_show_recent ? sess.store.recents : sess.store.favorites;
        if (selected_ < 0 || selected_ >= static_cast<int>(src.size())) return;
        const auto station = src[static_cast<size_t>(selected_)];
        const int idx = selected_;
        acts.push_back({tr("Play"), view::ICON_PLAY, [this, idx]() { play_result(idx); }});
        if (!sess.fav_show_recent) {
            acts.push_back({tr("Remove"), view::ICON_MINUS,
                            [station]() {
                                auto& s = platform::world_radio_session();
                                if (platform::world_radio_is_favorite(s.store, station.uuid)) {
                                    platform::world_radio_toggle_favorite(s.store, station);
                                }
                            },
                            true});
        } else {
            // i18n: max 168 px at 14
            acts.push_back({tr("Add to favorites"), view::ICON_BADGE_STAR, [station]() {
                                auto& s = platform::world_radio_session();
                                if (!platform::world_radio_is_favorite(s.store, station.uuid)) {
                                    platform::world_radio_toggle_favorite(s.store, station);
                                }
                            }});
        }
    }
    if (!acts.empty()) open_context_menu(tr("Station"), std::move(acts));
}

void WorldRadioScreen::start_search_worker(
    std::function<std::vector<platform::RadioStation>(std::string&)> fn, const std::string& title) {
    auto& sess = platform::world_radio_session();
    const auto st = platform::read_device_status();
    if (!st.wifi_connected && !st.ethernet_connected) {
        sess.results_loading = false;
        show_toast("offline"); // i18n-ignore: error
        return;
    }
    if (!platform::radio_browser_available()) {
        sess.results_loading = false;
        show_toast("curl not installed"); // i18n-ignore: error
        return;
    }
    sess.results_loading = true;
    if (status_label_) lv_label_set_text(status_label_, tr("Searching…"));
    else show_toast(tr("Searching…"));
    cancel_ = false;
    if (worker_.joinable()) worker_.join();
    pending_ready_ = false;
    pending_title_ = title;
    worker_ = std::thread([this, fn, title]() {
        std::string err;
        auto list = fn(err);
        {
            std::lock_guard<std::mutex> lock(mu_);
            pending_ = std::move(list);
            pending_err_ = err;
            pending_title_ = title;
            pending_ready_ = true;
        }
    });
}

void WorldRadioScreen::apply_pending_results() {
    std::vector<platform::RadioStation> list;
    std::string err;
    std::string title;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!pending_ready_) return;
        pending_ready_ = false;
        list = std::move(pending_);
        err = pending_err_;
        title = pending_title_;
    }
    auto& sess = platform::world_radio_session();
    const bool want_append = sess.pending_append;
    sess.pending_append = false;
    sess.results_loading = false;
    if (!err.empty() && list.empty()) {
        show_toast(err);
        if (status_label_) lv_label_set_text(status_label_, err.c_str());
        view_model().open_tool(model::ToolId::WorldRadio, "results");
        return;
    }
    const int fetched = static_cast<int>(list.size());
    if (want_append && !sess.results.empty()) {
        sess.results.insert(sess.results.end(), list.begin(), list.end());
        sess.results_offset += sess.store.settings.limit;
    } else {
        sess.results = std::move(list);
        sess.results_offset = 0;
    }
    sess.results_title = title;
    sess.results_has_more = fetched >= sess.store.settings.limit;
    view_model().open_tool(model::ToolId::WorldRadio, "results");
}

void WorldRadioScreen::start_countries_worker() {
    const auto st = platform::read_device_status();
    if (!st.wifi_connected && !st.ethernet_connected) {
        auto& sess = platform::world_radio_session();
        sess.countries_loading = false;
        sess.countries_error = "offline"; // i18n-ignore: error
        show_toast("offline"); // i18n-ignore: error
        if (mode_ == WorldRadioMode::Countries) {
            view_model().open_tool(model::ToolId::WorldRadio, "countries");
        }
        return;
    }
    if (!platform::radio_browser_available()) {
        auto& sess = platform::world_radio_session();
        sess.countries_loading = false;
        sess.countries_error = "curl not installed"; // i18n-ignore: error
        show_toast("curl not installed"); // i18n-ignore: error
        if (mode_ == WorldRadioMode::Countries) {
            view_model().open_tool(model::ToolId::WorldRadio, "countries");
        }
        return;
    }
    auto& sess = platform::world_radio_session();
    sess.countries_loading = true;
    sess.countries_error.clear();
    show_toast(tr("Loading countries…"));
    cancel_ = false;
    if (worker_.joinable()) worker_.join();
    pending_countries_ready_ = false;
    worker_ = std::thread([this]() {
        std::string err;
        auto list = platform::radio_countries(err);
        {
            std::lock_guard<std::mutex> lock(mu_);
            pending_countries_ = std::move(list);
            pending_countries_err_ = err;
            pending_countries_ready_ = true;
        }
    });
}

void WorldRadioScreen::apply_pending_countries() {
    std::vector<platform::RadioCountry> list;
    std::string err;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!pending_countries_ready_) return;
        pending_countries_ready_ = false;
        list = std::move(pending_countries_);
        err = pending_countries_err_;
    }
    auto& sess = platform::world_radio_session();
    sess.countries_loading = false;
    sess.countries_error = err;
    sess.countries = std::move(list);
    sess.country_search_keys.clear();
    sess.country_search_keys.reserve(sess.countries.size());
    for (const auto& c : sess.countries) {
        sess.country_search_keys.push_back(lower_ascii(c.name) + '\n' + lower_ascii(c.iso2));
    }
    if (!err.empty() && sess.countries.empty()) show_toast(err);
    if (mode_ == WorldRadioMode::Countries) {
        view_model().open_tool(model::ToolId::WorldRadio, "countries");
    }
}

void WorldRadioScreen::snap_to_capital(const std::string& ignore_name) {
    auto& sess = platform::world_radio_session();
    const double zoom = static_cast<double>(std::clamp(sess.globe_zoom, kZoomMin, kZoomMax));
    // Wide magnetic pull so capitals are easy to catch while free-roaming.
    const double snap_deg = std::max(2.5, 8.0 / zoom);
    double best = snap_deg * snap_deg;
    const char* best_name = nullptr;
    float best_lat = 0, best_lon = 0;
    for (int i = 0; i < platform::capitals::kCapitalCount; ++i) {
        const auto& c = platform::capitals::kCapitals[i];
        if (!ignore_name.empty() && ignore_name == c.name) continue;
        const double dlat = sess.globe_lat - c.lat;
        double dlon = sess.globe_lon - c.lon;
        while (dlon > 180) dlon -= 360;
        while (dlon < -180) dlon += 360;
        const double clat = std::cos(sess.globe_lat * M_PI / 180.0);
        const double d2 = dlat * dlat + (dlon * clat) * (dlon * clat);
        if (d2 < best) {
            best = d2;
            best_name = c.name;
            best_lat = c.lat;
            best_lon = c.lon;
        }
    }
    if (best_name) {
        sess.globe_lat = best_lat;
        sess.globe_lon = best_lon;
        sess.globe_snap_name = best_name;
    } else {
        sess.globe_snap_name.clear();
    }
}

void WorldRadioScreen::rotate_globe(int dlat, int dlon) {
    auto& sess = platform::world_radio_session();
    const double zoom = static_cast<double>(std::clamp(sess.globe_zoom, kZoomMin, kZoomMax));
    const double step = std::max(1.0, 4.0 / zoom);
    const std::string prev_snap = sess.globe_snap_name;

    // When locked on a capital, arrows hop to the next capital in that direction.
    if (!prev_snap.empty() && (dlat != 0 || dlon != 0)) {
        const double dir_lat = static_cast<double>(dlat);
        const double dir_lon = static_cast<double>(dlon);
        const double dir_n = std::sqrt(dir_lat * dir_lat + dir_lon * dir_lon);
        double best_score = 1e9;
        const char* best_name = nullptr;
        float best_lat = 0, best_lon = 0;
        for (int i = 0; i < platform::capitals::kCapitalCount; ++i) {
            const auto& c = platform::capitals::kCapitals[i];
            if (prev_snap == c.name) continue;
            double vlat = c.lat - sess.globe_lat;
            double vlon = c.lon - sess.globe_lon;
            while (vlon > 180) vlon -= 360;
            while (vlon < -180) vlon += 360;
            const double clat = std::cos(sess.globe_lat * M_PI / 180.0);
            vlon *= clat;
            const double dist = std::sqrt(vlat * vlat + vlon * vlon);
            if (dist < 0.5 || dist > 75.0) continue;
            const double dot = (vlat * dir_lat + vlon * dir_lon) / (dist * dir_n);
            if (dot < 0.35) continue; // must be roughly ahead
            // Prefer closer capitals still aligned with the move.
            const double score = dist / (0.2 + dot);
            if (score < best_score) {
                best_score = score;
                best_name = c.name;
                best_lat = c.lat;
                best_lon = c.lon;
            }
        }
        if (best_name) {
            sess.globe_lat = best_lat;
            sess.globe_lon = best_lon;
            sess.globe_snap_name = best_name;
            draw_globe();
            return;
        }
    }

    sess.globe_lat = std::clamp(sess.globe_lat + dlat * step, -85.0, 85.0);
    sess.globe_lon += dlon * step;
    while (sess.globe_lon > 180) sess.globe_lon -= 360;
    while (sess.globe_lon < -180) sess.globe_lon += 360;
    // Ignore previous capital for one step so we can leave, then pull to others.
    snap_to_capital(prev_snap);
    draw_globe();
}

void WorldRadioScreen::bump_radius(int dir) {
    auto& sess = platform::world_radio_session();
    int idx = 0;
    for (int i = 0; i < kRadiusCount; ++i) {
        if (kRadii[i] == sess.globe_radius_km) {
            idx = i;
            break;
        }
    }
    idx = std::clamp(idx + dir, 0, kRadiusCount - 1);
    sess.globe_radius_km = kRadii[idx];
    sess.store.settings.globe_radius_km = sess.globe_radius_km;
    platform::world_radio_session_save();
    draw_globe();
}

void WorldRadioScreen::bump_zoom(int dir) {
    auto& sess = platform::world_radio_session();
    sess.globe_zoom = std::clamp(sess.globe_zoom + dir, kZoomMin, kZoomMax);
    snap_to_capital();
    draw_globe();
}

void WorldRadioScreen::run_geo_search() {
    auto& sess = platform::world_radio_session();
    sess.results_mode = "geo";
    sess.results_query.clear();
    sess.pending_append = false;
    sess.results.clear();
    sess.results_offset = 0;
    sess.results_has_more = false;
    // Hand off to Results screen — starting the worker here would be destroyed
    // when open_tool replaces this Globe instance (country search already does this).
    sess.need_search = true;
    sess.results_loading = true;
    sess.results_title =
        sess.globe_snap_name.empty()
            ? sfmt(tr("Near %s %dkm"), i18n::ltr(sfmt("%.1f,%.1f", sess.globe_lat, sess.globe_lon)).c_str(),
                   sess.globe_radius_km)
            : sfmt("%s · %dkm", sess.globe_snap_name.c_str(), sess.globe_radius_km); // i18n-ignore: unit
    view_model().open_tool(model::ToolId::WorldRadio, "results");
}

void WorldRadioScreen::cycle_setting(int which) {
    auto& set = platform::world_radio_session().store.settings;
    switch (which) {
    case 0: {
        const char* orders[] = {"clickcount", "votes", "name", "bitrate"};
        int i = 0;
        for (int n = 0; n < 4; ++n) {
            if (set.order == orders[n]) {
                i = n;
                break;
            }
        }
        set.order = orders[(i + 1) % 4];
        set.reverse = (set.order != "name");
        break;
    }
    case 1:
        set.limit = set.limit == 20 ? 40 : set.limit == 40 ? 80 : 20;
        break;
    case 2:
        set.hidebroken = !set.hidebroken;
        break;
    case 3: {
        int idx = 0;
        for (int i = 0; i < kRadiusCount; ++i) {
            if (kRadii[i] == set.globe_radius_km) {
                idx = i;
                break;
            }
        }
        set.globe_radius_km = kRadii[(idx + 1) % kRadiusCount];
        platform::world_radio_session().globe_radius_km = set.globe_radius_km;
        break;
    }
    case 4:
        set.resume_last = !set.resume_last;
        break;
    case 5: {
        const int sleeps[] = {0, 15, 30, 60, 120};
        int i = 0;
        for (int n = 0; n < 5; ++n) {
            if (set.sleep_minutes == sleeps[n]) {
                i = n;
                break;
            }
        }
        set.sleep_minutes = sleeps[(i + 1) % 5];
        platform::RadioPlayer::instance().set_sleep_minutes(set.sleep_minutes);
        break;
    }
    default:
        break;
    }
    platform::world_radio_session_save();
}

const char* WorldRadioScreen::typing_hint() const {
    // i18n: max 264 px at 11
    if (mode_ == WorldRadioMode::Countries) return tr("Type to filter · Esc back");
    return nullptr;
}

void WorldRadioScreen::go_back() {
    if (mode_ == WorldRadioMode::Countries) {
        platform::set_text_entry(false);
        view_model().open_tool(model::ToolId::WorldRadio, "search");
        return;
    }
    if (mode_ == WorldRadioMode::Results) {
        const auto& mode = platform::world_radio_session().results_mode;
        if (mode == "country") {
            view_model().open_tool(model::ToolId::WorldRadio, "countries");
            return;
        }
        if (mode == "geo") {
            view_model().open_tool(model::ToolId::WorldRadio, "globe");
            return;
        }
        view_model().open_tool(model::ToolId::WorldRadio, "search");
        return;
    }
    if (mode_ == WorldRadioMode::Globe || mode_ == WorldRadioMode::Favorites ||
        mode_ == WorldRadioMode::Settings) {
        view_model().open_tool(model::ToolId::WorldRadio, "home");
        return;
    }
    leave_tool();
}

bool WorldRadioScreen::handle_country_filter_key(uint32_t key) {
    if (mode_ != WorldRadioMode::Countries) return false;
    auto& sess = platform::world_radio_session();
    if (key == LV_KEY_BACKSPACE || key == 8) {
        if (!sess.country_filter.empty()) {
            sess.country_filter.pop_back();
            if (filter_input_) lv_textarea_set_text(filter_input_, sess.country_filter.c_str());
            refresh_countries_filter();
        }
        return true;
    }
    if (key >= 32 && key <= 126) {
        // Skip navigation/media chords that are bare letters on this device.
        if (key == 'f' || key == 'F' || key == 'x' || key == 'X') return false;
        sess.country_filter.push_back(static_cast<char>(key));
        if (filter_input_) lv_textarea_set_text(filter_input_, sess.country_filter.c_str());
        refresh_countries_filter();
        return true;
    }
    return false;
}

std::array<view::widgets::ActionSlot, 5> WorldRadioScreen::nav_actions() {
    using Slot = view::widgets::ActionSlot;
    if (mode_ == WorldRadioMode::Home) {
        return {
            Slot{view::ICON_SIGN_OUT, [this]() { leave_tool(); }},
            Slot{view::ICON_CH_DISCOVERY, [this]() { view_model().open_tool(model::ToolId::WorldRadio, "search"); }},
            Slot{view::ICON_PDA_WORLD, [this]() { view_model().open_tool(model::ToolId::WorldRadio, "globe"); }},
            Slot{view::ICON_BADGE_STAR, [this]() { view_model().open_tool(model::ToolId::WorldRadio, "fav"); }},
            Slot{view::ICON_CH_CONFIG, [this]() { view_model().open_tool(model::ToolId::WorldRadio, "settings"); }},
        };
    }
    if (mode_ == WorldRadioMode::Globe) {
        // Keys 4–8: Home, Zoom−, Zoom+, Search, Player. Radius stays on -/+ keys.
        return {
            Slot{view::ICON_HOUSE, [this]() { view_model().open_tool(model::ToolId::WorldRadio, "home"); }},
            Slot{view::ICON_MINUS, [this]() { bump_zoom(-1); }},
            Slot{view::ICON_PLUS, [this]() { bump_zoom(1); }},
            Slot{view::ICON_CH_DISCOVERY, [this]() { run_geo_search(); }},
            Slot{view::ICON_PLAY, [this]() { toggle_mini_player(); }},
        };
    }
    return {
        Slot{view::ICON_HOUSE, [this]() { view_model().open_tool(model::ToolId::WorldRadio, "home"); }},
        Slot{view::ICON_CARET_UP, [this]() {
                 if (selected_ > 0) {
                     --selected_;
                     refresh_list_selection();
                 }
             }},
        Slot{view::ICON_CHECK, [this]() { activate_row(); }},
        Slot{view::ICON_CARET_DOWN, [this]() {
                 if (selected_ + 1 < countries_nav_count()) {
                     ++selected_;
                     refresh_list_selection();
                 }
             }},
        Slot{view::ICON_PLAY, [this]() { toggle_mini_player(); }},
    };
}

bool WorldRadioScreen::handle_media_key(uint32_t key) {
    auto& player = platform::RadioPlayer::instance();
    if (key == 'q' || key == 'Q') {
        player.toggle_pause();
        world_radio_mini_refresh();
        return true;
    }
    if (key == 'w' || key == 'W') {
        player.previous();
        world_radio_mini_refresh();
        return true;
    }
    if (key == 'e' || key == 'E') {
        player.next();
        world_radio_mini_refresh();
        return true;
    }
    if (key == 'a' || key == 'A') {
        platform::OutputLevel level;
        platform::toggle_output_mute(level);
        world_radio_mini_refresh();
        return true;
    }
    if (key == 's' || key == 'S') {
        platform::OutputLevel level;
        platform::adjust_output_volume(-5, level);
        world_radio_mini_refresh();
        return true;
    }
    if (key == 'd' || key == 'D') {
        platform::OutputLevel level;
        platform::adjust_output_volume(5, level);
        world_radio_mini_refresh();
        return true;
    }
    return false;
}

bool WorldRadioScreen::handle_key(uint32_t key) {
    if (world_radio_mini_visible()) return world_radio_mini_handle_key(key);

    if (key == 'p' || key == 'P') {
        toggle_mini_player();
        return true;
    }
    if (mode_ == WorldRadioMode::Countries && handle_country_filter_key(key)) return true;
    if (mode_ != WorldRadioMode::Countries && handle_media_key(key)) return true;

    if (mode_ == WorldRadioMode::Home) {
        if (key == LV_KEY_ESC) {
            leave_tool();
            return true;
        }
        if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
            if (selected_ > 0) {
                --selected_;
                refresh_list_selection();
            }
            return true;
        }
        if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
            if (selected_ + 1 < static_cast<int>(rows_.size())) {
                ++selected_;
                refresh_list_selection();
            }
            return true;
        }
        if (key == LV_KEY_ENTER || key == ' ' || key == '\n') {
            activate_row();
            return true;
        }
        return KvxScreen::handle_key(key);
    }

    if (mode_ == WorldRadioMode::Globe) {
        if (key == LV_KEY_ESC) {
            go_back();
            return true;
        }
        // Up/Down match map motion (press Up → view moves up / selection south).
        if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
            rotate_globe(-1, 0);
            return true;
        }
        if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
            rotate_globe(1, 0);
            return true;
        }
        if (key == LV_KEY_LEFT || ui::cp_arrow(key, 'z')) {
            rotate_globe(0, -1);
            return true;
        }
        if (key == LV_KEY_RIGHT || ui::cp_arrow(key, 'c')) {
            rotate_globe(0, 1);
            return true;
        }
        // Zoom: bare 5/6 (action bar also wires zoom on those slots).
        if (key == '5') {
            bump_zoom(-1);
            return true;
        }
        if (key == '6') {
            bump_zoom(1);
            return true;
        }
        if (key == '-' || key == '_') {
            bump_radius(-1);
            return true;
        }
        if (key == '+' || key == '=') {
            bump_radius(1);
            return true;
        }
        if (key == ' ') {
            platform::RadioPlayer::instance().toggle_pause();
            world_radio_mini_refresh();
            return true;
        }
        if (key == LV_KEY_ENTER) {
            run_geo_search();
            return true;
        }
        return KvxScreen::handle_key(key);
    }

    if (key == LV_KEY_ESC) {
        go_back();
        return true;
    }
    if (mode_ == WorldRadioMode::Favorites && (key == 'z' || key == 'Z' || key == 'c' || key == 'C')) {
        platform::world_radio_session().fav_show_recent = !platform::world_radio_session().fav_show_recent;
        view_model().open_tool(model::ToolId::WorldRadio, "fav");
        return true;
    }
    if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
        if (selected_ > 0) {
            --selected_;
            refresh_list_selection();
        }
        return true;
    }
    if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
        if (selected_ + 1 < countries_nav_count()) {
            ++selected_;
            refresh_list_selection();
        }
        return true;
    }
    if (key == LV_KEY_ENTER || key == ' ' || key == '\n') {
        activate_row();
        return true;
    }
    if (key == platform::kKeyTab || key == LV_KEY_NEXT) {
        open_row_menu();
        return true;
    }
    return KvxScreen::handle_key(key);
}

} // namespace screen


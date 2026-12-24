#include "mass_storage_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "elevate.h"
#include "sandbox.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace screen {
namespace fs = std::filesystem;
namespace {

using platform::massstorage::Backing;
using platform::massstorage::Kind;
using platform::massstorage::LinkState;

constexpr int kStatusY = ui::px(18);
constexpr int kStatusH = ui::px(14);
constexpr int kBodyY = kStatusY + kStatusH;
constexpr int kBodyH = view::kContentHeight - kBodyY;

int clampi(int v, int lo, int hi) { return std::max(lo, std::min(hi, v)); }
bool is_enter(uint32_t k) { return k == LV_KEY_ENTER || k == '\n' || k == '\r'; }

bool looks_like_image(const std::string& name, bool& is_iso) {
    auto dot = name.rfind('.');
    if (dot == std::string::npos) return false;
    std::string ext = name.substr(dot + 1);
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    is_iso = (ext == "iso");
    return ext == "img" || ext == "iso" || ext == "bin" || ext == "vhd" || ext == "dd" || ext == "raw";
}

// Transient Prereq errors (switch not on Slave yet / controller still coming up)
// just keep the screen waiting; anything else is a real failure to surface.
bool transient_start_error(const std::string& e) {
    std::string s;
    for (char c : e) s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s.find("switch") != std::string::npos || s.find("controller") != std::string::npos ||
           s.find("udc") != std::string::npos || s.find("slave") != std::string::npos;
}

// platform::massstorage names the drives in English for the command line too.
std::string shown_label(const Backing& b) {
    if (b.kind == Kind::Block) return tr(b.label.c_str());
    const std::string name = fs::path(b.path).filename().string();
    return b.kind == Kind::Iso ? i18n::ltr("ISO: " + name) : sfmt(tr("Image: %s"), name.c_str()); // i18n-ignore: name
}

std::string shown_detail(const Backing& b) { // "1.2 GB · read/write"
    static const std::string kDot = " · ";
    const size_t dot = b.detail.rfind(kDot);
    if (dot == std::string::npos) return tr(b.detail.c_str());
    return i18n::join(i18n::ltr(b.detail.substr(0, dot)), kDot.c_str(), tr(b.detail.c_str() + dot + kDot.size()));
}

} // namespace

MassStorageScreen::MassStorageScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    reload_backings();
    load_catalog_embedded();
    start_catalog_refresh();
    init();
}

MassStorageScreen::~MassStorageScreen() {
    cancel_download();
    catalog_gen_++;
    if (catalog_thread_.joinable()) catalog_thread_.detach();
    if (timer_) {
        lv_timer_delete(timer_);
        timer_ = nullptr;
    }
    platform::set_text_entry(false);
    std::string err;
    if (platform::massstorage::status().bound) platform::massstorage::stop(err);
}

void MassStorageScreen::on_shown() { platform::set_text_entry(phase_ == Phase::Edit); }

const char* MassStorageScreen::typing_hint() const {
    // i18n: max 264 px at 11
    return phase_ == Phase::Edit ? tr("Type  ·  Enter ok  ·  Esc cancel") : nullptr;
}

void MassStorageScreen::build() {
    make_header(content(), tr("USB Mass Storage"));
    const auto tok = tokens();
    const lv_font_t* f10 = assets().load_standard_font(10);
    if (!f10) f10 = KVX_FONT(12);

    status_lbl_ = lv_label_create(content());
    lv_obj_set_style_text_font(status_lbl_, f10, 0);
    lv_obj_set_style_text_color(status_lbl_, tok.ink_dim, 0);
    lv_label_set_long_mode(status_lbl_, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(status_lbl_, view::kScreenWidth - ui::px(110));
    lv_obj_set_pos(status_lbl_, ui::px(6), kStatusY + ui::px(1));

    pill_ = view::make_status_pill(content(), "", view::StatusPillKind::Idle, f10, tok);
    view::align(pill_, LV_ALIGN_TOP_RIGHT, -ui::px(4), kStatusY);

    body_ = lv_obj_create(content());
    lv_obj_remove_style_all(body_);
    lv_obj_set_size(body_, view::kScreenWidth, kBodyH);
    lv_obj_set_pos(body_, 0, kBodyY);
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);

    timer_ = lv_timer_create(tick_cb, 250, this);
    rebuild();
    refresh_status();
}

void MassStorageScreen::tick_cb(lv_timer_t* timer) {
    auto* self = static_cast<MassStorageScreen*>(lv_timer_get_user_data(timer));
    if (!self) return;
    self->apply_catalog_refresh();
    if (self->phase_ == Phase::Prereq) {
        self->prereq_tick();
    } else if (self->phase_ == Phase::Active) {
        const auto st = platform::massstorage::status();
        std::string sig = std::to_string(static_cast<int>(st.state)) + (st.bound ? "b" : "-");
        if (sig != self->last_state_sig_) {
            self->last_state_sig_ = sig;
            self->build_active();
        }
    } else if (self->phase_ == Phase::Downloading) {
        self->refresh_download_progress();
        bool done = false;
        bool ok = false;
        std::string err;
        {
            std::lock_guard<std::mutex> lock(self->dl_mu_);
            done = self->dl_done_;
            ok = self->dl_ok_;
            err = self->dl_error_;
        }
        if (done) self->finish_download(ok, err);
    }
    self->refresh_status();
}

// --- selection / discovery -----------------------------------------------------------

bool MassStorageScreen::is_selected(const std::string& path) const {
    return std::find(sel_paths_.begin(), sel_paths_.end(), path) != sel_paths_.end();
}

void MassStorageScreen::reload_backings() {
    backings_ = platform::massstorage::discover();
    for (const auto& p : picked_) {
        const bool present = std::any_of(backings_.begin(), backings_.end(),
                                         [&](const Backing& b) { return b.path == p.path; });
        if (!present) backings_.push_back(p);
    }
    // Drop selections whose backing vanished (e.g. SD removed).
    sel_paths_.erase(std::remove_if(sel_paths_.begin(), sel_paths_.end(),
                                    [&](const std::string& s) {
                                        return !std::any_of(backings_.begin(), backings_.end(),
                                                            [&](const Backing& b) { return b.path == s; });
                                    }),
                     sel_paths_.end());
}

// --- chrome / status -----------------------------------------------------------------

void MassStorageScreen::set_phase(Phase p) {
    phase_ = p;
    sel_ = 0;
    platform::set_text_entry(p == Phase::Edit);
    rebuild();
    rebuild_action_bar();
    refresh_status();
}

void MassStorageScreen::rebuild() {
    if (!body_) return;
    lv_obj_clean(body_);
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);  // phases opt back in as needed
    list_ = nullptr;
    edit_lbl_ = nullptr;
    dl_bar_ = nullptr;
    dl_pct_lbl_ = nullptr;
    dl_detail_lbl_ = nullptr;
    rows_.clear();
    switch (phase_) {
    case Phase::Menu: build_menu(); break;
    case Phase::Prereq: build_prereq(); break;
    case Phase::Active: build_active(); break;
    case Phase::Edit: build_edit(); break;
    case Phase::Browse: build_browse(); break;
    case Phase::CopyTarget: build_copytarget(); break;
    case Phase::Catalog: build_catalog(); break;
    case Phase::ConfirmDl: build_confirm_dl(); break;
    case Phase::Downloading: build_downloading(); break;
    }
}

void MassStorageScreen::show_message(const std::string& text, bool error) {
    message_ = text;
    message_error_ = error;
    message_until_ = lv_tick_get() + (error ? 12000 : 2600);
    // Long or multi-line notes don't fit the one-line status strip (they get
    // clipped and overlap the pill), so surface them in a scrollable popup the
    // user can actually read. Short confirmations stay inline.
    const bool lengthy = i18n::clip(text, 56) != text || text.find('\n') != std::string::npos;
    if (error && lengthy) {
        open_message_panel(text, error);
        message_.clear();  // the panel owns it now; keep the strip uncluttered
    }
    refresh_status();
}

// --- scrollable message popup --------------------------------------------------------

void MassStorageScreen::open_message_panel(const std::string& text, bool error) {
    close_message_panel();
    const auto tok = tokens();
    const lv_font_t* f12 = assets().load_standard_font(12);

    // Child of content() (not body_) so phase rebuilds underneath don't delete it.
    msg_panel_ = lv_obj_create(content());
    lv_obj_remove_style_all(msg_panel_);
    lv_obj_set_size(msg_panel_, view::kScreenWidth, view::kContentHeight - kStatusY);
    lv_obj_set_pos(msg_panel_, 0, kStatusY);
    lv_obj_set_style_bg_color(msg_panel_, tok.surface, 0);
    lv_obj_set_style_bg_opa(msg_panel_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(msg_panel_, ui::px(1), 0);
    lv_obj_set_style_border_color(msg_panel_, error ? lv_color_hex(0xE05050) : tok.accent, 0);
    lv_obj_set_style_radius(msg_panel_, ui::px(4), 0);
    lv_obj_clear_flag(msg_panel_, LV_OBJ_FLAG_SCROLLABLE);

    auto* title = lv_label_create(msg_panel_);
    lv_label_set_text(title, error ? LV_SYMBOL_WARNING "  Error" : tr("Message")); // i18n-ignore: error
    lv_obj_set_style_text_font(title, f12 ? f12 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(title, error ? lv_color_hex(0xE05050) : tok.accent, 0);
    lv_obj_set_pos(title, ui::px(6), ui::px(3));

    const int top = ui::px(18);
    msg_box_ = lv_obj_create(msg_panel_);
    lv_obj_remove_style_all(msg_box_);
    lv_obj_set_size(msg_box_, view::kScreenWidth - ui::px(10), view::kContentHeight - kStatusY - top - ui::px(4));
    lv_obj_set_pos(msg_box_, ui::px(5), top);
    lv_obj_add_flag(msg_box_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(msg_box_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(msg_box_, LV_SCROLLBAR_MODE_AUTO);

    auto* body_lbl = lv_label_create(msg_box_);
    lv_obj_set_style_base_dir(body_lbl, LV_BASE_DIR_AUTO, 0); // English errors, translated notes
    lv_label_set_text(body_lbl, text.c_str());
    lv_obj_set_style_text_font(body_lbl, f12 ? f12 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(body_lbl, tok.ink, 0);
    lv_obj_set_width(body_lbl, view::kScreenWidth - ui::px(18));
    lv_label_set_long_mode(body_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(body_lbl, 0, 0);

    msg_open_ = true;
    rebuild_action_bar();
}

void MassStorageScreen::close_message_panel() {
    const bool was_open = msg_open_;
    if (msg_panel_) {
        lv_obj_delete(msg_panel_);
        msg_panel_ = nullptr;
    }
    msg_box_ = nullptr;
    msg_open_ = false;
    if (was_open) rebuild_action_bar();
}

void MassStorageScreen::msg_scroll(int dy) {
    if (msg_box_) lv_obj_scroll_by(msg_box_, 0, dy, LV_ANIM_ON);
}

void MassStorageScreen::refresh_status() {
    if (!status_lbl_ || !pill_) return;
    const auto tok = tokens();
    const auto st = platform::massstorage::status();

    std::string left;
    if (!message_.empty() && lv_tick_get() < message_until_) {
        left = message_;
        lv_obj_set_style_text_color(status_lbl_, message_error_ ? lv_color_hex(0xE05050) : tok.accent, 0);
    } else {
        message_.clear();
        lv_obj_set_style_text_color(status_lbl_, tok.ink_dim, 0);
        if (phase_ == Phase::Active) left = tr(platform::massstorage::link_state_label(st.state));
        else if (phase_ == Phase::Edit) left = edit_title_;
        else if (phase_ == Phase::Browse) left = tr("Pick a .iso / disk image");
        else if (phase_ == Phase::Catalog) left = tr(catalog_note_.empty() ? N_("ISO list by s0liton") : catalog_note_.c_str());
        else if (phase_ == Phase::ConfirmDl) left = tr("Confirm download");
        else if (phase_ == Phase::Downloading) left = tr("Downloading ISO…");
        else if (phase_ == Phase::Prereq) left = platform::massstorage::usb_switch_on_host()
                                                     ? tr("Enable Slave mode to continue")
                                                     : tr("Connect the cable to the PC");
        else left = tr("Pick what the computer should see");
    }
    view::set_label_text(status_lbl_, left.c_str());

    view::StatusPillKind kind = view::StatusPillKind::Idle;
    const char* pill = NC_("USB", "offline");
    if (st.bound) {
        switch (st.state) {
        case LinkState::Ready: pill = NC_("USB", "mounted"); kind = view::StatusPillKind::Ok; break;
        case LinkState::Handshake: pill = NC_("USB", "linking"); kind = view::StatusPillKind::Busy; break;
        case LinkState::Waiting: pill = NC_("USB", "waiting"); kind = view::StatusPillKind::Busy; break;
        default: pill = NC_("USB", "idle"); break;
        }
    } else if (phase_ == Phase::Prereq) {
        pill = NC_("USB", "setup");
        kind = view::StatusPillKind::Busy;
    } else if (phase_ == Phase::Downloading) {
        pill = NC_("USB", "download");
        kind = view::StatusPillKind::Busy;
    }
    view::set_status_pill(pill_, trc("USB", pill), kind, tok);
    view::align(pill_, LV_ALIGN_TOP_RIGHT, -ui::px(4), kStatusY);
}

// --- shared list ---------------------------------------------------------------------

void MassStorageScreen::build_list(const std::vector<Row>& rows) {
    rows_ = rows;
    const auto tok = tokens();
    const lv_font_t* f12 = assets().load_standard_font(12);
    list_ = lv_obj_create(body_);
    lv_obj_remove_style_all(list_);
    lv_obj_set_size(list_, view::kScreenWidth, kBodyH);
    lv_obj_set_pos(list_, 0, 0);
    lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list_, ui::px(2), 0);
    lv_obj_set_style_pad_top(list_, ui::px(2), 0);
    lv_obj_set_style_pad_bottom(list_, ui::px(2), 0);
    lv_obj_set_style_pad_left(list_, ui::px(6), 0);
    lv_obj_set_style_pad_right(list_, ui::px(6), 0);
    lv_obj_add_flag(list_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(list_, LV_SCROLLBAR_MODE_OFF);
    for (const auto& r : rows_) {
        view::make_list_row(list_, r.text.c_str(), nullptr, f12, nullptr, tok);
    }
    sel_ = rows_.empty() ? 0 : clampi(sel_, 0, static_cast<int>(rows_.size()) - 1);
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        if (lv_obj_t* c = lv_obj_get_child(list_, i)) view::apply_row_state(c, i == sel_, tok);
    }
    if (lv_obj_t* c = lv_obj_get_child(list_, sel_)) lv_obj_scroll_to_view(c, LV_ANIM_OFF);
}

void MassStorageScreen::list_move(int delta) {
    if (rows_.empty() || !list_) return;
    const int n = static_cast<int>(rows_.size());
    const int next = (sel_ + delta + n) % n;
    const auto tok = tokens();
    if (lv_obj_t* c = lv_obj_get_child(list_, sel_)) view::apply_row_state(c, false, tok);
    sel_ = next;
    if (lv_obj_t* c = lv_obj_get_child(list_, sel_)) {
        view::apply_row_state(c, true, tok);
        lv_obj_scroll_to_view(c, LV_ANIM_OFF);
    }
}

void MassStorageScreen::list_enter() {
    if (sel_ < 0 || sel_ >= static_cast<int>(rows_.size())) return;
    auto fn = rows_[static_cast<size_t>(sel_)].enter;
    if (fn) fn();
}

// --- menu ----------------------------------------------------------------------------

std::vector<MassStorageScreen::Row> MassStorageScreen::menu_rows() {
    std::vector<Row> rows;
    for (size_t i = 0; i < backings_.size(); ++i) {
        const auto& b = backings_[i];
        const std::string mark = is_selected(b.path) ? "[*] " : "[ ] ";
        rows.push_back({i18n::join(mark + shown_label(b), "  —  ", shown_detail(b)), [this, i]() { toggle(i); }});
    }
    rows.push_back({tr("+ Create new image..."), [this]() { begin_create_image(); }});
    rows.push_back({tr("+ Mount image / ISO from storage..."), [this]() { enter_browse(); }});
    rows.push_back({tr("+ Download ISO..."), [this]() { begin_download_iso(); }});
    rows.push_back({tr("+ Add files to an image..."), [this]() { begin_add_files(); }});
    rows.push_back({sfmt(tr("Start sharing (%d selected)"), static_cast<int>(sel_paths_.size())),
                    [this]() { start_sharing(); }});
    return rows;
}

void MassStorageScreen::build_menu() {
    copy_mode_ = false;  // any route back to the menu ends a copy flow
    const auto tok = tokens();
    build_list(menu_rows());
    if (backings_.empty()) {
        const lv_font_t* f10 = assets().load_standard_font(10);
        auto* hint = lv_label_create(body_);
        lv_label_set_text(hint, tr("No SD card or images yet. Create or mount one."));
        lv_obj_set_style_text_font(hint, f10 ? f10 : KVX_FONT(12), 0);
        lv_obj_set_style_text_color(hint, tok.ink_dim, 0);
        lv_obj_align(hint, LV_ALIGN_BOTTOM_LEFT, ui::px(8), -ui::px(1));
    }
}

void MassStorageScreen::toggle(size_t index) {
    if (index >= backings_.size()) return;
    const std::string& path = backings_[index].path;
    auto it = std::find(sel_paths_.begin(), sel_paths_.end(), path);
    if (it == sel_paths_.end()) sel_paths_.push_back(path);
    else sel_paths_.erase(it);
    const int keep = sel_;
    build_menu();  // relabels the checkbox + the counter
    sel_ = keep;
    if (lv_obj_t* c = lv_obj_get_child(list_, sel_)) view::apply_row_state(c, true, tokens());
}

void MassStorageScreen::request_delete(size_t index) {
    if (index >= backings_.size()) return;
    const Backing& b = backings_[index];
    if (b.kind == Kind::Block) {  // never delete a real disk
        show_message("Can't delete a disk — only image / ISO files", true); // i18n-ignore: error
        return;
    }
    const std::string name = fs::path(b.path).filename().string();

    // First press on this file arms; two more confirm, then it's gone.
    if (delete_path_ != b.path) {
        delete_path_ = b.path;
        delete_confirm_ = 1;
        show_message(sfmt(tr("Delete %s? (Bksp x2)"), name.c_str()), true);
        return;
    }
    if (delete_confirm_ < 2) {
        delete_confirm_ = 2;
        show_message(sfmt(tr("Really delete %s? (Bksp)"), name.c_str()), true);
        return;
    }

    std::string err;
    const bool ok = platform::massstorage::delete_image(b.path, err);
    // Forget it everywhere so the menu and any selection drop it.
    picked_.erase(std::remove_if(picked_.begin(), picked_.end(),
                                 [&](const Backing& x) { return x.path == delete_path_; }),
                  picked_.end());
    sel_paths_.erase(std::remove(sel_paths_.begin(), sel_paths_.end(), delete_path_), sel_paths_.end());
    delete_path_.clear();
    delete_confirm_ = 0;
    reload_backings();
    const int keep = sel_;
    build_menu();
    sel_ = clampi(keep, 0, static_cast<int>(rows_.size()) - 1);
    if (lv_obj_t* c = lv_obj_get_child(list_, sel_)) view::apply_row_state(c, true, tokens());
    show_message(ok ? sfmt(tr("Deleted %s"), name.c_str()) : (err.empty() ? "Delete failed" : err), !ok); // i18n-ignore: error
}

// --- prerequisites gate --------------------------------------------------------------

void MassStorageScreen::build_prereq() {
    lv_obj_clean(body_); // also called again when the USB state changes
    const auto tok = tokens();
    const lv_font_t* f12 = assets().load_standard_font(12);
    const lv_font_t* f10 = assets().load_standard_font(10);
    const bool on_host = platform::massstorage::usb_switch_on_host();
    const bool slave_ok = !on_host;
    const auto st = platform::massstorage::status();
    const bool host_ok = started_ && st.state == LinkState::Ready;

    const lv_color_t ok = tok.accent;
    const lv_color_t todo = lv_color_hex(0xF0A020);

    // --- schematic: the Zero with arrows to the switch and the USB-C port ---
    auto* pic = lv_obj_create(body_);
    lv_obj_remove_style_all(pic);
    lv_obj_set_size(pic, view::kScreenWidth, ui::px(52));
    lv_obj_set_pos(pic, 0, 0);
    lv_obj_set_style_base_dir(pic, LV_BASE_DIR_LTR, 0); // the real device, never mirrored
    auto* dev = lv_obj_create(pic);
    lv_obj_remove_style_all(dev);
    lv_obj_set_size(dev, ui::px(120), ui::px(38));
    lv_obj_set_pos(dev, ui::px(100), ui::px(8));
    lv_obj_set_style_radius(dev, ui::px(6), 0);
    lv_obj_set_style_bg_color(dev, tok.surface, 0);
    lv_obj_set_style_bg_opa(dev, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(dev, ui::px(1), 0);
    lv_obj_set_style_border_color(dev, tok.rule, 0);
    lv_obj_clear_flag(dev, LV_OBJ_FLAG_SCROLLABLE);
    auto* devname = lv_label_create(dev);
    lv_label_set_text(devname, "Cardputer\nZero"); // i18n-ignore: name
    lv_obj_set_style_text_align(devname, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(devname, f10 ? f10 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(devname, tok.ink_dim, 0);
    lv_obj_center(devname);

    // Switch marker on the device's top-left; slides UP to Slave.
    auto* sw = lv_obj_create(dev);
    lv_obj_remove_style_all(sw);
    lv_obj_set_size(sw, ui::px(12), ui::px(12));
    lv_obj_set_pos(sw, ui::px(6), ui::px(4));
    lv_obj_set_style_radius(sw, ui::px(2), 0);
    lv_obj_set_style_bg_color(sw, slave_ok ? ok : todo, 0);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);

    // Arrow + label above the switch.
    auto* sw_arrow = lv_label_create(pic);
    lv_label_set_text(sw_arrow, LV_SYMBOL_UP);
    lv_obj_set_style_text_font(sw_arrow, f10 ? f10 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(sw_arrow, slave_ok ? ok : todo, 0);
    lv_obj_set_pos(sw_arrow, ui::px(6), 0);
    auto* sw_lbl = lv_label_create(pic);
    lv_obj_set_style_base_dir(sw_lbl, LV_BASE_DIR_AUTO, 0);
    // i18n: each line max 90 px at 10, left of the drawing
    lv_label_set_text(sw_lbl, tr("1. Side switch\n   UP = Slave"));
    lv_obj_set_style_text_font(sw_lbl, f10 ? f10 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(sw_lbl, tok.ink, 0);
    lv_obj_set_pos(sw_lbl, ui::px(6), ui::px(16));

    // USB-C port marker on the device's right edge + arrow to the PC.
    auto* usb = lv_label_create(pic);
    lv_label_set_text(usb, LV_SYMBOL_USB);
    lv_obj_set_style_text_font(usb, f12 ? f12 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(usb, host_ok ? ok : tok.ink, 0);
    lv_obj_set_pos(usb, ui::px(224), ui::px(18));
    auto* usb_arrow = lv_label_create(pic);
    lv_label_set_text(usb_arrow, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(usb_arrow, f12 ? f12 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(usb_arrow, host_ok ? ok : todo, 0);
    lv_obj_set_pos(usb_arrow, ui::px(242), ui::px(18));
    auto* usb_lbl = lv_label_create(pic);
    lv_obj_set_style_base_dir(usb_lbl, LV_BASE_DIR_AUTO, 0);
    // i18n: each line max 56 px at 10, right of the drawing
    lv_label_set_text(usb_lbl, tr("2. RIGHT\n   USB-C\n   to PC"));
    lv_obj_set_style_text_font(usb_lbl, f10 ? f10 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(usb_lbl, tok.ink, 0);
    lv_obj_set_pos(usb_lbl, ui::px(262), ui::px(10));

    // --- checklist ---
    struct Chk {
        bool ok;
        std::string text;
    };
    std::vector<Chk> checks = {
        {slave_ok, slave_ok ? tr("USB switch is on Slave") : tr("Slide the LEFT-side switch to Slave")},
        {host_ok, host_ok ? tr("Computer sees the drive")
                          : (slave_ok ? (started_ ? tr("Waiting for the computer...") : tr("Starting USB gadget..."))
                                      : tr("Then plug the right USB-C into the PC"))},
    };
    int y = ui::px(52);
    for (const auto& c : checks) {
        auto* mark = lv_label_create(body_);
        lv_label_set_text(mark, c.ok ? LV_SYMBOL_OK : LV_SYMBOL_WARNING);
        lv_obj_set_style_text_font(mark, f12 ? f12 : KVX_FONT(12), 0);
        lv_obj_set_style_text_color(mark, c.ok ? ok : todo, 0);
        lv_obj_set_pos(mark, ui::px(8), y);
        auto* label = lv_label_create(body_);
        lv_label_set_text(label, c.text.c_str());
        lv_obj_set_style_text_font(label, f12 ? f12 : KVX_FONT(12), 0);
        lv_obj_set_style_text_color(label, c.ok ? tok.ink_dim : tok.ink, 0);
        lv_obj_set_width(label, view::kScreenWidth - ui::px(36));
        lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
        lv_obj_set_pos(label, ui::px(28), y);
        lv_obj_update_layout(label);
        y += std::max(16, static_cast<int>(lv_obj_get_height(label))) + 4;
    }

    auto* hint = lv_label_create(body_);
    // i18n: max 304 px at 10
    lv_label_set_text(hint, tr("Continues automatically when both are OK   ·   Esc: cancel"));
    lv_obj_set_style_text_font(hint, f10 ? f10 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(hint, tok.ink_dim, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_LEFT, ui::px(8), -ui::px(1));
}

void MassStorageScreen::prereq_tick() {
    const bool slave = !platform::massstorage::usb_switch_on_host();

    // Once the switch is on Slave, bring the gadget up so the host can enumerate.
    if (slave && !started_ && lv_tick_get() - last_start_attempt_ >= 1200) {
        last_start_attempt_ = lv_tick_get();
        std::string err;
        if (platform::massstorage::start(pending_, err)) {
            started_ = true;
            shared_ = pending_;
            last_state_sig_.clear();
        } else if (!transient_start_error(err)) {
            // A real failure (e.g. a backing device that cannot be opened).
            show_message(err.empty() ? "Could not start" : err, true); // i18n-ignore: error
            set_phase(Phase::Menu);
            return;
        }
    }

    const auto st = platform::massstorage::status();
    if (started_ && st.state == LinkState::Ready) {
        message_.clear();
        set_phase(Phase::Active);
        return;
    }

    std::string sig = std::string(slave ? "s" : "-") + (started_ ? "b" : "-") +
                      std::to_string(static_cast<int>(st.state));
    if (sig != prereq_sig_) {
        prereq_sig_ = sig;
        build_prereq();
    }
}

// --- active --------------------------------------------------------------------------

void MassStorageScreen::build_active() {
    lv_obj_clean(body_);
    list_ = nullptr;
    // The status/advisory text can run past the body on small screens; let f/x scroll it.
    lv_obj_add_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(body_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body_, LV_SCROLLBAR_MODE_AUTO);
    const auto tok = tokens();
    const lv_font_t* f12 = assets().load_standard_font(12);
    const lv_font_t* f10 = assets().load_standard_font(10);
    const auto st = platform::massstorage::status();

    int y = ui::px(4);
    auto line = [&](const std::string& text, lv_color_t col, const lv_font_t* font) {
        auto* l = lv_label_create(body_);
        lv_label_set_text(l, text.c_str());
        lv_obj_set_style_text_font(l, font ? font : KVX_FONT(12), 0);
        lv_obj_set_style_text_color(l, col, 0);
        lv_obj_set_width(l, view::kScreenWidth - ui::px(16));
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_pos(l, ui::px(8), y);
        lv_obj_update_layout(l);
        y += std::max(14, static_cast<int>(lv_obj_get_height(l))) + 3;
    };

    line(tr("Sharing:"), tok.ink_dim, f10);
    bool linux_ro = false;
    for (const auto& b : shared_) {
        const char* tag = b.kind == Kind::Block ? tr("drive") : (b.kind == Kind::Iso ? "ISO" : tr("image")); // i18n-ignore: name
        line(i18n::join(i18n::join("  •", " ", shown_label(b)), "  (", b.read_only ? sfmt(tr("%s, read-only"), tag) : tag) + ")", tok.ink, f12);
        if (b.kind == Kind::Block && b.read_only && b.label.find("Linux") != std::string::npos) linux_ro = true; // i18n-ignore: compared
    }

    y += ui::px(2);
    if (linux_ro) {
        // ext4/btrfs/etc. from a live disk won't auto-mount on a PC; give the fix.
        line(tr("Linux disk won't auto-mount on the PC. On a Linux host read it with:\n"
                "sudo mount -o ro,norecovery /dev/sdX2 /mnt   (Windows/macOS can't read it)"),
             lv_color_hex(0xF0A020), f10);
    }

    y += ui::px(2);
    const char* msg = nullptr;
    lv_color_t col = tok.ink;
    switch (st.state) {
    case LinkState::Ready:
        // i18n: max 304 px at 10
        msg = tr("Mounted on the computer. Eject it there before you Stop.");
        col = tok.accent;
        break;
    // i18n: max 304 px at 10
    case LinkState::Handshake: msg = tr("Computer is setting up the drive..."); col = lv_color_hex(0xF0A020); break;
    case LinkState::Waiting:
        // i18n: max 304 px at 10
        msg = tr("Plug the RIGHT USB-C port into the computer (switch on Slave).");
        col = tok.ink_dim;
        break;
    default: msg = tr("Gadget stopped."); col = tok.ink_dim; break;
    }
    line(msg, col, f10);

    auto* hint = lv_label_create(body_);
    lv_label_set_text(hint, tr("Enter / Esc: stop sharing & return"));
    lv_obj_set_style_text_font(hint, f10 ? f10 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(hint, tok.ink_dim, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_LEFT, ui::px(8), -ui::px(1));
}

void MassStorageScreen::start_sharing() {
    std::vector<Backing> luns;
    for (const auto& b : backings_) {
        if (is_selected(b.path)) luns.push_back(b);
    }
    if (luns.empty()) {
        show_message(tr("Select at least one drive or image"), true);
        return;
    }
    if (luns.size() > 4) {
        show_message(tr("Up to 4 drives at once"), true);
        return;
    }
#if !KVX_DESKTOP_BUILD
    if (!platform::root_session_ready()) {
        if (const std::string msg = platform::sandbox_root_block_message(); !msg.empty()) {
            show_message(msg, true);
            return;
        }
        begin_edit(tr("Enter administrator password"), "", 128, true, [this](const std::string& pw) {
            std::string err;
            if (!platform::accept_root_password(pw, err)) {
                show_message(err.empty() ? "Password rejected" : err, true); // i18n-ignore: error
                return;
            }
            start_sharing();
        });
        return;
    }
#endif
    pending_ = std::move(luns);
    started_ = false;
    last_start_attempt_ = 0;
    prereq_sig_.clear();
    message_.clear();
    set_phase(Phase::Prereq);
}

void MassStorageScreen::stop_sharing() {
    std::string err;
    platform::massstorage::stop(err);
    shared_.clear();
    started_ = false;
    reload_backings();
    set_phase(Phase::Menu);
    show_message(err.empty() ? tr("Stopped. Safe to unplug.") : err, !err.empty());
}

// --- file browser (mount an existing .iso / disk image) ------------------------------

void MassStorageScreen::enter_browse() {
    browse_roots_.clear();
    if (const char* home = std::getenv("HOME"); home && *home) browse_roots_.push_back(home);
    std::error_code ec;
    for (const char* root : {"/run/media", "/media"}) {
        if (!fs::is_directory(root, ec)) continue;
        for (const auto& user : fs::directory_iterator(root, ec)) {
            if (!user.is_directory(ec)) continue;
            for (const auto& vol : fs::directory_iterator(user.path(), ec)) {
                if (vol.is_directory(ec)) browse_roots_.push_back(vol.path().string());
            }
        }
    }
    if (browse_roots_.empty()) browse_roots_.push_back("/");
    browse_dir_.clear();
    set_phase(Phase::Browse);
}

std::vector<MassStorageScreen::Row> MassStorageScreen::browse_rows() {
    std::vector<Row> rows;
    if (browse_dir_.empty()) {
        for (const std::string& r : browse_roots_) {
            std::string name = r;
            if (const char* home = std::getenv("HOME"); home && r == home) name = sfmt(tr("Home  (%s)"), r.c_str());
            rows.push_back({std::string(LV_SYMBOL_DRIVE) + " " + name, [this, r]() {
                                browse_dir_ = r;
                                set_phase(Phase::Browse);
                            }});
        }
        rows.push_back({tr("Back"), [this]() { set_phase(Phase::Menu); }});
        return rows;
    }

    rows.push_back({std::string(LV_SYMBOL_LEFT) + " ..", [this]() {
                        const bool at_root =
                            std::find(browse_roots_.begin(), browse_roots_.end(), browse_dir_) != browse_roots_.end();
                        browse_dir_ = at_root ? std::string() : fs::path(browse_dir_).parent_path().string();
                        set_phase(Phase::Browse);
                    }});
    // When copying into an image, let the whole current folder be the source.
    if (copy_mode_) {
        const std::string here = browse_dir_;
        rows.push_back({std::string(LV_SYMBOL_OK) + " " + tr("Copy THIS folder into the image"),
                        [this, here]() { pick_copy_source(here); }});
    }
    std::error_code ec;
    std::vector<std::string> dirs, files;
    for (const auto& e : fs::directory_iterator(browse_dir_, ec)) {
        const std::string name = e.path().filename().string();
        if (!name.empty() && name[0] == '.') continue;  // skip hidden
        if (e.is_directory(ec)) dirs.push_back(name);
        else if (e.is_regular_file(ec)) {
            bool is_iso = false;
            // Copy mode takes any file; mount mode only disk images / ISOs.
            if (copy_mode_ || looks_like_image(name, is_iso)) files.push_back(name);
        }
    }
    std::sort(dirs.begin(), dirs.end());
    std::sort(files.begin(), files.end());
    for (const auto& d : dirs) {
        const std::string full = (fs::path(browse_dir_) / d).string();
        rows.push_back({std::string(LV_SYMBOL_DIRECTORY) + " " + d, [this, full]() {
                            browse_dir_ = full;
                            set_phase(Phase::Browse);
                        }});
    }
    for (const auto& f : files) {
        const std::string full = (fs::path(browse_dir_) / f).string();
        rows.push_back({std::string(LV_SYMBOL_FILE) + " " + f,
                        [this, full]() { copy_mode_ ? pick_copy_source(full) : pick_file(full); }});
    }
    if (dirs.empty() && files.empty())
        rows.push_back({copy_mode_ ? tr("(empty folder)") : tr("(no images or folders here)"), nullptr});
    return rows;
}

void MassStorageScreen::build_browse() { build_list(browse_rows()); }

void MassStorageScreen::pick_file(const std::string& path) {
    std::error_code ec;
    const std::string name = fs::path(path).filename().string();
    bool is_iso = false;
    looks_like_image(name, is_iso);
    Backing b;
    b.kind = is_iso ? Kind::Iso : Kind::Image;
    b.path = path;
    b.read_only = is_iso;
    b.size_bytes = static_cast<uint64_t>(fs::file_size(path, ec));
    b.detail = is_iso ? N_("bootable/CD-ROM") : N_("read/write");
    const bool dup = std::any_of(picked_.begin(), picked_.end(), [&](const Backing& x) { return x.path == path; });
    if (!dup) picked_.push_back(b);
    if (!is_selected(path)) sel_paths_.push_back(path);
    reload_backings();
    set_phase(Phase::Menu);
    show_message(sfmt(tr("Added %s"), name.c_str()));
}

// --- copy local files into a writable image ------------------------------------------

std::vector<MassStorageScreen::Row> MassStorageScreen::copytarget_rows() {
    std::vector<Row> rows;
    for (const auto& b : backings_) {
        if (b.kind != Kind::Image) continue;  // only writable FAT images, not ISOs/disks
        const std::string path = b.path;
        rows.push_back({std::string(LV_SYMBOL_SD_CARD) + " " + shown_label(b), [this, path]() {
                            copy_target_ = path;
                            copy_mode_ = true;
                            enter_browse();  // keeps copy_mode_; pick a source next
                        }});
    }
    rows.push_back({tr("Cancel"), [this]() { set_phase(Phase::Menu); }});
    return rows;
}

void MassStorageScreen::build_copytarget() { build_list(copytarget_rows()); }

void MassStorageScreen::begin_add_files() {
    const bool have_image = std::any_of(backings_.begin(), backings_.end(),
                                        [](const Backing& b) { return b.kind == Kind::Image; });
    if (!have_image) {
        show_message(tr("Create a writable image first (ISOs are read-only)"), true);
        return;
    }
    copy_target_.clear();
    set_phase(Phase::CopyTarget);
}

void MassStorageScreen::pick_copy_source(const std::string& path) {
    const std::string name = fs::path(path).filename().string();
    const std::string into = fs::path(copy_target_).filename().string();
    show_message(sfmt(tr("Copying %s..."), name.c_str()));
    lv_refr_now(nullptr);
    std::string err;
    const bool ok = platform::massstorage::copy_into_image(copy_target_, path, err);
    copy_mode_ = false;
    reload_backings();
    set_phase(Phase::Menu);
    show_message(ok ? sfmt(tr("Copied %s into %s"), name.c_str(), into.c_str())
                    : (err.empty() ? "Copy failed" : err), // i18n-ignore: error
                 !ok);
}

// --- editor (create image / password) ------------------------------------------------

void MassStorageScreen::begin_edit(const std::string& title, const std::string& initial, size_t max_len,
                                   bool secret, std::function<void(const std::string&)> done) {
    edit_title_ = title;
    edit_buf_ = initial;
    edit_max_ = max_len;
    edit_secret_ = secret;
    edit_done_ = std::move(done);
    set_phase(Phase::Edit);
}

void MassStorageScreen::begin_create_image() {
    pending_image_name_.clear();
    begin_edit(tr("Image name (e.g. drive.img)"), "", 40, false, [this](const std::string& name) {
        if (name.empty()) {
            set_phase(Phase::Menu);
            return;
        }
        pending_image_name_ = name;
        begin_edit(tr("Size in MB (1-32768)"), "256", 6, false, [this](const std::string& size_s) {
            const uint64_t mb = std::strtoull(size_s.c_str(), nullptr, 10);
            show_message(tr("Creating image..."));
            lv_refr_now(nullptr);
            std::string path, err;
            const bool ok = platform::massstorage::create_image(pending_image_name_, mb, true, path, err);
            reload_backings();
            if (ok && !path.empty() && !is_selected(path)) sel_paths_.push_back(path);
            if (ok && !path.empty() && err.empty()) {
                // A freshly formatted FAT image: jump straight into picking files to
                // put on it, so "create an image" can also load it. Esc leaves it empty.
                copy_target_ = path;
                copy_mode_ = true;
                enter_browse();
                show_message(tr("Image ready. Pick files to add, or Esc"));
            } else {
                set_phase(Phase::Menu);
                show_message(ok ? err : (err.empty() ? "Create failed" : err), !ok); // i18n-ignore: error
            }
        });
    });
}

void MassStorageScreen::build_edit() {
    const auto tok = tokens();
    const lv_font_t* f12 = assets().load_standard_font(12);
    const lv_font_t* f10 = assets().load_standard_font(10);
    auto* title = lv_label_create(body_);
    lv_label_set_text(title, edit_title_.c_str());
    lv_obj_set_style_text_font(title, f12 ? f12 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(title, tok.ink, 0);
    lv_obj_set_pos(title, ui::px(8), ui::px(6));

    auto* box = lv_obj_create(body_);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, view::kScreenWidth - ui::px(16), ui::px(26));
    lv_obj_set_pos(box, ui::px(8), ui::px(28));
    lv_obj_set_style_radius(box, ui::px(5), 0);
    lv_obj_set_style_bg_color(box, tok.surface_sel, 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(box, ui::px(1), 0);
    lv_obj_set_style_border_color(box, tok.accent, 0);
    edit_lbl_ = lv_label_create(box);
    lv_obj_set_style_text_font(edit_lbl_, f12 ? f12 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(edit_lbl_, tok.ink, 0);
    lv_obj_align(edit_lbl_, LV_ALIGN_LEFT_MID, ui::px(6), 0);

    auto* hint = lv_label_create(body_);
    lv_label_set_text(hint, tr("Enter confirm   Esc cancel   Bksp delete"));
    lv_obj_set_style_text_font(hint, f10 ? f10 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(hint, tok.ink_dim, 0);
    lv_obj_set_pos(hint, ui::px(8), ui::px(62));
    refresh_edit();
}

void MassStorageScreen::refresh_edit() {
    if (!edit_lbl_) return;
    const std::string shown = (edit_secret_ ? std::string(edit_buf_.size(), '*') : edit_buf_) + "_";
    lv_label_set_text(edit_lbl_, shown.c_str());
}

bool MassStorageScreen::handle_edit_key(uint32_t key) {
    if (key == LV_KEY_ESC) {
        set_phase(Phase::Menu);
        return true;
    }
    if (is_enter(key)) {
        std::string v = edit_buf_;
        while (!v.empty() && v.back() == ' ') v.pop_back();
        edit_buf_.clear();
        auto done = edit_done_;
        edit_done_ = nullptr;
        if (done) done(v);
        else set_phase(Phase::Menu);
        return true;
    }
    if (key == LV_KEY_BACKSPACE || key == LV_KEY_DEL) {
        if (!edit_buf_.empty()) edit_buf_.pop_back();
        refresh_edit();
        return true;
    }
    if (key >= 32 && key <= 126 && edit_buf_.size() < edit_max_) {
        edit_buf_ += static_cast<char>(key);
        refresh_edit();
    }
    return true;
}

// --- Download ISO (Mountable / s0liton) ----------------------------------------------

namespace {

std::string fmt_iso_size(uint64_t n) {
    if (n < 1024ull) return std::to_string(n) + " B"; // i18n-ignore: unit
    char buf[32];
    if (n < 1024ull * 1024ull) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(n) / 1024.0); // i18n-ignore: unit
    } else if (n < 1024ull * 1024ull * 1024ull) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(n) / (1024.0 * 1024.0)); // i18n-ignore: unit
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f GB", static_cast<double>(n) / (1024.0 * 1024.0 * 1024.0)); // i18n-ignore: unit
    }
    return buf;
}

} // namespace

void MassStorageScreen::load_catalog_embedded() {
    catalog_.clear();
    catalog_note_.clear();
    std::string err;
    const std::string embedded(platform::massstorage::embedded_mountable_catalog_json(),
                               platform::massstorage::embedded_mountable_catalog_json_len());
    if (!platform::massstorage::parse_mountable_catalog(embedded, catalog_, err)) {
        catalog_.clear();
        catalog_note_ = err.empty() ? "catalog unavailable" : err; // i18n-ignore: error
    }
}

void MassStorageScreen::start_catalog_refresh() {
    const uint32_t gen = ++catalog_gen_;
    {
        std::lock_guard<std::mutex> lock(catalog_mu_);
        catalog_refresh_done_ = false;
        catalog_refresh_ok_ = false;
        catalog_pending_.clear();
        catalog_note_pending_.clear();
    }
    if (catalog_thread_.joinable()) catalog_thread_.detach();
    catalog_thread_ = std::thread([this, gen]() {
        std::vector<platform::massstorage::CatalogImage> images;
        std::string note;
        std::string err;
        const bool ok = platform::massstorage::load_mountable_catalog(images, note, err);
        if (catalog_gen_.load() != gen) return;
        std::lock_guard<std::mutex> lock(catalog_mu_);
        if (catalog_gen_.load() != gen) return;
        catalog_refresh_ok_ = ok;
        if (ok) {
            catalog_pending_ = std::move(images);
            catalog_note_pending_ = note;
        }
        catalog_refresh_done_ = true;
    });
}

void MassStorageScreen::apply_catalog_refresh() {
    bool done = false;
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(catalog_mu_);
        done = catalog_refresh_done_;
        ok = catalog_refresh_ok_;
        if (!done) return;
        catalog_refresh_done_ = false;
        if (ok) {
            catalog_ = std::move(catalog_pending_);
            catalog_note_ = std::move(catalog_note_pending_);
        }
        catalog_pending_.clear();
        catalog_note_pending_.clear();
    }
    if (catalog_thread_.joinable()) catalog_thread_.detach();
    // If the user is already browsing the list, rebuild so new entries appear.
    if (ok && phase_ == Phase::Catalog) rebuild();
}

void MassStorageScreen::begin_download_iso() {
    if (catalog_.empty()) load_catalog_embedded();
    if (catalog_.empty()) {
        show_message(catalog_note_.empty() ? "Catalog unavailable" : catalog_note_, true); // i18n-ignore: error
        return;
    }
    catalog_sel_ = 0;
    set_phase(Phase::Catalog);
}

void MassStorageScreen::build_catalog() {
    // Credit lives only in the status strip — avoid duplicating it in the body.
    std::vector<Row> rows;
    for (size_t i = 0; i < catalog_.size(); ++i) {
        const auto& img = catalog_[i];
        std::string label = img.name;
        if (!img.version.empty()) label += " " + img.version;
        if (!img.arch.empty()) label += " [" + img.arch + "]";
        if (img.size > 0) label += "  " + fmt_iso_size(img.size);
        rows.push_back({label, [this, i]() { catalog_pick(i); }});
    }
    if (rows.empty()) rows.push_back({tr("(empty catalog)"), [this]() { set_phase(Phase::Menu); }});
    build_list(rows);
    sel_ = clampi(catalog_sel_, 0, static_cast<int>(rows_.size()) - 1);
    const auto tok = tokens();
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        if (lv_obj_t* c = lv_obj_get_child(list_, i)) view::apply_row_state(c, i == sel_, tok);
    }
    if (list_) {
        if (lv_obj_t* c = lv_obj_get_child(list_, sel_)) lv_obj_scroll_to_view(c, LV_ANIM_OFF);
    }
}

void MassStorageScreen::catalog_pick(size_t index) {
    if (index >= catalog_.size()) return;
    pending_dl_ = catalog_[index];
    catalog_sel_ = static_cast<int>(index);
    set_phase(Phase::ConfirmDl);
}

void MassStorageScreen::build_confirm_dl() {
    const auto tok = tokens();
    const lv_font_t* f12 = assets().load_standard_font(12);
    auto* title = lv_label_create(body_);
    lv_label_set_text(title, tr("Download this ISO?"));
    lv_obj_set_style_text_font(title, f12 ? f12 : KVX_FONT(12), 0);
    lv_obj_set_style_text_color(title, tok.ink, 0);
    lv_obj_set_pos(title, ui::px(8), ui::px(4));

    auto add_line = [&](int y, const std::string& t) {
        auto* l = lv_label_create(body_);
        lv_label_set_text(l, t.c_str());
        lv_obj_set_style_text_font(l, f12 ? f12 : KVX_FONT(12), 0);
        lv_obj_set_style_text_color(l, tok.ink_dim, 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_width(l, view::kScreenWidth - ui::px(16));
        lv_obj_set_pos(l, ui::px(8), y);
    };
    add_line(22, pending_dl_.name + (pending_dl_.version.empty() ? "" : (" " + pending_dl_.version)));
    add_line(38, pending_dl_.filename);
    add_line(54, pending_dl_.size > 0 ? i18n::ltr(fmt_iso_size(pending_dl_.size)) : tr("size unknown"));

    std::vector<Row> rows;
    rows.push_back({tr("Yes, download"), [this]() { confirm_download(); }});
    rows.push_back({tr("No"), [this]() { set_phase(Phase::Catalog); }});
    // Position the yes/no list under the details.
    rows_ = rows;
    list_ = lv_obj_create(body_);
    lv_obj_remove_style_all(list_);
    lv_obj_set_size(list_, view::kScreenWidth, kBodyH - ui::px(72));
    lv_obj_set_pos(list_, 0, ui::px(72));
    lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list_, ui::px(2), 0);
    lv_obj_set_style_pad_left(list_, ui::px(6), 0);
    lv_obj_set_style_pad_right(list_, ui::px(6), 0);
    lv_obj_add_flag(list_, LV_OBJ_FLAG_SCROLLABLE);
    for (const auto& r : rows_) {
        view::make_list_row(list_, r.text.c_str(), nullptr, f12, nullptr, tok);
    }
    sel_ = 0;
    if (lv_obj_t* c = lv_obj_get_child(list_, 0)) view::apply_row_state(c, true, tok);
}

void MassStorageScreen::build_downloading() {
    const auto tok = tokens();
    const lv_font_t* f12 = assets().load_standard_font(12);
    if (!f12) f12 = KVX_FONT(12);

    auto* title = lv_label_create(body_);
    lv_label_set_text(title, pending_dl_.filename.c_str());
    lv_obj_set_style_text_font(title, f12, 0);
    lv_obj_set_style_text_color(title, tok.ink, 0);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(title, view::kScreenWidth - ui::px(16));
    lv_obj_set_pos(title, ui::px(8), ui::px(6));

    dl_bar_ = lv_bar_create(body_);
    lv_obj_set_size(dl_bar_, view::kScreenWidth - ui::px(24), ui::px(14));
    lv_obj_set_pos(dl_bar_, ui::px(12), ui::px(28));
    lv_bar_set_range(dl_bar_, 0, 100);
    lv_bar_set_value(dl_bar_, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(dl_bar_, tok.surface, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(dl_bar_, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(dl_bar_, ui::px(2), LV_PART_MAIN);
    lv_obj_set_style_bg_color(dl_bar_, tok.accent, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(dl_bar_, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(dl_bar_, ui::px(2), LV_PART_INDICATOR);

    dl_pct_lbl_ = lv_label_create(body_);
    lv_label_set_text(dl_pct_lbl_, "0%");
    lv_obj_set_style_text_font(dl_pct_lbl_, f12, 0);
    lv_obj_set_style_text_color(dl_pct_lbl_, tok.accent, 0);
    lv_obj_set_pos(dl_pct_lbl_, ui::px(12), ui::px(48));

    dl_detail_lbl_ = lv_label_create(body_);
    lv_label_set_text(dl_detail_lbl_, "");
    lv_obj_set_style_text_font(dl_detail_lbl_, f12, 0);
    lv_obj_set_style_text_color(dl_detail_lbl_, tok.ink_dim, 0);
    lv_label_set_long_mode(dl_detail_lbl_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(dl_detail_lbl_, view::kScreenWidth - ui::px(72));
    lv_obj_set_pos(dl_detail_lbl_, ui::px(64), ui::px(48));

    auto* hint = lv_label_create(body_);
    lv_label_set_text(hint, tr("Esc cancels"));
    lv_obj_set_style_text_font(hint, f12, 0);
    lv_obj_set_style_text_color(hint, tok.ink_dim, 0);
    lv_obj_set_pos(hint, ui::px(12), ui::px(68));

    refresh_download_progress();
}

void MassStorageScreen::refresh_download_progress() {
    if (!dl_bar_ || !lv_obj_is_valid(dl_bar_)) return;
    const int pct = dl_pct_.load();
    std::string detail;
    {
        std::lock_guard<std::mutex> lock(dl_mu_);
        detail = dl_progress_;
    }
    if (pct >= 0) {
        lv_bar_set_value(dl_bar_, std::clamp(pct, 0, 100), LV_ANIM_OFF);
        if (dl_pct_lbl_ && lv_obj_is_valid(dl_pct_lbl_)) {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "%d%%", std::clamp(pct, 0, 100));
            lv_label_set_text(dl_pct_lbl_, buf);
        }
    } else {
        // Unknown total size — keep bar indeterminate-looking at a soft midpoint.
        lv_bar_set_value(dl_bar_, 50, LV_ANIM_OFF);
        if (dl_pct_lbl_ && lv_obj_is_valid(dl_pct_lbl_)) lv_label_set_text(dl_pct_lbl_, "…");
    }
    if (dl_detail_lbl_ && lv_obj_is_valid(dl_detail_lbl_)) {
        view::set_label_text(dl_detail_lbl_, tr(detail.empty() ? N_("downloading…") : detail.c_str()));
    }
}

void MassStorageScreen::confirm_download() {
    dl_cancel_ = false;
    dl_done_ = false;
    dl_ok_ = false;
    dl_error_.clear();
    dl_pct_ = 0;
    {
        std::lock_guard<std::mutex> lock(dl_mu_);
        dl_progress_ = N_("starting...");
    }
    if (dl_thread_.joinable()) dl_thread_.join();
    set_phase(Phase::Downloading);
    dl_thread_ = std::thread([this]() {
        std::string err;
        const bool ok = platform::massstorage::download_iso_curl(pending_dl_, dl_cancel_, dl_mu_,
                                                                 dl_progress_, err, &dl_pct_);
        std::lock_guard<std::mutex> lock(dl_mu_);
        dl_ok_ = ok;
        dl_error_ = err;
        dl_done_ = true;
    });
}

void MassStorageScreen::cancel_download() {
    dl_cancel_ = true;
    if (dl_thread_.joinable()) dl_thread_.join();
    dl_done_ = false;
}

void MassStorageScreen::finish_download(bool ok, const std::string& err) {
    if (dl_thread_.joinable()) dl_thread_.join();
    dl_done_ = false;
    if (ok) {
        reload_backings();
        show_message(sfmt(tr("Downloaded %s"), pending_dl_.filename.c_str()));
        set_phase(Phase::Menu);
    } else {
        show_message(err.empty() ? "Download failed" : err, true); // i18n-ignore: error
        set_phase(Phase::Catalog);
    }
}

// --- keys / action bar ---------------------------------------------------------------

bool MassStorageScreen::handle_key(uint32_t key) {
    if (msg_open_) {
        if (key == 'f' || key == 'F' || key == LV_KEY_UP) msg_scroll(28);
        else if (key == 'x' || key == 'X' || key == LV_KEY_DOWN) msg_scroll(-28);
        else if (key == LV_KEY_ESC || is_enter(key) || key == ' ') close_message_panel();
        return true;  // swallow everything else while the popup is up
    }
    if (phase_ == Phase::Edit) return handle_edit_key(key);
    if (phase_ == Phase::Downloading) {
        if (key == LV_KEY_ESC) {
            cancel_download();
            show_message(tr("Download cancelled"), true);
            set_phase(Phase::Catalog);
        }
        return true;
    }
    if (phase_ == Phase::Prereq) {
        if (key == LV_KEY_ESC) {
            if (started_) {
                std::string err;
                platform::massstorage::stop(err);
                started_ = false;
                shared_.clear();
            }
            set_phase(Phase::Menu);
        }
        return true;  // swallow everything else while gating
    }
    if (phase_ == Phase::Active) {
        if (key == 'f' || key == 'F' || key == LV_KEY_UP) { lv_obj_scroll_by(body_, 0, ui::px(24), LV_ANIM_ON); return true; }
        if (key == 'x' || key == 'X' || key == LV_KEY_DOWN) { lv_obj_scroll_by(body_, 0, -ui::px(24), LV_ANIM_ON); return true; }
        if (key == LV_KEY_ESC || is_enter(key)) stop_sharing();
        return true;
    }
    // Menu: Backspace deletes the highlighted image / ISO (two confirmations).
    if (phase_ == Phase::Menu && (key == LV_KEY_BACKSPACE || key == LV_KEY_DEL || key == 127)) {
        if (sel_ >= 0 && sel_ < static_cast<int>(backings_.size())) request_delete(static_cast<size_t>(sel_));
        return true;
    }
    // Any other key cancels a pending delete-confirm.
    if (delete_confirm_ != 0) {
        delete_path_.clear();
        delete_confirm_ = 0;
    }
    // Menu / Browse / Catalog / Confirm
    if (key == LV_KEY_UP) {
        list_move(-1);
        return true;
    }
    if (key == LV_KEY_DOWN) {
        list_move(1);
        return true;
    }
    if (is_enter(key)) {
        list_enter();
        return true;
    }
    if (key == LV_KEY_ESC) {
        if (phase_ == Phase::ConfirmDl) set_phase(Phase::Catalog);
        else if (phase_ == Phase::Catalog || phase_ == Phase::Browse || phase_ == Phase::CopyTarget)
            set_phase(Phase::Menu);
        else view_model().go_back();
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> MassStorageScreen::nav_actions() {
    if (msg_open_) {
        return {{
            {},
            {view::ICON_CARET_UP, [this]() { msg_scroll(28); }},
            {view::ICON_STOP, [this]() { close_message_panel(); }},
            {view::ICON_CARET_DOWN, [this]() { msg_scroll(-28); }},
            {},
        }};
    }
    if (phase_ == Phase::Active) {
        return {{
            {},
            {view::ICON_CARET_UP, [this]() { lv_obj_scroll_by(body_, 0, ui::px(24), LV_ANIM_ON); }},
            {view::ICON_STOP, [this]() { stop_sharing(); }},
            {view::ICON_CARET_DOWN, [this]() { lv_obj_scroll_by(body_, 0, -ui::px(24), LV_ANIM_ON); }},
            {},
        }};
    }
    if (phase_ == Phase::Downloading) {
        return {{
            {view::ICON_ARROW_BACK, [this]() { handle_key(LV_KEY_ESC); }},
            {},
            {view::ICON_STOP, [this]() { handle_key(LV_KEY_ESC); }},
            {},
            {},
        }};
    }
    if (phase_ == Phase::Edit || phase_ == Phase::Prereq) return {{{}, {}, {}, {}, {}}};
    return {{
        {},
        {view::ICON_CARET_UP, [this]() { list_move(-1); }},
        {view::ICON_CHECK, [this]() { list_enter(); }},
        {view::ICON_CARET_DOWN, [this]() { list_move(1); }},
        {},
    }};
}

} // namespace screen

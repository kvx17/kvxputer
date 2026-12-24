#pragma once

#include "kvx_screen.h"
#include "mass_storage.h"
#include "mountable_catalog.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace screen {

// USB Mass Storage: make the Cardputer show up on a host PC as a removable USB
// drive. Pick what to expose — the SD card, internal storage (read-only), and/or
// disk images (incl. bootable ISOs) kept on internal storage or the SD card —
// then plug the right-hand USB-C port into the computer. Ported in spirit from
// the Flipper Zero flipperzero-good-faps/mass_storage app; the backend is the
// Linux USB-gadget mass_storage function driven by kvxputerzero-msgadget.
class MassStorageScreen final : public KvxScreen {
public:
    MassStorageScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~MassStorageScreen() override;

protected:
    void build() override;
    bool mirrors() const override { return true; }
    void on_shown() override;
    const char* typing_hint() const override;
    bool handle_key(uint32_t key) override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class Phase { Menu, Prereq, Active, Edit, Browse, CopyTarget, Catalog, ConfirmDl, Downloading };

    struct Row {
        std::string text;
        std::function<void()> enter;
    };

    static void tick_cb(lv_timer_t* timer);

    void set_phase(Phase p);
    void rebuild();
    void build_menu();
    void build_prereq();
    void build_active();
    void build_edit();
    void build_browse();
    void build_copytarget();
    void build_list(const std::vector<Row>& rows);  // shared scrollable list

    void reload_backings();
    bool is_selected(const std::string& path) const;
    std::vector<Row> menu_rows();
    void list_move(int delta);
    void list_enter();

    void toggle(size_t index);
    void request_delete(size_t index);  // Backspace on an image row (confirm twice)
    void start_sharing();            // validate + ensure root, then enter Prereq
    void prereq_tick();              // poll slave switch + host link until both pass
    void stop_sharing();
    void show_message(const std::string& text, bool error = false);
    void refresh_status();

    // scrollable popup for long / error messages (f = up, x = down, Esc closes)
    void open_message_panel(const std::string& text, bool error);
    void close_message_panel();
    void msg_scroll(int dy);

    // file picker (mount an existing .iso / disk image from storage)
    void enter_browse();
    std::vector<Row> browse_rows();
    void pick_file(const std::string& path);

    // copy local files/folders into a writable image (Cardputer -> host sharing)
    void begin_add_files();              // choose a target image, then browse a source
    std::vector<Row> copytarget_rows();
    void pick_copy_source(const std::string& path);

    // tiny inline text editor (image name/size, admin password)
    void begin_edit(const std::string& title, const std::string& initial, size_t max_len, bool secret,
                    std::function<void(const std::string&)> done);
    bool handle_edit_key(uint32_t key);
    void refresh_edit();
    void begin_create_image();

    // Mountable ISO catalog (s0liton) — list / confirm / curl download.
    void begin_download_iso();
    void build_catalog();
    void build_confirm_dl();
    void build_downloading();
    void catalog_pick(size_t index);
    void confirm_download();
    void cancel_download();
    void finish_download(bool ok, const std::string& err);
    void load_catalog_embedded();   // sync, instant — list is ready before Download ISO
    void start_catalog_refresh();   // optional background live update
    void apply_catalog_refresh();   // tick: pull finished refresh into catalog_
    void refresh_download_progress();

    Phase phase_{Phase::Menu};
    lv_obj_t* body_{nullptr};
    lv_obj_t* status_lbl_{nullptr};
    lv_obj_t* pill_{nullptr};
    lv_obj_t* list_{nullptr};
    lv_obj_t* edit_lbl_{nullptr};
    lv_obj_t* msg_panel_{nullptr};  // overlay for long/error messages (child of content)
    lv_obj_t* msg_box_{nullptr};    // scrollable area inside the panel
    lv_timer_t* timer_{nullptr};
    bool msg_open_{false};

    std::vector<platform::massstorage::Backing> backings_;
    std::vector<platform::massstorage::Backing> picked_;  // files chosen via the browser
    std::vector<std::string> sel_paths_;                  // selection, by path (survives re-scan)
    std::vector<Row> rows_;
    int sel_{0};

    std::vector<platform::massstorage::Backing> shared_;   // what is live
    std::vector<platform::massstorage::Backing> pending_;  // what Prereq will bring up
    bool started_{false};                                  // gadget bound during Prereq
    uint32_t last_start_attempt_{0};
    std::string prereq_sig_;
    std::string last_state_sig_;

    // browser state
    std::string browse_dir_;                 // "" == show the roots list
    std::vector<std::string> browse_roots_;  // home + mounted removable volumes
    bool copy_mode_{false};                  // browser is picking a source to copy, not an image to mount
    std::string copy_target_;                // image the copy writes into

    std::string message_;
    bool message_error_{false};
    uint32_t message_until_{0};

    // editor state
    std::string edit_title_;
    std::string edit_buf_;
    size_t edit_max_{64};
    bool edit_secret_{false};
    std::function<void(const std::string&)> edit_done_;

    std::string pending_image_name_;

    // Backspace-to-delete: arm on first press, delete after two confirmations.
    std::string delete_path_;
    int delete_confirm_{0};

    // Download ISO — catalog_ is preloaded from the embedded Mountable list.
    std::vector<platform::massstorage::CatalogImage> catalog_;
    std::string catalog_note_;
    int catalog_sel_{0};
    platform::massstorage::CatalogImage pending_dl_;
    std::atomic<bool> dl_cancel_{false};
    std::thread dl_thread_;
    std::mutex dl_mu_;
    std::string dl_progress_;
    std::atomic<int> dl_pct_{0};  // 0–100, or -1 when total size unknown
    bool dl_done_{false};
    bool dl_ok_{false};
    std::string dl_error_;
    lv_obj_t* dl_bar_{nullptr};
    lv_obj_t* dl_pct_lbl_{nullptr};
    lv_obj_t* dl_detail_lbl_{nullptr};

    // Optional background refresh of the live Mountable catalog (does not block UI).
    std::thread catalog_thread_;
    std::mutex catalog_mu_;
    std::atomic<uint32_t> catalog_gen_{0};
    bool catalog_refresh_done_{false};
    bool catalog_refresh_ok_{false};
    std::vector<platform::massstorage::CatalogImage> catalog_pending_;
    std::string catalog_note_pending_;
};

} // namespace screen

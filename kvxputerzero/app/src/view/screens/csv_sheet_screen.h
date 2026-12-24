#pragma once

#include "kvx_screen.h"

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace screen {

// Spreadsheet for one .csv under a filesystem root. Not WardriveScreen: that
// table is a fixed scanner. This one is a cell cursor with horizontal scroll.
// Library mode is the same class, read-only, with Filter / Search / Copy.
class CsvSheetScreen final : public KvxScreen {
public:
    static constexpr size_t kMaxBytes = 32 * 1024;
    static constexpr size_t kMaxCols = 64;
    static constexpr size_t kMaxDataRows = 500;

    CsvSheetScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, std::string root,
                   std::string rel, std::string bytes, bool start_edit, bool library_mode = false);
    ~CsvSheetScreen() override;

    void on_shown() override;

    // Library-only hooks. data_row is an index into the loaded rows (not the header).
    using LibraryRowFn = std::function<void(int data_row)>;
    using LibraryBackFn = std::function<void()>;
    using LibraryExtrasFn =
        std::function<std::vector<view::widgets::ContextAction>(int data_row)>;

    using LibraryKeyFn = std::function<bool(uint32_t key)>;
    void set_library_enter(LibraryRowFn fn) { library_enter_ = std::move(fn); }
    void set_library_back(LibraryBackFn fn) { library_back_ = std::move(fn); }
    // Intercept a key before the sheet handles it (library mode); return true if consumed.
    void set_library_key(LibraryKeyFn fn) { library_key_ = std::move(fn); }
    void set_library_extras(LibraryExtrasFn fn) { library_extras_ = std::move(fn); }
    // Bottom nav keys 6 and 7 (slots 2–3). Icons show on the action bar.
    // Rebuilds the bar — callers set these after construction (init already ran).
    void set_library_nav_mid(const char* icon6, LibraryRowFn on6, const char* icon7, LibraryRowFn on7);
    // Optional override for key 8 (slot 4). When set, replaces the default Home action.
    void set_library_nav8(const char* icon, LibraryBackFn on8);
    void set_status_note(std::string note) {
        base_status_note_ = std::move(note);
        refresh_status();
    }
    void flash_status(std::string note) {
        status_note_ = std::move(note);
        refresh_status();
    }

    // SSID / cell helpers for library callers (data_row indexes loaded rows_).
    const std::string& library_cell(int data_row, int col) const;
    int library_col_index(const char* header_name) const;

protected:
    void build() override;
    bool handle_key(uint32_t key) override;
    const char* typing_hint() const override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class Input { None, Cell, Find };
    enum class PredicateKind { None, Filter, Search };

    struct Predicate {
        int col{-1}; // -1 = any column
        std::string text;
    };

    struct Step {
        enum class Kind { Cell, Sort, InsRow, DelRow, InsCol, DelCol } kind{Kind::Cell};
        int col{0};
        int row{0};
        int index{0};
        std::string before;
        std::string after;
        std::vector<int> perm;
        std::vector<std::string> line;
        int sort_col_before{-1};
        bool sort_asc_before{true};
        int sort_col_after{-1};
        bool sort_asc_after{true};
    };

    int cols() const;
    int data_row_count() const;
    int real_data_index(int display_row) const; // display_row is cursor_row_ (1-based data) → rows_ idx
    std::string& cell(int col, int row);
    const std::string& cell(int col, int row) const;
    void pad();
    void clamp_cursor();
    void ensure_visible();
    void refresh_status();
    void paint();
    void sync_text_entry();

    void move_cursor(int dcol, int drow);
    void activate_cursor();
    void on_cell_clicked(int col, int row);

    void begin_cell_edit();
    void begin_find();
    void close_input(bool commit);
    bool input_key(uint32_t key);
    void find_next();

    void set_cell(int col, int row, const std::string& value);
    void sort_column(int col, bool ascending);
    void insert_row();
    void delete_row();
    void insert_column();
    void delete_column();
    void copy_cell();
    void cut_cell();
    void paste_cell();
    void clear_cell();
    void undo();
    void redo();
    bool save();
    void toggle_edit();
    void open_menu();
    void request_leave(bool home);

    void push(Step step);
    void apply(const Step& step, bool forward);

    void rebuild_visible();
    void rebuild_col_widths();
    int col_width(int col) const;
    int measure_text_px(const std::string& text) const;
    bool row_matches_predicates(int row_index, const std::vector<Predicate>& preds, bool require_all) const;
    int count_active_predicates(const std::vector<Predicate>& preds) const;
    void open_predicate_menu(PredicateKind kind);
    void begin_predicate_edit(PredicateKind kind, int col);
    std::string predicate_label(const Predicate& p, const char* fallback) const;

    static void cell_clicked_cb(lv_event_t* event);
    std::string header_text(int col) const;
    static std::string col_name(int col);
    static bool is_number(const std::string& s);
    static int ci_cmp(const std::string& a, const std::string& b);

    std::string root_;
    std::string rel_;
    std::vector<std::string> header_;
    std::vector<std::vector<std::string>> rows_;
    bool truncated_{false};
    bool edit_mode_{false};
    bool library_mode_{false};
    bool dirty_{false};
    int epoch_{0};
    int saved_epoch_{0};

    int cursor_col_{0};
    int cursor_row_{0};  // 0 = header
    int view_col_{0};
    int view_row_{0};
    int sort_col_{-1};
    bool sort_asc_{true};
    std::string status_note_;
    std::string base_status_note_;

    Input input_{Input::None};
    std::string find_query_;
    PredicateKind predicate_edit_{PredicateKind::None};
    int predicate_edit_col_{-1};
    std::vector<Predicate> filter_preds_;
    std::vector<Predicate> search_preds_;
    std::vector<int> visible_; // indices into rows_ for library filter/search
    std::vector<int> col_widths_; // library mode: full-text column widths in px

    LibraryRowFn library_enter_;
    LibraryBackFn library_back_;
    LibraryExtrasFn library_extras_;
    LibraryKeyFn library_key_;
    const char* library_nav6_icon_{nullptr};
    const char* library_nav7_icon_{nullptr};
    const char* library_nav8_icon_{nullptr};
    LibraryRowFn library_nav6_;
    LibraryRowFn library_nav7_;
    LibraryBackFn library_nav8_;

    lv_obj_t* status_{nullptr};
    lv_obj_t* input_ta_{nullptr};
    lv_obj_t* grid_{nullptr};
    lv_obj_t* preview_{nullptr}; // large profile, library mode: selected row's fields
    void paint_preview();
    const lv_font_t* font_{nullptr};

    std::vector<Step> undo_;
    std::vector<Step> redo_;
    static constexpr size_t kUndoCap = 64;
};

} // namespace screen

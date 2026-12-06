#pragma once

#include "kvx_screen.h"

#include <array>
#include <string>
#include <vector>

namespace screen {

// Spreadsheet for one .csv under a filesystem root. Not WardriveScreen: that
// table is a fixed scanner. This one is a cell cursor with horizontal scroll.
class CsvSheetScreen final : public KvxScreen {
public:
    static constexpr size_t kMaxBytes = 32 * 1024;
    static constexpr size_t kMaxCols = 64;
    static constexpr size_t kMaxDataRows = 500;

    CsvSheetScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, std::string root,
                   std::string rel, std::string bytes, bool start_edit);
    ~CsvSheetScreen() override;

    void on_shown() override;

protected:
    void build() override;
    bool handle_key(uint32_t key) override;
    const char* typing_hint() const override;
    std::array<view::widgets::ActionSlot, 5> nav_actions() override;

private:
    enum class Input { None, Cell, Find };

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

    static void cell_clicked_cb(lv_event_t* event);
    static std::string col_name(int col);
    static bool is_number(const std::string& s);
    static int ci_cmp(const std::string& a, const std::string& b);

    std::string root_;
    std::string rel_;
    std::vector<std::string> header_;
    std::vector<std::vector<std::string>> rows_;
    bool truncated_{false};
    bool edit_mode_{false};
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

    Input input_{Input::None};
    std::string find_query_;

    lv_obj_t* status_{nullptr};
    lv_obj_t* input_ta_{nullptr};
    lv_obj_t* grid_{nullptr};
    const lv_font_t* font_{nullptr};

    std::vector<Step> undo_;
    std::vector<Step> redo_;
    static constexpr size_t kUndoCap = 64;
};

} // namespace screen

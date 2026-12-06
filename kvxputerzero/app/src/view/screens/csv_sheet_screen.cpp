#include "csv_sheet_screen.h"

#include "asset_manager.h"
#include "clipboard.h"
#include "csv_util.h"
#include "fs_root.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace screen {
namespace {

namespace fs = std::filesystem;

constexpr int kRowH = 16;
constexpr int kColW = 76;
const std::string kEmpty;

bool same_order(const std::vector<int>& perm) {
    for (size_t i = 0; i < perm.size(); ++i) {
        if (perm[i] != static_cast<int>(i)) return false;
    }
    return true;
}

bool contains_ci(const std::string& hay, const std::string& needle) {
    if (needle.empty() || hay.size() < needle.size()) return false;
    auto lower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        bool ok = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (lower(static_cast<unsigned char>(hay[i + j])) != lower(static_cast<unsigned char>(needle[j]))) {
                ok = false;
                break;
            }
        }
        if (ok) return true;
    }
    return false;
}

void place_cursor_at_end(lv_obj_t* ta) {
    const char* text = lv_textarea_get_text(ta);
    lv_textarea_set_cursor_pos(ta, text ? static_cast<int32_t>(std::strlen(text)) : 0);
}

} // namespace

CsvSheetScreen::CsvSheetScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, std::string root,
                               std::string rel, std::string bytes, bool start_edit)
    : KvxScreen(view_model, assets), root_(std::move(root)), rel_(std::move(rel)), edit_mode_(start_edit) {
    auto table = tools::parse_csv_table(bytes, kMaxCols, kMaxDataRows);
    header_ = std::move(table.header);
    rows_ = std::move(table.rows);
    truncated_ = table.truncated;
    if (header_.empty()) header_.push_back({});
    pad();
    init();
}

CsvSheetScreen::~CsvSheetScreen() {
    platform::set_text_entry(false);
}

void CsvSheetScreen::on_shown() {
    sync_text_entry();
}

int CsvSheetScreen::cols() const {
    return std::max(1, static_cast<int>(header_.size()));
}

std::string& CsvSheetScreen::cell(int col, int row) {
    if (row <= 0) {
        if (col < 0 || col >= static_cast<int>(header_.size())) header_.resize(static_cast<size_t>(std::max(col + 1, 1)));
        return header_[static_cast<size_t>(col)];
    }
    const int i = row - 1;
    if (i >= static_cast<int>(rows_.size())) return header_[0];
    auto& r = rows_[static_cast<size_t>(i)];
    if (col < 0 || col >= static_cast<int>(r.size())) r.resize(static_cast<size_t>(std::max(col + 1, 1)));
    return r[static_cast<size_t>(col)];
}

const std::string& CsvSheetScreen::cell(int col, int row) const {
    if (row <= 0) {
        if (col < 0 || col >= static_cast<int>(header_.size())) return kEmpty;
        return header_[static_cast<size_t>(col)];
    }
    const int i = row - 1;
    if (i < 0 || i >= static_cast<int>(rows_.size())) return kEmpty;
    const auto& r = rows_[static_cast<size_t>(i)];
    if (col < 0 || col >= static_cast<int>(r.size())) return kEmpty;
    return r[static_cast<size_t>(col)];
}

void CsvSheetScreen::pad() {
    const int n = cols();
    if (static_cast<int>(header_.size()) < n) header_.resize(static_cast<size_t>(n));
    for (auto& row : rows_) {
        if (static_cast<int>(row.size()) < n) row.resize(static_cast<size_t>(n));
    }
}

void CsvSheetScreen::clamp_cursor() {
    const int c = cols();
    if (cursor_col_ < 0) cursor_col_ = 0;
    if (cursor_col_ >= c) cursor_col_ = c - 1;
    const int max_row = static_cast<int>(rows_.size());
    if (cursor_row_ < 0) cursor_row_ = 0;
    if (cursor_row_ > max_row) cursor_row_ = max_row;
}

void CsvSheetScreen::ensure_visible() {
    const int vis_cols = std::max(1, view::kScreenWidth / kColW);
    if (cursor_col_ < view_col_) view_col_ = cursor_col_;
    if (cursor_col_ >= view_col_ + vis_cols) view_col_ = cursor_col_ - vis_cols + 1;
    if (view_col_ < 0) view_col_ = 0;

    const int grid_top = input_ == Input::None ? 34 : 56;
    const int grid_h = std::max(kRowH, view::kContentHeight - grid_top);
    const int vis_rows = std::max(1, (grid_h - kRowH) / kRowH);
    if (cursor_row_ == 0) return;
    const int di = cursor_row_ - 1;
    if (di < view_row_) view_row_ = di;
    if (di >= view_row_ + vis_rows) view_row_ = di - vis_rows + 1;
    if (view_row_ < 0) view_row_ = 0;
}

std::string CsvSheetScreen::col_name(int col) {
    std::string s;
    int n = col + 1;
    while (n > 0) {
        --n;
        s.insert(s.begin(), static_cast<char>('A' + (n % 26)));
        n /= 26;
    }
    return s;
}

bool CsvSheetScreen::is_number(const std::string& s) {
    if (s.empty()) return false;
    char* end = nullptr;
    std::strtod(s.c_str(), &end);
    return end && end != s.c_str() && *end == '\0';
}

int CsvSheetScreen::ci_cmp(const std::string& a, const std::string& b) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        const unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
        const unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
        if (ca != cb) return ca < cb ? -1 : 1;
    }
    if (a.size() == b.size()) return 0;
    return a.size() < b.size() ? -1 : 1;
}

void CsvSheetScreen::refresh_status() {
    if (!status_) return;
    std::string text = col_name(cursor_col_) + std::to_string(cursor_row_);
    if (edit_mode_) text += " edit";
    if (!status_note_.empty()) text += "  " + status_note_;
    else if (truncated_) text += "  truncated";
    lv_label_set_text(status_, text.c_str());
}

void CsvSheetScreen::sync_text_entry() {
    platform::set_text_entry(input_ != Input::None);
}

void CsvSheetScreen::build() {
    const std::string title = rel_.empty() ? "CSV" : fs::path(rel_).filename().string();
    make_header(content(), title.c_str());
    const auto tok = tokens();
    font_ = assets().load_standard_font(12);
    if (!font_) font_ = &lv_font_montserrat_12;

    status_ = lv_label_create(content());
    lv_obj_set_style_text_font(status_, font_, 0);
    lv_obj_set_style_text_color(status_, tok.ink_dim, 0);
    lv_label_set_long_mode(status_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(status_, view::kScreenWidth - 8);
    lv_obj_set_pos(status_, 4, 18);

    input_ta_ = view::make_line_input(content(), tok, font_, view::kScreenWidth - 8);
    lv_obj_set_pos(input_ta_, 4, 34);
    lv_obj_add_flag(input_ta_, LV_OBJ_FLAG_HIDDEN);

    grid_ = lv_obj_create(content());
    lv_obj_remove_style_all(grid_);
    lv_obj_clear_flag(grid_, LV_OBJ_FLAG_SCROLLABLE);
    paint();
}

void CsvSheetScreen::paint() {
    if (!grid_) return;
    clamp_cursor();
    ensure_visible();
    refresh_status();

    const auto tok = tokens();
    const bool typing = input_ != Input::None;
    if (input_ta_) {
        if (typing) lv_obj_clear_flag(input_ta_, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(input_ta_, LV_OBJ_FLAG_HIDDEN);
    }

    const int grid_top = typing ? 56 : 34;
    const int grid_h = std::max(kRowH, view::kContentHeight - grid_top);
    lv_obj_set_pos(grid_, 0, grid_top);
    lv_obj_set_size(grid_, view::kScreenWidth, grid_h);
    lv_obj_clean(grid_);

    const int vis_cols = std::max(1, view::kScreenWidth / kColW);
    const int vis_rows = std::max(1, (grid_h - kRowH) / kRowH);
    const int n_cols = cols();
    const int n_rows = static_cast<int>(rows_.size());

    auto add_cell = [&](lv_obj_t* parent, int col, int row, int x) {
        const bool header = row == 0;
        const bool selected = col == cursor_col_ && row == cursor_row_;
        auto* box = lv_obj_create(parent);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, kColW, kRowH);
        lv_obj_set_pos(box, x, 0);
        lv_obj_set_style_bg_opa(box, selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(box, tok.surface_sel, 0);
        lv_obj_set_style_border_side(box, LV_BORDER_SIDE_FULL, 0);
        lv_obj_set_style_border_width(box, selected ? 1 : 0, 0);
        lv_obj_set_style_border_color(box, tok.accent, 0);
        lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
        const auto packed = (static_cast<intptr_t>(row) << 16) | (col & 0xffff);
        lv_obj_set_user_data(box, reinterpret_cast<void*>(packed));
        lv_obj_add_event_cb(box, cell_clicked_cb, LV_EVENT_CLICKED, this);

        std::string text = cell(col, row);
        if (header && sort_col_ == col) text += sort_asc_ ? " ^" : " v";
        auto* label = lv_label_create(box);
        lv_label_set_text(label, text.c_str());
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_width(label, kColW - 4);
        lv_obj_set_style_text_font(label, font_, 0);
        lv_color_t ink = header ? tok.accent : (selected ? tok.ink : tok.ink_dim);
        lv_obj_set_style_text_color(label, ink, 0);
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 2, 0);
    };

    auto* head = lv_obj_create(grid_);
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, view::kScreenWidth, kRowH);
    lv_obj_set_pos(head, 0, 0);
    lv_obj_set_style_border_side(head, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(head, 1, 0);
    lv_obj_set_style_border_color(head, tok.rule, 0);
    lv_obj_set_style_border_opa(head, LV_OPA_COVER, 0);
    for (int i = 0; i < vis_cols; ++i) {
        const int col = view_col_ + i;
        if (col >= n_cols) break;
        add_cell(head, col, 0, i * kColW);
    }

    for (int r = 0; r < vis_rows; ++r) {
        const int di = view_row_ + r;
        if (di >= n_rows) break;
        auto* line = lv_obj_create(grid_);
        lv_obj_remove_style_all(line);
        lv_obj_set_size(line, view::kScreenWidth, kRowH);
        lv_obj_set_pos(line, 0, kRowH + r * kRowH);
        for (int i = 0; i < vis_cols; ++i) {
            const int col = view_col_ + i;
            if (col >= n_cols) break;
            add_cell(line, col, di + 1, i * kColW);
        }
    }
}

void CsvSheetScreen::cell_clicked_cb(lv_event_t* event) {
    auto* self = static_cast<CsvSheetScreen*>(lv_event_get_user_data(event));
    auto* box = static_cast<lv_obj_t*>(lv_event_get_current_target(event));
    if (!self || !box) return;
    const auto packed = reinterpret_cast<intptr_t>(lv_obj_get_user_data(box));
    const int row = static_cast<int>(packed >> 16);
    const int col = static_cast<int>(packed & 0xffff);
    self->on_cell_clicked(col, row);
}

void CsvSheetScreen::on_cell_clicked(int col, int row) {
    status_note_.clear();
    if (input_ == Input::Cell) close_input(true);
    else if (input_ == Input::Find) close_input(false);
    cursor_col_ = col;
    cursor_row_ = row;
    clamp_cursor();
    if (edit_mode_) {
        begin_cell_edit();
        return;
    }
    if (row == 0) {
        const bool asc = !(sort_col_ == col && sort_asc_);
        sort_column(col, asc);
        return;
    }
    paint();
}

void CsvSheetScreen::move_cursor(int dcol, int drow) {
    status_note_.clear();
    cursor_col_ += dcol;
    cursor_row_ += drow;
    clamp_cursor();
    paint();
}

void CsvSheetScreen::activate_cursor() {
    if (edit_mode_) {
        begin_cell_edit();
        return;
    }
    if (cursor_row_ == 0) {
        const bool asc = !(sort_col_ == cursor_col_ && sort_asc_);
        sort_column(cursor_col_, asc);
        return;
    }
    paint();
}

void CsvSheetScreen::begin_cell_edit() {
    input_ = Input::Cell;
    if (input_ta_) {
        lv_textarea_set_text(input_ta_, cell(cursor_col_, cursor_row_).c_str());
        place_cursor_at_end(input_ta_);
    }
    sync_text_entry();
    paint();
}

void CsvSheetScreen::begin_find() {
    if (input_ == Input::Cell) return;
    input_ = Input::Find;
    if (input_ta_) {
        lv_textarea_set_text(input_ta_, find_query_.c_str());
        place_cursor_at_end(input_ta_);
    }
    sync_text_entry();
    paint();
}

void CsvSheetScreen::close_input(bool commit) {
    if (input_ == Input::Cell && commit && input_ta_) {
        const char* text = lv_textarea_get_text(input_ta_);
        set_cell(cursor_col_, cursor_row_, text ? text : "");
    }
    if (input_ == Input::Find && input_ta_) {
        const char* text = lv_textarea_get_text(input_ta_);
        find_query_ = text ? text : "";
    }
    input_ = Input::None;
    sync_text_entry();
    paint();
}

bool CsvSheetScreen::input_key(uint32_t key) {
    if (!input_ta_) return true;
    if (key == LV_KEY_ESC) {
        const bool was_cell = input_ == Input::Cell;
        close_input(false);
        if (!was_cell) status_note_.clear();
        paint();
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n') {
        if (input_ == Input::Find) {
            const char* text = lv_textarea_get_text(input_ta_);
            find_query_ = text ? text : "";
            find_next();
            return true;
        }
        close_input(true);
        return true;
    }
    if (key == platform::kKeyTab || key == LV_KEY_NEXT) return true;
    if (key == LV_KEY_LEFT) {
        lv_textarea_cursor_left(input_ta_);
        return true;
    }
    if (key == LV_KEY_RIGHT) {
        lv_textarea_cursor_right(input_ta_);
        return true;
    }
    if (key == LV_KEY_UP || key == LV_KEY_DOWN) return true;
    if (key == LV_KEY_BACKSPACE || key == 8) {
        lv_textarea_delete_char(input_ta_);
        return true;
    }
    if (key == LV_KEY_DEL || key == 127) {
        lv_textarea_delete_char_forward(input_ta_);
        return true;
    }
    if (key >= 32 && key < 127) {
        lv_textarea_add_char(input_ta_, static_cast<uint32_t>(key));
        return true;
    }
    return true;
}

void CsvSheetScreen::find_next() {
    if (find_query_.empty()) {
        status_note_ = "no match";
        refresh_status();
        return;
    }
    const int n_cols = cols();
    const int n_pos = (1 + static_cast<int>(rows_.size())) * n_cols;
    if (n_pos <= 0) {
        status_note_ = "no match";
        refresh_status();
        return;
    }
    const int start = cursor_row_ * n_cols + cursor_col_;
    for (int step = 1; step <= n_pos; ++step) {
        const int pos = (start + step) % n_pos;
        const int row = pos / n_cols;
        const int col = pos % n_cols;
        if (contains_ci(cell(col, row), find_query_)) {
            cursor_col_ = col;
            cursor_row_ = row;
            status_note_.clear();
            paint();
            return;
        }
    }
    status_note_ = "no match";
    refresh_status();
}

void CsvSheetScreen::push(Step step) {
    undo_.push_back(std::move(step));
    if (undo_.size() > kUndoCap) undo_.erase(undo_.begin());
    redo_.clear();
    ++epoch_;
    dirty_ = epoch_ != saved_epoch_;
}

void CsvSheetScreen::apply(const Step& step, bool forward) {
    switch (step.kind) {
    case Step::Kind::Cell:
        cell(step.col, step.row) = forward ? step.after : step.before;
        sort_col_ = -1;
        break;
    case Step::Kind::Sort: {
        if (step.perm.size() != rows_.size()) break;
        std::vector<std::vector<std::string>> next(rows_.size());
        if (forward) {
            for (size_t i = 0; i < rows_.size(); ++i) next[i] = std::move(rows_[static_cast<size_t>(step.perm[i])]);
            sort_col_ = step.sort_col_after;
            sort_asc_ = step.sort_asc_after;
        } else {
            for (size_t i = 0; i < rows_.size(); ++i)
                next[static_cast<size_t>(step.perm[i])] = std::move(rows_[i]);
            sort_col_ = step.sort_col_before;
            sort_asc_ = step.sort_asc_before;
        }
        rows_ = std::move(next);
        break;
    }
    case Step::Kind::InsRow:
        if (forward) {
            if (static_cast<int>(rows_.size()) < static_cast<int>(kMaxDataRows))
                rows_.insert(rows_.begin() + step.index, std::vector<std::string>(static_cast<size_t>(cols())));
        } else if (step.index >= 0 && step.index < static_cast<int>(rows_.size())) {
            rows_.erase(rows_.begin() + step.index);
        }
        break;
    case Step::Kind::DelRow:
        if (forward) {
            if (step.index >= 0 && step.index < static_cast<int>(rows_.size())) rows_.erase(rows_.begin() + step.index);
        } else if (step.index >= 0 && step.index <= static_cast<int>(rows_.size())) {
            rows_.insert(rows_.begin() + step.index, step.line);
            pad();
        }
        break;
    case Step::Kind::InsCol:
        if (forward) {
            if (cols() < static_cast<int>(kMaxCols)) {
                header_.insert(header_.begin() + step.index, {});
                for (auto& row : rows_) row.insert(row.begin() + step.index, {});
            }
        } else if (step.index >= 0 && step.index < static_cast<int>(header_.size())) {
            header_.erase(header_.begin() + step.index);
            for (auto& row : rows_) {
                if (step.index < static_cast<int>(row.size())) row.erase(row.begin() + step.index);
            }
        }
        break;
    case Step::Kind::DelCol:
        if (forward) {
            if (step.index >= 0 && step.index < static_cast<int>(header_.size()) && header_.size() > 1) {
                header_.erase(header_.begin() + step.index);
                for (auto& row : rows_) {
                    if (step.index < static_cast<int>(row.size())) row.erase(row.begin() + step.index);
                }
            }
        } else if (step.index >= 0 && step.index <= static_cast<int>(header_.size())) {
            const std::string head = step.line.empty() ? std::string() : step.line[0];
            header_.insert(header_.begin() + step.index, head);
            for (size_t i = 0; i < rows_.size(); ++i) {
                const std::string value = (i + 1 < step.line.size()) ? step.line[i + 1] : std::string();
                if (step.index > static_cast<int>(rows_[i].size())) rows_[i].resize(static_cast<size_t>(step.index));
                rows_[i].insert(rows_[i].begin() + step.index, value);
            }
        }
        break;
    }
    pad();
    clamp_cursor();
}

void CsvSheetScreen::set_cell(int col, int row, const std::string& value) {
    if (cell(col, row) == value) return;
    Step step;
    step.kind = Step::Kind::Cell;
    step.col = col;
    step.row = row;
    step.before = cell(col, row);
    step.after = value;
    cell(col, row) = value;
    sort_col_ = -1;
    push(std::move(step));
}

void CsvSheetScreen::sort_column(int col, bool ascending) {
    if (rows_.empty()) {
        sort_col_ = col;
        sort_asc_ = ascending;
        paint();
        return;
    }
    bool numeric = false;
    bool any = false;
    bool all_numeric = true;
    for (const auto& row : rows_) {
        const std::string& v = col < static_cast<int>(row.size()) ? row[static_cast<size_t>(col)] : kEmpty;
        if (v.empty()) continue;
        any = true;
        if (!is_number(v)) all_numeric = false;
    }
    numeric = any && all_numeric;

    std::vector<int> order(rows_.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = static_cast<int>(i);
    std::stable_sort(order.begin(), order.end(), [&](int ia, int ib) {
        const auto& a = rows_[static_cast<size_t>(ia)];
        const auto& b = rows_[static_cast<size_t>(ib)];
        const std::string& as = col < static_cast<int>(a.size()) ? a[static_cast<size_t>(col)] : kEmpty;
        const std::string& bs = col < static_cast<int>(b.size()) ? b[static_cast<size_t>(col)] : kEmpty;
        if (as.empty() != bs.empty()) return !as.empty();
        if (as.empty()) return false;
        if (numeric) {
            const double na = std::strtod(as.c_str(), nullptr);
            const double nb = std::strtod(bs.c_str(), nullptr);
            if (na == nb) return false;
            return ascending ? na < nb : nb < na;
        }
        const int cmp = ci_cmp(as, bs);
        if (cmp == 0) return false;
        return ascending ? cmp < 0 : cmp > 0;
    });
    if (same_order(order)) {
        sort_col_ = col;
        sort_asc_ = ascending;
        paint();
        return;
    }
    Step step;
    step.kind = Step::Kind::Sort;
    step.perm = order;
    step.sort_col_before = sort_col_;
    step.sort_asc_before = sort_asc_;
    step.sort_col_after = col;
    step.sort_asc_after = ascending;
    std::vector<std::vector<std::string>> next(rows_.size());
    for (size_t i = 0; i < rows_.size(); ++i) next[i] = std::move(rows_[static_cast<size_t>(order[i])]);
    rows_ = std::move(next);
    sort_col_ = col;
    sort_asc_ = ascending;
    push(std::move(step));
    paint();
}

void CsvSheetScreen::insert_row() {
    if (rows_.size() >= kMaxDataRows) {
        show_toast("Row limit");
        return;
    }
    const int at = cursor_row_ <= 0 ? 0 : cursor_row_;
    Step step;
    step.kind = Step::Kind::InsRow;
    step.index = at;
    rows_.insert(rows_.begin() + at, std::vector<std::string>(static_cast<size_t>(cols())));
    cursor_row_ = at + 1;
    sort_col_ = -1;
    push(std::move(step));
    paint();
}

void CsvSheetScreen::delete_row() {
    if (cursor_row_ <= 0) return;
    const int at = cursor_row_ - 1;
    if (at < 0 || at >= static_cast<int>(rows_.size())) return;
    Step step;
    step.kind = Step::Kind::DelRow;
    step.index = at;
    step.line = rows_[static_cast<size_t>(at)];
    rows_.erase(rows_.begin() + at);
    sort_col_ = -1;
    push(std::move(step));
    clamp_cursor();
    paint();
}

void CsvSheetScreen::insert_column() {
    if (cols() >= static_cast<int>(kMaxCols)) {
        show_toast("Column limit");
        return;
    }
    const int at = cursor_col_ + 1;
    Step step;
    step.kind = Step::Kind::InsCol;
    step.index = at;
    header_.insert(header_.begin() + at, {});
    for (auto& row : rows_) {
        if (at > static_cast<int>(row.size())) row.resize(static_cast<size_t>(at));
        row.insert(row.begin() + at, {});
    }
    sort_col_ = -1;
    push(std::move(step));
    paint();
}

void CsvSheetScreen::delete_column() {
    if (cols() <= 1) return;
    const int at = cursor_col_;
    Step step;
    step.kind = Step::Kind::DelCol;
    step.index = at;
    step.line.push_back(at < static_cast<int>(header_.size()) ? header_[static_cast<size_t>(at)] : std::string());
    for (const auto& row : rows_) {
        step.line.push_back(at < static_cast<int>(row.size()) ? row[static_cast<size_t>(at)] : std::string());
    }
    header_.erase(header_.begin() + at);
    for (auto& row : rows_) {
        if (at < static_cast<int>(row.size())) row.erase(row.begin() + at);
    }
    if (sort_col_ == at) sort_col_ = -1;
    else if (sort_col_ > at) --sort_col_;
    push(std::move(step));
    clamp_cursor();
    paint();
}

void CsvSheetScreen::copy_cell() {
    tools::clipboard_set(cell(cursor_col_, cursor_row_));
    show_toast("Copied");
}

void CsvSheetScreen::cut_cell() {
    const std::string cur = cell(cursor_col_, cursor_row_);
    tools::clipboard_set(cur);
    set_cell(cursor_col_, cursor_row_, {});
    show_toast("Cut");
    paint();
}

void CsvSheetScreen::paste_cell() {
    if (!tools::clipboard_has()) return;
    set_cell(cursor_col_, cursor_row_, tools::clipboard_get());
    paint();
}

void CsvSheetScreen::clear_cell() {
    set_cell(cursor_col_, cursor_row_, {});
    paint();
}

void CsvSheetScreen::undo() {
    if (undo_.empty()) return;
    Step step = std::move(undo_.back());
    undo_.pop_back();
    apply(step, false);
    redo_.push_back(std::move(step));
    if (epoch_ > 0) --epoch_;
    dirty_ = epoch_ != saved_epoch_;
    paint();
}

void CsvSheetScreen::redo() {
    if (redo_.empty()) return;
    Step step = std::move(redo_.back());
    redo_.pop_back();
    apply(step, true);
    undo_.push_back(std::move(step));
    ++epoch_;
    dirty_ = epoch_ != saved_epoch_;
    paint();
}

bool CsvSheetScreen::save() {
    std::string err;
    const std::string path = platform::resolve_under_root(root_, rel_, err);
    if (path.empty() || !platform::path_is_under_root(root_, path)) {
        show_toast(err.empty() ? "Path rejected" : err);
        return false;
    }
    const std::string body = tools::write_csv_table(header_, rows_);
    const fs::path dest(path);
    const fs::path tmp = dest.parent_path() / (dest.filename().string() + ".kvxputer.tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            show_toast("Cannot write temp");
            return false;
        }
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
        if (!out) {
            std::error_code ec;
            fs::remove(tmp, ec);
            show_toast("Write failed");
            return false;
        }
    }
    const std::string tmp_s = tmp.string();
    if (!platform::path_is_under_root(root_, tmp_s) || !platform::path_is_under_root(root_, path)) {
        std::error_code ec;
        fs::remove(tmp, ec);
        show_toast("Path rejected");
        return false;
    }
    std::error_code ec;
    fs::rename(tmp, dest, ec);
    if (ec) {
        fs::remove(tmp, ec);
        show_toast("Save failed: " + ec.message());
        return false;
    }
    saved_epoch_ = epoch_;
    dirty_ = false;
    show_toast("Saved");
    return true;
}

void CsvSheetScreen::toggle_edit() {
    if (input_ == Input::Cell) close_input(true);
    edit_mode_ = !edit_mode_;
    paint();
}

void CsvSheetScreen::open_menu() {
    const bool on_header = cursor_row_ <= 0;
    const bool one_col = cols() <= 1;
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({"Copy", view::ICON_INFO, [this]() { copy_cell(); }});
    acts.push_back({"Cut", view::ICON_MINUS, [this]() { cut_cell(); }, true});
    acts.push_back({"Paste", view::ICON_PLUS, [this]() { paste_cell(); }, false, tools::clipboard_has()});
    acts.push_back({"Clear", view::ICON_MINUS, [this]() { clear_cell(); }, true});
    acts.push_back({"Undo", view::ICON_ARROW_BACK, [this]() { undo(); }, false, !undo_.empty()});
    acts.push_back({"Redo", view::ICON_ARROW_RIGHT, [this]() { redo(); }, false, !redo_.empty()});
    acts.push_back({"Find", view::ICON_CH_DISCOVERY, [this]() { begin_find(); }});
    acts.push_back({edit_mode_ ? "Turn edit mode off" : "Turn edit mode on", view::ICON_PDA_NOTES,
                    [this]() { toggle_edit(); }});
    acts.push_back({"Sort ascending", view::ICON_ARROW_UP, [this]() { sort_column(cursor_col_, true); }});
    acts.push_back({"Sort descending", view::ICON_ARROW_DOWN, [this]() { sort_column(cursor_col_, false); }});
    acts.push_back({"Insert row", view::ICON_PLUS, [this]() { insert_row(); }});
    acts.push_back({"Delete row", view::ICON_MINUS, [this]() { delete_row(); }, true, !on_header});
    acts.push_back({"Insert column", view::ICON_PLUS, [this]() { insert_column(); }});
    acts.push_back({"Delete column", view::ICON_MINUS, [this]() { delete_column(); }, true, !one_col});
    acts.push_back({"Save", view::ICON_CHECK, [this]() { save(); }});
    open_context_menu(col_name(cursor_col_) + std::to_string(cursor_row_), std::move(acts));
}

void CsvSheetScreen::request_leave(bool home) {
    auto go = [this, home]() {
        if (home) view_model().go_home();
        else view_model().go_back();
    };
    if (!dirty_) {
        go();
        return;
    }
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({"Save", view::ICON_CHECK, [this, go]() {
                        if (save()) go();
                    }});
    acts.push_back({"Discard", view::ICON_MINUS, [go]() { go(); }, true});
    open_context_menu("Save changes?", std::move(acts));
}

const char* CsvSheetScreen::typing_hint() const {
    if (input_ == Input::Find) return "Find  Enter next  Esc close";
    if (input_ == Input::Cell) return "Edit cell  Enter keep  Esc cancel";
    return nullptr;
}

std::array<view::widgets::ActionSlot, 5> CsvSheetScreen::nav_actions() {
    return {{
        {view::ICON_ARROW_BACK, [this]() { handle_key(LV_KEY_ESC); }},
        {view::ICON_CH_TOOLS, [this]() { open_menu(); }},
        {view::ICON_PDA_NOTES, [this]() { toggle_edit(); }},
        {view::ICON_CHECK, [this]() { save(); }},
        {view::ICON_HOUSE, [this]() {
             if (input_ == Input::Cell) close_input(true);
             else if (input_ == Input::Find) close_input(false);
             request_leave(true);
         }},
    }};
}

bool CsvSheetScreen::handle_key(uint32_t key) {
    if (context_menu_open()) return false;
    if (input_ != Input::None) return input_key(key);

    if (key == platform::kKeyTab || key == LV_KEY_NEXT) {
        begin_find();
        return true;
    }
    if (key == LV_KEY_LEFT) {
        move_cursor(-1, 0);
        return true;
    }
    if (key == LV_KEY_RIGHT) {
        move_cursor(1, 0);
        return true;
    }
    if (key == LV_KEY_UP) {
        move_cursor(0, -1);
        return true;
    }
    if (key == LV_KEY_DOWN) {
        move_cursor(0, 1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n') {
        activate_cursor();
        return true;
    }
    if (key == LV_KEY_ESC) {
        if (edit_mode_) {
            edit_mode_ = false;
            paint();
            return true;
        }
        request_leave(false);
        return true;
    }
    return false;
}

} // namespace screen

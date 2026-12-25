#include "csv_sheet_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "clipboard.h"
#include "csv_util.h"
#include "fs_root.h"
#include "kvx_style.h"
#include "menu_icons.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <system_error>

namespace screen {
namespace {

namespace fs = std::filesystem;

// Large profile: smaller table font and tighter rows (as in the wardrive table); library
// mode adds a live detail pane for the selected row under the grid.
constexpr int kRowH = ui::kLarge ? 28 : ui::px(16);
constexpr int kTableFont = ui::kLarge ? 10 : 12;
constexpr int kPreviewH = ui::kLarge ? 196 : 0;
constexpr int kColW = ui::px(76);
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
                               std::string rel, std::string bytes, bool start_edit, bool library_mode)
    : KvxScreen(view_model, assets), root_(std::move(root)), rel_(std::move(rel)), edit_mode_(start_edit),
      library_mode_(library_mode) {
    if (library_mode_) edit_mode_ = false;
    auto table = tools::parse_csv_table(bytes, kMaxCols, kMaxDataRows);
    header_ = std::move(table.header);
    rows_ = std::move(table.rows);
    truncated_ = table.truncated;
    if (header_.empty()) header_.push_back({});
    pad();
    if (library_mode_) rebuild_visible();
    init();
}

CsvSheetScreen::~CsvSheetScreen() {
    platform::set_text_entry(false);
}

void CsvSheetScreen::set_library_nav_mid(const char* icon6, LibraryRowFn on6, const char* icon7,
                                        LibraryRowFn on7) {
    library_nav6_icon_ = icon6;
    library_nav6_ = std::move(on6);
    library_nav7_icon_ = icon7;
    library_nav7_ = std::move(on7);
    rebuild_action_bar();
}

void CsvSheetScreen::set_library_nav8(const char* icon, LibraryBackFn on8) {
    library_nav8_icon_ = icon;
    library_nav8_ = std::move(on8);
    rebuild_action_bar();
}

void CsvSheetScreen::on_shown() {
    sync_text_entry();
}

int CsvSheetScreen::cols() const {
    return std::max(1, static_cast<int>(header_.size()));
}

int CsvSheetScreen::data_row_count() const {
    if (library_mode_) return static_cast<int>(visible_.size());
    return static_cast<int>(rows_.size());
}

int CsvSheetScreen::real_data_index(int display_row) const {
    if (display_row <= 0) return -1;
    const int di = display_row - 1;
    if (library_mode_) {
        if (di < 0 || di >= static_cast<int>(visible_.size())) return -1;
        return visible_[static_cast<size_t>(di)];
    }
    if (di < 0 || di >= static_cast<int>(rows_.size())) return -1;
    return di;
}

const std::string& CsvSheetScreen::library_cell(int data_row, int col) const {
    if (data_row < 0 || data_row >= static_cast<int>(rows_.size())) return kEmpty;
    const auto& r = rows_[static_cast<size_t>(data_row)];
    if (col < 0 || col >= static_cast<int>(r.size())) return kEmpty;
    return r[static_cast<size_t>(col)];
}

int CsvSheetScreen::library_col_index(const char* header_name) const {
    if (!header_name) return -1;
    for (size_t i = 0; i < header_.size(); ++i) {
        if (header_[i] == header_name) return static_cast<int>(i);
    }
    return -1;
}

std::string& CsvSheetScreen::cell(int col, int row) {
    if (row <= 0) {
        if (col < 0 || col >= static_cast<int>(header_.size())) header_.resize(static_cast<size_t>(std::max(col + 1, 1)));
        return header_[static_cast<size_t>(col)];
    }
    const int i = real_data_index(row);
    if (i < 0 || i >= static_cast<int>(rows_.size())) return header_[0];
    auto& r = rows_[static_cast<size_t>(i)];
    if (col < 0 || col >= static_cast<int>(r.size())) r.resize(static_cast<size_t>(std::max(col + 1, 1)));
    return r[static_cast<size_t>(col)];
}

const std::string& CsvSheetScreen::cell(int col, int row) const {
    if (row <= 0) {
        if (col < 0 || col >= static_cast<int>(header_.size())) return kEmpty;
        return header_[static_cast<size_t>(col)];
    }
    const int i = real_data_index(row);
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
    const int max_row = data_row_count();
    if (cursor_row_ < 0) cursor_row_ = 0;
    if (cursor_row_ > max_row) cursor_row_ = max_row;
}

int CsvSheetScreen::measure_text_px(const std::string& text) const {
    const lv_font_t* font = font_ ? font_ : KVX_FONT(12);
    lv_point_t size{};
    lv_text_get_size(&size, text.c_str(), font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return static_cast<int>(size.x);
}

int CsvSheetScreen::col_width(int col) const {
    if (library_mode_ && col >= 0 && col < static_cast<int>(col_widths_.size())) {
        return col_widths_[static_cast<size_t>(col)];
    }
    return kColW;
}

void CsvSheetScreen::rebuild_col_widths() {
    col_widths_.clear();
    if (!library_mode_) return;
    const int n = cols();
    col_widths_.assign(static_cast<size_t>(n), ui::px(24));
    auto grow = [&](int col, const std::string& text) {
        if (col < 0 || col >= n) return;
        // Pad for cell inset (2px each side) so the full string fits without wrap/dot.
        const int need = std::max(ui::px(24), measure_text_px(text) + ui::px(8));
        if (need > col_widths_[static_cast<size_t>(col)]) {
            col_widths_[static_cast<size_t>(col)] = need;
        }
    };
    for (int c = 0; c < n; ++c) grow(c, header_text(c));
    const int n_rows = data_row_count();
    for (int r = 0; r < n_rows; ++r) {
        for (int c = 0; c < n; ++c) grow(c, view::detail_value(cell(c, 0), cell(c, r + 1)));
    }
}

void CsvSheetScreen::ensure_visible() {
    if (library_mode_ && !col_widths_.empty()) {
        if (cursor_col_ < view_col_) view_col_ = cursor_col_;
        while (view_col_ < cursor_col_) {
            int span = 0;
            for (int c = view_col_; c <= cursor_col_; ++c) span += col_width(c);
            if (span <= view::kScreenWidth) break;
            ++view_col_;
        }
        if (view_col_ < 0) view_col_ = 0;
    } else {
        const int vis_cols = std::max(ui::px(1), view::kScreenWidth / kColW);
        if (cursor_col_ < view_col_) view_col_ = cursor_col_;
        if (cursor_col_ >= view_col_ + vis_cols) view_col_ = cursor_col_ - vis_cols + 1;
        if (view_col_ < 0) view_col_ = 0;
    }

    const int grid_top = input_ == Input::None ? ui::px(34) : ui::px(56);
    const int grid_h = std::max(kRowH, view::kContentHeight - grid_top - (preview_ ? kPreviewH : 0));
    const int vis_rows = std::max(1, (grid_h - kRowH) / kRowH);
    if (cursor_row_ == 0) return;
    const int di = cursor_row_ - 1;
    if (di < view_row_) view_row_ = di;
    if (di >= view_row_ + vis_rows) view_row_ = di - vis_rows + 1;
    if (view_row_ < 0) view_row_ = 0;
}

std::string CsvSheetScreen::header_text(int col) const {
    const std::string& name = header_[static_cast<size_t>(col)];
    return library_mode_ ? view::detail_label(name) : name; // library_col_index() needs the English name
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
    if (edit_mode_ && !library_mode_) text += std::string(" ") + trc("state", "edit");
    if (library_mode_) {
        const int filters = count_active_predicates(filter_preds_);
        const int searches = count_active_predicates(search_preds_);
        text += "  " + sfmt(trn("%d row", "%d rows", static_cast<unsigned long>(data_row_count())), data_row_count());
        if (filters > 0) text += "  f" + std::to_string(filters); // i18n-ignore: code
        if (searches > 0) text += "  s" + std::to_string(searches); // i18n-ignore: code
        if (!base_status_note_.empty()) text += "  " + base_status_note_;
        if (!status_note_.empty()) text += "  " + status_note_;
    } else if (!status_note_.empty()) {
        text += "  " + status_note_;
    } else if (truncated_) {
        text += std::string("  ") + tr("truncated");
    }
    lv_label_set_text(status_, text.c_str());
}

void CsvSheetScreen::sync_text_entry() {
    platform::set_text_entry(input_ != Input::None);
}

void CsvSheetScreen::build() {
    const std::string title = rel_.empty() ? "CSV" : fs::path(rel_).filename().string();
    make_header(content(), title.c_str());
    const auto tok = tokens();
    font_ = assets().load_standard_font(kTableFont);
    if (!font_) font_ = KVX_FONT(12);
    if (library_mode_) rebuild_col_widths();

    status_ = lv_label_create(content());
    lv_obj_set_style_text_font(status_, font_, 0);
    lv_obj_set_style_text_color(status_, tok.ink_dim, 0);
    lv_label_set_long_mode(status_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(status_, view::kScreenWidth - ui::px(8));
    lv_obj_set_pos(status_, ui::px(4), ui::px(18));

    input_ta_ = view::make_line_input(content(), tok, font_, view::kScreenWidth - ui::px(8));
    lv_obj_set_pos(input_ta_, ui::px(4), ui::px(34));
    lv_obj_add_flag(input_ta_, LV_OBJ_FLAG_HIDDEN);

    grid_ = lv_obj_create(content());
    lv_obj_remove_style_all(grid_);
    lv_obj_clear_flag(grid_, LV_OBJ_FLAG_SCROLLABLE);

    if (kPreviewH > 0 && library_mode_) {
        preview_ = lv_obj_create(content());
        lv_obj_remove_style_all(preview_);
        lv_obj_set_size(preview_, view::kScreenWidth, kPreviewH);
        lv_obj_align(preview_, LV_ALIGN_BOTTOM_LEFT, 0, 0);
        lv_obj_set_style_bg_color(preview_, tok.surface, 0);
        lv_obj_set_style_bg_opa(preview_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_side(preview_, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_width(preview_, ui::px(1), 0);
        lv_obj_set_style_border_color(preview_, tok.accent, 0);
        lv_obj_set_style_pad_hor(preview_, ui::px(4), 0);
        lv_obj_set_style_pad_ver(preview_, ui::px(3), 0);
        lv_obj_set_style_pad_row(preview_, ui::px(1), 0);
        lv_obj_set_style_pad_column(preview_, ui::px(6), 0);
        lv_obj_set_flex_flow(preview_, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_clear_flag(preview_, LV_OBJ_FLAG_SCROLLABLE);
    }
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

    const int grid_top = typing ? ui::px(56) : ui::px(34);
    const int grid_h = std::max(kRowH, view::kContentHeight - grid_top - (preview_ ? kPreviewH : 0));
    lv_obj_set_pos(grid_, 0, grid_top);
    lv_obj_set_size(grid_, view::kScreenWidth, grid_h);
    lv_obj_clean(grid_);

    const int vis_rows = std::max(1, (grid_h - kRowH) / kRowH);
    const int n_cols = cols();
    const int n_rows = data_row_count();
    if (library_mode_ && col_widths_.size() != static_cast<size_t>(n_cols)) rebuild_col_widths();

    auto add_cell = [&](lv_obj_t* parent, int col, int row, int x, int w) {
        const bool header = row == 0;
        const bool selected = col == cursor_col_ && row == cursor_row_;
        auto* box = lv_obj_create(parent);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, w, kRowH);
        lv_obj_set_pos(box, x, 0);
        lv_obj_set_style_bg_opa(box, selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(box, tok.surface_sel, 0);
        lv_obj_set_style_border_side(box, LV_BORDER_SIDE_FULL, 0);
        lv_obj_set_style_border_width(box, selected ? ui::px(1) : 0, 0);
        lv_obj_set_style_border_color(box, tok.accent, 0);
        lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
        const auto packed = (static_cast<intptr_t>(row) << 16) | (col & 0xffff);
        lv_obj_set_user_data(box, reinterpret_cast<void*>(packed));
        lv_obj_add_event_cb(box, cell_clicked_cb, LV_EVENT_CLICKED, this);

        std::string text = header          ? header_text(col)
                           : library_mode_ ? view::detail_value(cell(col, 0), cell(col, row))
                                           : cell(col, row);
        if (header && sort_col_ == col) text += sort_asc_ ? " ^" : " v";
        auto* label = lv_label_create(box);
        lv_label_set_text(label, text.c_str());
        // Library sheets size columns to the full string; never wrap or ellipsize.
        // Files editor keeps the fixed-width clip/dot behavior.
        if (library_mode_) {
            lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
            lv_obj_set_width(label, std::max(ui::px(1), w - ui::px(4)));
        } else {
            lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
            lv_obj_set_width(label, kColW - ui::px(4));
        }
        lv_obj_set_style_text_font(label, font_, 0);
        lv_color_t ink = header && !(selected && ui::kLarge) ? tok.accent : (selected ? tok.ink : tok.ink_dim);
        if (!header && col >= 0 && col < static_cast<int>(header_.size()) &&
            header_[static_cast<size_t>(col)] == "PMF" && text == "none") {
            ink = lv_color_hex(0xFF1744);
        }
        lv_obj_set_style_text_color(label, ink, 0);
        lv_obj_align(label, LV_ALIGN_LEFT_MID, ui::px(2), 0);
    };

    auto paint_row = [&](lv_obj_t* line, int row) {
        int x = 0;
        for (int col = view_col_; col < n_cols; ++col) {
            const int w = col_width(col);
            if (x >= view::kScreenWidth) break;
            add_cell(line, col, row, x, w);
            x += w;
        }
    };

    auto* head = lv_obj_create(grid_);
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, view::kScreenWidth, kRowH);
    lv_obj_set_pos(head, 0, 0);
    lv_obj_set_style_border_side(head, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(head, ui::px(1), 0);
    lv_obj_set_style_border_color(head, tok.rule, 0);
    lv_obj_set_style_border_opa(head, LV_OPA_COVER, 0);
    paint_row(head, 0);

    for (int r = 0; r < vis_rows; ++r) {
        const int di = view_row_ + r;
        if (di >= n_rows) break;
        auto* line = lv_obj_create(grid_);
        lv_obj_remove_style_all(line);
        lv_obj_set_size(line, view::kScreenWidth, kRowH);
        lv_obj_set_pos(line, 0, kRowH + r * kRowH);
        paint_row(line, di + 1);
    }
    paint_preview();
}

void CsvSheetScreen::paint_preview() {
    if (!preview_) return;
    lv_obj_clean(preview_);
    const auto tok = tokens();
    const int line_h = lv_font_get_line_height(font_);
    auto add_label = [&](const std::string& text, lv_color_t color, int width) {
        auto* label = lv_label_create(preview_);
        view::set_label_text(label, text.c_str());
        lv_obj_set_style_text_font(label, font_, 0);
        lv_obj_set_style_text_color(label, color, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_size(label, width, line_h);
        return label;
    };
    const int row = cursor_row_;
    if (row <= 0 || row > data_row_count()) {
        add_label(tr("Select a row to see its details here."), tok.ink_dim, LV_PCT(100));
        return;
    }
    // Header line: the row's first column (usually its name), then two columns of fields.
    add_label(view::detail_value(cell(0, 0), cell(0, row)), tok.accent, LV_PCT(100));
    // Two key/value pairs per line: 4 labels and 3 column gaps inside the padded pane.
    const int half = (view::kScreenWidth - ui::px(8) - 3 * ui::px(6)) / 2;
    const int key_w = half * 2 / 5;
    const int max_fields = std::max(2, ((kPreviewH - ui::px(6)) / (line_h + ui::px(1)) - 1) * 2);
    int shown = 0;
    for (int c = 1; c < cols() && shown < max_fields; ++c) {
        const std::string value = view::detail_value(cell(c, 0), cell(c, row));
        if (value.empty()) continue;
        add_label(header_text(c), tok.ink_dim, key_w);
        add_label(value, tok.ink, half - key_w);
        ++shown;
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
    if (library_mode_) {
        paint();
        return;
    }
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
    if (library_mode_) {
        if (cursor_row_ > 0 && library_enter_) {
            const int ri = real_data_index(cursor_row_);
            if (ri >= 0) library_enter_(ri);
        }
        return;
    }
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
        if (commit && predicate_edit_ != PredicateKind::None) {
            auto& preds = predicate_edit_ == PredicateKind::Filter ? filter_preds_ : search_preds_;
            // Replace any existing predicate for this column (or any-column).
            preds.erase(std::remove_if(preds.begin(), preds.end(),
                                       [this](const Predicate& p) { return p.col == predicate_edit_col_; }),
                        preds.end());
            if (!find_query_.empty()) {
                preds.push_back({predicate_edit_col_, find_query_});
            }
            predicate_edit_ = PredicateKind::None;
            predicate_edit_col_ = -1;
            rebuild_visible();
            clamp_cursor();
        }
    }
    if (!commit && predicate_edit_ != PredicateKind::None) {
        predicate_edit_ = PredicateKind::None;
        predicate_edit_col_ = -1;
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
            if (predicate_edit_ != PredicateKind::None) {
                close_input(true);
                return true;
            }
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
        status_note_ = tr("no match");
        refresh_status();
        return;
    }
    const int n_cols = cols();
    const int n_pos = (1 + data_row_count()) * n_cols;
    if (n_pos <= 0) {
        status_note_ = tr("no match");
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
    status_note_ = tr("no match");
    refresh_status();
}

void CsvSheetScreen::push(Step step) {
    if (library_mode_) return;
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
    if (library_mode_) return;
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
    if (library_mode_) return;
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
    if (library_mode_) return;
    if (rows_.size() >= kMaxDataRows) {
        show_toast("Row limit"); // i18n-ignore: error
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
    if (library_mode_) return;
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
    if (library_mode_) return;
    if (cols() >= static_cast<int>(kMaxCols)) {
        show_toast("Column limit"); // i18n-ignore: error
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
    if (library_mode_) return;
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
    show_toast(tr("Copied"));
}

void CsvSheetScreen::cut_cell() {
    if (library_mode_) return;
    const std::string cur = cell(cursor_col_, cursor_row_);
    tools::clipboard_set(cur);
    set_cell(cursor_col_, cursor_row_, {});
    show_toast(trc("done", "Cut"));
    paint();
}

void CsvSheetScreen::paste_cell() {
    if (library_mode_) return;
    if (!tools::clipboard_has()) return;
    set_cell(cursor_col_, cursor_row_, tools::clipboard_get());
    paint();
}

void CsvSheetScreen::clear_cell() {
    if (library_mode_) return;
    set_cell(cursor_col_, cursor_row_, {});
    paint();
}

void CsvSheetScreen::undo() {
    if (library_mode_) return;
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
    if (library_mode_) return;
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
    if (library_mode_) return false;
    std::string err;
    const std::string path = platform::resolve_under_root(root_, rel_, err);
    if (path.empty() || !platform::path_is_under_root(root_, path)) {
        show_toast(err.empty() ? "Path rejected" : err); // i18n-ignore: error
        return false;
    }
    const std::string body = tools::write_csv_table(header_, rows_);
    const fs::path dest(path);
    const fs::path tmp = dest.parent_path() / (dest.filename().string() + ".kvxputer.tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            show_toast("Cannot write temp"); // i18n-ignore: error
            return false;
        }
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
        if (!out) {
            std::error_code ec;
            fs::remove(tmp, ec);
            show_toast("Write failed"); // i18n-ignore: error
            return false;
        }
    }
    const std::string tmp_s = tmp.string();
    if (!platform::path_is_under_root(root_, tmp_s) || !platform::path_is_under_root(root_, path)) {
        std::error_code ec;
        fs::remove(tmp, ec);
        show_toast("Path rejected"); // i18n-ignore: error
        return false;
    }
    std::error_code ec;
    fs::rename(tmp, dest, ec);
    if (ec) {
        fs::remove(tmp, ec);
        show_toast("Save failed: " + ec.message()); // i18n-ignore: error
        return false;
    }
    saved_epoch_ = epoch_;
    dirty_ = false;
    show_toast(tr("Saved"));
    return true;
}

void CsvSheetScreen::toggle_edit() {
    if (library_mode_) return;
    if (input_ == Input::Cell) close_input(true);
    edit_mode_ = !edit_mode_;
    paint();
}

void CsvSheetScreen::open_menu() {
    if (library_mode_) {
        std::vector<view::widgets::ContextAction> acts;
        acts.push_back({tr("Filter"), view::ICON_CH_DISCOVERY, [this]() { open_predicate_menu(PredicateKind::Filter); }});
        acts.push_back({tr("Search"), view::ICON_CH_DISCOVERY, [this]() { open_predicate_menu(PredicateKind::Search); }});
        acts.push_back({tr("Copy"), view::ICON_INFO, [this]() { copy_cell(); }});
        if (library_extras_) {
            const int ri = real_data_index(cursor_row_);
            if (ri >= 0) {
                auto extras = library_extras_(ri);
                for (auto& a : extras) acts.push_back(std::move(a));
            }
        }
        if (library_nav8_) {
            acts.push_back({tr("Home"), view::ICON_HOUSE, [this]() { view_model().go_home(); }});
        }
        open_context_menu(col_name(cursor_col_) + std::to_string(cursor_row_), std::move(acts));
        return;
    }
    const bool on_header = cursor_row_ <= 0;
    const bool one_col = cols() <= 1;
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({tr("Copy"), view::ICON_INFO, [this]() { copy_cell(); }});
    acts.push_back({tr("Cut"), view::ICON_MINUS, [this]() { cut_cell(); }, true});
    acts.push_back({tr("Paste"), view::ICON_PLUS, [this]() { paste_cell(); }, false, tools::clipboard_has()});
    acts.push_back({tr("Clear"), view::ICON_MINUS, [this]() { clear_cell(); }, true});
    acts.push_back({tr("Undo"), view::ICON_ARROW_BACK, [this]() { undo(); }, false, !undo_.empty()});
    acts.push_back({tr("Redo"), view::ICON_ARROW_RIGHT, [this]() { redo(); }, false, !redo_.empty()});
    acts.push_back({tr("Find"), view::ICON_CH_DISCOVERY, [this]() { begin_find(); }});
    acts.push_back({edit_mode_ ? tr("Turn edit mode off") : tr("Turn edit mode on"), view::ICON_PDA_NOTES,
                    [this]() { toggle_edit(); }});
    acts.push_back({tr("Sort ascending"), view::ICON_ARROW_UP, [this]() { sort_column(cursor_col_, true); }});
    acts.push_back({tr("Sort descending"), view::ICON_ARROW_DOWN, [this]() { sort_column(cursor_col_, false); }});
    acts.push_back({tr("Insert row"), view::ICON_PLUS, [this]() { insert_row(); }});
    acts.push_back({tr("Delete row"), view::ICON_MINUS, [this]() { delete_row(); }, true, !on_header});
    acts.push_back({tr("Insert column"), view::ICON_PLUS, [this]() { insert_column(); }});
    acts.push_back({tr("Delete column"), view::ICON_MINUS, [this]() { delete_column(); }, true, !one_col});
    acts.push_back({tr("Save"), view::ICON_CHECK, [this]() { save(); }});
    open_context_menu(col_name(cursor_col_) + std::to_string(cursor_row_), std::move(acts));
}

void CsvSheetScreen::request_leave(bool home) {
    if (library_mode_) {
        if (home) {
            view_model().go_home();
            return;
        }
        if (library_back_) {
            library_back_();
            return;
        }
        view_model().go_back();
        return;
    }
    auto go = [this, home]() {
        if (home) view_model().go_home();
        else view_model().go_back();
    };
    if (!dirty_) {
        go();
        return;
    }
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back({tr("Save"), view::ICON_CHECK, [this, go]() {
                        if (save()) go();
                    }});
    acts.push_back({tr("Discard"), view::ICON_MINUS, [go]() { go(); }, true});
    open_context_menu(tr("Save changes?"), std::move(acts));
}

const char* CsvSheetScreen::typing_hint() const {
    if (input_ == Input::Find) {
        // i18n: max 264 px at 11
        if (predicate_edit_ == PredicateKind::Filter) return tr("Filter  Enter set  Esc cancel");
        // i18n: max 264 px at 11
        if (predicate_edit_ == PredicateKind::Search) return tr("Search  Enter set  Esc cancel");
        // i18n: max 264 px at 11
        return tr("Find  Enter next  Esc close");
    }
    // i18n: max 264 px at 11
    if (input_ == Input::Cell) return tr("Edit cell  Enter keep  Esc cancel");
    return nullptr;
}

std::array<view::widgets::ActionSlot, 5> CsvSheetScreen::nav_actions() {
    if (library_mode_) {
        auto run_nav = [this](const LibraryRowFn& fn) {
            if (!fn) return;
            const int ri = real_data_index(cursor_row_);
            if (ri >= 0) fn(ri);
        };
        std::function<void()> on8 = [this]() {
            if (input_ == Input::Find) close_input(false);
            request_leave(true);
        };
        const char* icon8 = view::ICON_HOUSE;
        if (library_nav8_) {
            on8 = library_nav8_;
            icon8 = library_nav8_icon_ ? library_nav8_icon_ : view::ICON_CH_TOOLS;
        }
        return {{
            {view::ICON_ARROW_BACK, [this]() { handle_key(LV_KEY_ESC); }},
            {view::ICON_CH_TOOLS, [this]() { open_menu(); }},
            {library_nav6_icon_, [this, run_nav]() { run_nav(library_nav6_); }},
            {library_nav7_icon_, [this, run_nav]() { run_nav(library_nav7_); }},
            {icon8, std::move(on8)},
        }};
    }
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
    if (library_mode_ && library_key_ && library_key_(key)) return true;

    if (key == platform::kKeyTab || key == LV_KEY_NEXT) {
        if (library_mode_) open_menu();
        else begin_find();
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
        if (library_mode_) {
            request_leave(false);
            return true;
        }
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

int CsvSheetScreen::count_active_predicates(const std::vector<Predicate>& preds) const {
    int n = 0;
    for (const auto& p : preds) {
        if (!p.text.empty()) ++n;
    }
    return n;
}

bool CsvSheetScreen::row_matches_predicates(int row_index, const std::vector<Predicate>& preds,
                                            bool require_all) const {
    if (preds.empty()) return true;
    bool any_active = false;
    bool any_match = false;
    for (const auto& p : preds) {
        if (p.text.empty()) continue;
        any_active = true;
        bool hit = false;
        if (p.col < 0) {
            for (int c = 0; c < cols(); ++c) {
                const auto& r = rows_[static_cast<size_t>(row_index)];
                const std::string& v =
                    c < static_cast<int>(r.size()) ? r[static_cast<size_t>(c)] : kEmpty;
                if (contains_ci(v, p.text)) {
                    hit = true;
                    break;
                }
            }
        } else {
            const auto& r = rows_[static_cast<size_t>(row_index)];
            const std::string& v =
                p.col < static_cast<int>(r.size()) ? r[static_cast<size_t>(p.col)] : kEmpty;
            hit = contains_ci(v, p.text);
        }
        if (require_all && !hit) return false;
        if (!require_all && hit) any_match = true;
    }
    if (!any_active) return true;
    return require_all ? true : any_match;
}

void CsvSheetScreen::rebuild_visible() {
    visible_.clear();
    for (size_t i = 0; i < rows_.size(); ++i) {
        if (!row_matches_predicates(static_cast<int>(i), filter_preds_, true)) continue;
        if (!row_matches_predicates(static_cast<int>(i), search_preds_, false)) continue;
        visible_.push_back(static_cast<int>(i));
    }
    if (library_mode_ && font_) rebuild_col_widths();
}

std::string CsvSheetScreen::predicate_label(const Predicate& p, const char* fallback) const {
    std::string name = fallback ? fallback : tr("Any column");
    if (p.col >= 0 && p.col < static_cast<int>(header_.size()) && !header_[static_cast<size_t>(p.col)].empty()) {
        name = header_text(p.col);
    } else if (p.col < 0) {
        name = tr("Any column");
    }
    if (p.text.empty()) return name;
    return name + ": " + p.text;
}

void CsvSheetScreen::begin_predicate_edit(PredicateKind kind, int col) {
    predicate_edit_ = kind;
    predicate_edit_col_ = col;
    // Seed the input with the existing predicate text for this column, if any.
    find_query_.clear();
    const auto& preds = kind == PredicateKind::Filter ? filter_preds_ : search_preds_;
    for (const auto& p : preds) {
        if (p.col == col) {
            find_query_ = p.text;
            break;
        }
    }
    begin_find();
}

void CsvSheetScreen::open_predicate_menu(PredicateKind kind) {
    auto& preds = kind == PredicateKind::Filter ? filter_preds_ : search_preds_;
    auto find_pred = [&](int col) -> Predicate {
        for (const auto& p : preds) {
            if (p.col == col) return p;
        }
        return {};
    };

    std::vector<view::widgets::ContextAction> acts;
    {
        Predicate any = find_pred(-1);
        any.col = -1;
        acts.push_back({predicate_label(any, tr("Any column")), view::ICON_CH_DISCOVERY,
                        [this, kind]() { begin_predicate_edit(kind, -1); }});
    }
    for (int c = 0; c < cols(); ++c) {
        Predicate p = find_pred(c);
        p.col = c;
        const std::string label =
            predicate_label(p, header_[static_cast<size_t>(c)].empty() ? col_name(c).c_str()
                                                                       : header_text(c).c_str());
        acts.push_back({label, view::ICON_INFO, [this, kind, c]() { begin_predicate_edit(kind, c); }});
    }
    acts.push_back({tr("Clear"), view::ICON_MINUS,
                    [this, kind]() {
                        if (kind == PredicateKind::Filter) filter_preds_.clear();
                        else search_preds_.clear();
                        rebuild_visible();
                        clamp_cursor();
                        paint();
                    },
                    true});
    open_context_menu(kind == PredicateKind::Filter ? tr("Filter") : tr("Search"), std::move(acts));
}

} // namespace screen

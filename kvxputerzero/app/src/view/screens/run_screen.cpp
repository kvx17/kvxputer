#include "run_screen.h"

#include "i18n.h"
#include "asset_manager.h"
#include "instrument.h"
#include "kvx_style.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cctype>

namespace screen {
namespace {

constexpr int kLogLabelWidth = view::kScreenWidth - ui::px(22);
constexpr int kAvgCharPx = ui::px(7); // montserrat 12 ≈ 6–8px; keep rows clipped cleanly

void poll_cb(lv_timer_t* t) {
    auto* self = static_cast<RunScreen*>(lv_timer_get_user_data(t));
    if (self) self->flush_pending();
}

// Map a worker's free-text status to a glanceable chip (word + color).
void chip_for_status(const std::string& status, const char** word, view::StatusPillKind* kind) {
    auto has = [&](const char* s) { return status.find(s) != std::string::npos; };
    if (has("error") || has("fail") || has("could not") || has("rejected") || has("invalid")) {
        *word = "FAILED"; // i18n-ignore: error
        *kind = view::StatusPillKind::Error;
    } else if (has("stopped") || has("cancelled")) {
        *word = N_("STOP");
        *kind = view::StatusPillKind::Idle;
    } else if (has("finished") || has("done")) {
        *word = N_("DONE");
        *kind = view::StatusPillKind::Ok;
    } else {
        *word = N_("LIVE");
        *kind = view::StatusPillKind::Busy;
    }
}

void append_wrapped_rows(std::vector<std::string>& out, const std::string& text) {
    // Split on newlines first so a multi-line nmcli blob becomes one row per line.
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string piece = text.substr(start, end - start);
        while (!piece.empty() && (piece.back() == '\r' || piece.back() == ' ')) piece.pop_back();
        size_t lead = 0;
        while (lead < piece.size() &&
               (piece[lead] == ' ' || piece[lead] == '\t' || piece[lead] == '\r'))
            ++lead;
        if (lead > 0) piece.erase(0, lead);

        if (piece.empty()) {
            if (end == text.size()) break;
            start = end + 1;
            continue;
        }

        const size_t max_chars = static_cast<size_t>(std::max(8, kLogLabelWidth / kAvgCharPx));
        while (piece.size() > max_chars) {
            size_t cut = max_chars;
            // Prefer a break near a space so words stay readable.
            for (size_t i = max_chars; i > max_chars / 2; --i) {
                if (std::isspace(static_cast<unsigned char>(piece[i]))) {
                    cut = i;
                    break;
                }
            }
            while ((static_cast<unsigned char>(piece[cut]) & 0xC0) == 0x80) --cut; // keep UTF-8 characters whole
            out.push_back(piece.substr(0, cut));
            piece.erase(0, cut);
            while (!piece.empty() && std::isspace(static_cast<unsigned char>(piece.front())))
                piece.erase(piece.begin());
        }
        if (!piece.empty()) out.push_back(std::move(piece));

        if (end == text.size()) break;
        start = end + 1;
    }
}

} // namespace

RunScreen::RunScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets, std::string title,
                     WorkerFn worker, DoneFn on_done, std::string help)
    : KvxScreen(view_model, assets), title_(std::move(title)), worker_(std::move(worker)),
      on_done_(std::move(on_done)), help_body_(std::move(help)) {
    init();
}

RunScreen::~RunScreen() {
    stop_worker();
    if (poll_timer_) {
        lv_timer_delete(poll_timer_);
        poll_timer_ = nullptr;
    }
}

void RunScreen::build() {
    make_header(content(), title_.c_str());
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);

    status_chip_ = view::widgets::make_status_chip(content(), tr("LIVE"), view::StatusPillKind::Busy, font, tok);

    status_label_ = lv_label_create(content());
    lv_label_set_text(status_label_, tr("starting..."));
    lv_obj_set_style_text_color(status_label_, tok.ink_dim, 0);
    lv_obj_set_style_text_font(status_label_, font, 0);
    lv_label_set_long_mode(status_label_, LV_LABEL_LONG_CLIP);
    // Leave room on the right for the status chip so they don't overlap.
    lv_obj_set_width(status_label_, view::kScreenWidth - ui::px(8) - ui::px(64));
    lv_obj_align(status_label_, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(20));

    // Log lines: plain text + left-rule cursor (not menu pills).
    constexpr int kListTop = ui::px(36);
    constexpr int kRowH = ui::px(14);
    list_ = view::make_list(content(), kListTop);
    lv_obj_set_style_pad_row(list_, 0, 0);
    lv_obj_set_style_base_dir(list_, LV_BASE_DIR_LTR, 0); // logs stay in English
    const int vis = std::max(ui::px(1), (view::kContentHeight - kListTop - ui::px(4)) / kRowH);
    rows_.reserve(static_cast<size_t>(vis));
    for (int i = 0; i < vis; ++i) {
        auto* row = view::make_log_row(list_, font, tok);
        lv_obj_set_height(row, kRowH);
        rows_.push_back(row);
    }
    refresh_list();

    poll_timer_ = lv_timer_create(poll_cb, 100, this);

    if (!help_body_.empty()) help_.build(content(), assets(), tok);
}

void RunScreen::on_shown() {
    start_worker();
}

void RunScreen::start_worker() {
    if (worker_started_) return;
    worker_started_ = true;
    cancel_ = false;
    worker_done_ = false;
    worker_thread_ = std::thread([this]() {
        auto append = [this](const std::string& line) {
            std::lock_guard<std::mutex> lock(mu_);
            pending_lines_.push_back(line);
        };
        auto set_status = [this](const std::string& s) {
            std::lock_guard<std::mutex> lock(mu_);
            status_ = s;
        };
        if (worker_) worker_(cancel_, append, set_status);
        {
            std::lock_guard<std::mutex> lock(mu_);
            worker_done_ = true;
            if (status_.empty() || status_ == "starting...") status_ = cancel_ ? N_("cancelled") : N_("done");
        }
    });
}

void RunScreen::flush_pending() {
    std::vector<std::string> lines;
    std::string status;
    bool done = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        lines.swap(pending_lines_);
        status = status_;
        done = worker_done_;
    }
    if (!pinned_ && !status.empty() && status_label_) lv_label_set_text(status_label_, tr(status.c_str()));
    if (!status.empty() && status_chip_) {
        const char* word = N_("LIVE");
        view::StatusPillKind kind = view::StatusPillKind::Busy;
        chip_for_status(status, &word, &kind);
        view::set_status_pill(status_chip_, tr(word), kind, tokens());
    }
    if (!lines.empty()) {
        constexpr size_t kMaxLines = 250;
        std::vector<std::string> expanded;
        expanded.reserve(lines.size() * 2);
        for (const auto& raw : lines) append_wrapped_rows(expanded, raw);
        lines_.insert(lines_.end(), expanded.begin(), expanded.end());
        if (lines_.size() > kMaxLines) {
            const size_t drop = lines_.size() - kMaxLines;
            lines_.erase(lines_.begin(), lines_.begin() + static_cast<std::vector<std::string>::difference_type>(drop));
            if (selected_ >= 0) selected_ = std::max(0, selected_ - static_cast<int>(drop));
        }
        if (follow_tail_) selected_ = static_cast<int>(lines_.size()) - 1;
        refresh_list();
    }
    if (done && poll_timer_) {
        lv_timer_delete(poll_timer_);
        poll_timer_ = nullptr;
        if (worker_thread_.joinable()) worker_thread_.join();
        if (on_done_ && !done_notified_) {
            done_notified_ = true;
            (void)on_done_(cancel_.load());
        }
    }
}

bool RunScreen::stop_worker() {
    cancel_ = true;
    if (worker_thread_.joinable()) worker_thread_.join();
    if (on_done_ && !done_notified_) {
        done_notified_ = true;
        return on_done_(true);
    }
    return false;
}

void RunScreen::refresh_list() {
    if (rows_.empty()) return;
    const int count = static_cast<int>(lines_.size());
    const int vis = static_cast<int>(rows_.size());
    if (count == 0) selected_ = -1;
    else if (selected_ < 0) selected_ = 0;
    else if (selected_ >= count) selected_ = count - 1;

    int start = 0;
    if (selected_ >= 0) {
        start = selected_ - vis / 2;
        if (start < 0) start = 0;
        if (start > count - vis) start = std::max(0, count - vis);
    }

    const auto tok = tokens();
    for (int i = 0; i < vis; ++i) {
        auto* row = rows_[static_cast<size_t>(i)];
        const int index = start + i;
        const bool live = index >= 0 && index < count;
        if (auto* label = lv_obj_get_child(row, 0)) {
            lv_label_set_text(label, live ? lines_[static_cast<size_t>(index)].c_str() : "");
        }
        view::apply_log_row_state(row, live && index == selected_, tok);
        if (live) lv_obj_clear_flag(row, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
    }
}

void RunScreen::move_selection(int delta) {
    if (lines_.empty()) return;
    follow_tail_ = false;
    const int count = static_cast<int>(lines_.size());
    if (selected_ < 0) selected_ = 0;
    selected_ = (selected_ + delta + count) % count;
    refresh_list();
}

void RunScreen::accept_line() {
    follow_tail_ = false;
    if (selected_ >= 0 && selected_ < static_cast<int>(lines_.size())) {
        pinned_ = true;
        pinned_text_ = lines_[static_cast<size_t>(selected_)];
        if (status_label_) view::set_label_text(status_label_, pinned_text_.c_str());
    }
    // Freeze a live scan so the highlighted row stays put. Back still leaves.
    if (!worker_done_) cancel_ = true;
}

bool RunScreen::handle_key(uint32_t key) {
    if (!help_body_.empty()) {
        if (help_.visible()) return help_.handle_key(key);
        if (key == 'h' || key == 'H') {
            help_.show(title_.c_str(), help_body_);
            return true;
        }
    }
    if (key == LV_KEY_ESC) {
        if (!stop_worker()) view_model().go_back();
        return true;
    }
    if (key == LV_KEY_DOWN) {
        move_selection(1);
        return true;
    }
    if (key == LV_KEY_UP) {
        move_selection(-1);
        return true;
    }
    if (key == LV_KEY_ENTER || key == '\n') {
        accept_line();
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> RunScreen::nav_actions() {
    // Slot 6 stays empty so logs don't look activatable; Enter still pins/freezes.
    return {{
        {view::ICON_ARROW_BACK,
         [this]() {
             if (!stop_worker()) view_model().go_back();
         }},
        {view::ICON_CARET_UP, [this]() { move_selection(-1); }},
        (help_body_.empty() ? view::widgets::ActionSlot{"", {}}
                            : view::widgets::ActionSlot{view::ICON_INFO,
                                                        [this]() { help_.show(title_.c_str(), help_body_); }}),
        {view::ICON_CARET_DOWN, [this]() { move_selection(1); }},
        {view::ICON_HOUSE,
         [this]() {
             if (!stop_worker()) view_model().go_home();
         }},
    }};
}

} // namespace screen

#include "ai_project_screen.h"

#include "ai_catalog.h"
#include "ai_code.h"
#include "asset_manager.h"
#include "i18n.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "llama_server.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>
#include <cctype>

namespace screen {
namespace {

constexpr int kLeftW = ui::px(156);
constexpr int kPaneTop = ui::px(20);
constexpr int kPaneH = view::kScreenHeight - view::kTitleBarHeight - kPaneTop - ui::px(2);

std::string parent_of(const std::string& dir) {
    if (dir.empty()) return {};
    const auto pos = dir.find_last_of('/');
    if (pos == std::string::npos) return {};
    return dir.substr(0, pos);
}

std::string strip_think(const std::string& s) {
    std::string out;
    size_t i = 0;
    while (i < s.size()) {
        const size_t a = s.find("<think>", i); // i18n-ignore: tag
        if (a == std::string::npos) {
            out += s.substr(i);
            break;
        }
        out += s.substr(i, a - i);
        const size_t b = s.find("</think>", a + 7); // i18n-ignore: tag
        if (b == std::string::npos) break;
        i = b + 8;
    }
    return out;
}

std::string filename_in(const std::string& s) {
    std::string tok;
    auto consider = [&](const std::string& t) {
        const auto dot = t.rfind('.');
        if (dot == std::string::npos || dot == 0 || dot + 1 >= t.size()) return std::string{};
        const std::string ext = t.substr(dot);
        if (ext == ".py" || ext == ".sh" || ext == ".txt" || ext == ".json") return t;
        return std::string{};
    };
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-') tok.push_back(c);
        else {
            const std::string hit = consider(tok);
            if (!hit.empty()) return hit;
            tok.clear();
        }
    }
    return consider(tok);
}

bool extract_code_block(const std::string& text, std::string& body, std::string& lang_hint) {
    const auto start = text.find("```");
    if (start == std::string::npos) return false;
    const auto line_end = text.find('\n', start);
    if (line_end == std::string::npos) return false;
    lang_hint = text.substr(start + 3, line_end - start - 3);
    while (!lang_hint.empty() && lang_hint.back() == '\r') lang_hint.pop_back();
    const auto end = text.find("```", line_end + 1);
    if (end == std::string::npos) return false;
    body = text.substr(line_end + 1, end - line_end - 1);
    while (!body.empty() && (body.back() == '\n' || body.back() == '\r')) body.pop_back();
    return !body.empty();
}

std::string default_save_name(const std::string& lang, const std::string& browse_dir) {
    std::string base = "script";
    std::string ext = ".sh";
    if (lang.find("py") != std::string::npos) ext = ".py";
    else if (lang.find("sh") != std::string::npos || lang == "bash") ext = ".sh";
    std::string rel = browse_dir.empty() ? base + ext : browse_dir + "/" + base + ext;
    return rel;
}

std::vector<std::string> files_in_dir(const std::string& dir) {
    std::vector<std::string> all = tools::ai_code_list_files();
    std::vector<std::string> out;
    const std::string prefix = dir.empty() ? "" : dir + "/";
    for (const auto& f : all) {
        if (dir.empty()) {
            const auto slash = f.find('/');
            if (slash == std::string::npos) out.push_back(f);
        } else if (f.rfind(prefix, 0) == 0) {
            const std::string rest = f.substr(prefix.size());
            if (rest.find('/') == std::string::npos) out.push_back(f);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

void paint_code_log(lv_obj_t* box, const std::string& raw, lv_color_t answer) {
    if (!box) return;
    const lv_font_t* font = lv_obj_get_style_text_font(box, LV_PART_MAIN);
    const int width = std::max(20, lv_obj_get_width(box) - 4);
    lv_obj_clean(box);
    enum class Kind { User, Think, Answer };
    struct Block {
        Kind kind;
        std::string text;
    };
    std::vector<Block> blocks;
    auto push = [&](Kind kind, std::string text) {
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
        if (text.empty()) return;
        if (!blocks.empty() && blocks.back().kind == kind) {
            blocks.back().text += "\n" + text;
        } else {
            blocks.push_back({kind, std::move(text)});
        }
    };
    size_t i = 0;
    while (i < raw.size()) {
        if (raw.compare(i, 7, "<think>") == 0) { // i18n-ignore: tag
            const size_t end = raw.find("</think>", i + 7); // i18n-ignore: tag
            if (end == std::string::npos) {
                push(Kind::Think, raw.substr(i + 7));
                break;
            }
            push(Kind::Think, raw.substr(i + 7, end - (i + 7)));
            i = end + 8;
            continue;
        }
        const size_t nl = raw.find('\n', i);
        const size_t n = (nl == std::string::npos) ? raw.size() - i : nl - i;
        const std::string line = raw.substr(i, n);
        const bool user = line.size() >= 2 && line[0] == '>' && line[1] == ' ';
        push(user ? Kind::User : Kind::Answer, line);
        if (nl == std::string::npos) break;
        i = nl + 1;
    }
    for (const auto& b : blocks) {
        auto* lb = lv_label_create(box);
        lv_label_set_long_mode(lb, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(lb, width);
        lv_obj_set_style_text_font(lb, font ? font : KVX_FONT(12), 0);
        lv_color_t col = answer;
        if (b.kind == Kind::User) col = lv_color_hex(0xE6A23C);
        else if (b.kind == Kind::Think) col = lv_color_hex(0xA3A3A3);
        lv_obj_set_style_text_color(lb, col, 0);
        lv_obj_set_style_base_dir(lb, LV_BASE_DIR_AUTO, 0); // any language
        lv_label_set_text(lb, b.text.c_str());
    }
}

} // namespace

AiCodeProjectScreen::AiCodeProjectScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

AiCodeProjectScreen::~AiCodeProjectScreen() {
    cancel_ = true;
    platform::set_text_entry(false);
    if (timer_) {
        lv_timer_delete(timer_);
        timer_ = nullptr;
    }
    if (chat_worker_.joinable()) chat_worker_.join();
}

void AiCodeProjectScreen::build() {
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);

    const std::string proj = tools::ai_code_active_project();
    const std::string title = proj.empty() ? tr("Project") : proj;
    make_header(content(), title.c_str());

    chat_pane_ = lv_obj_create(content());
    lv_obj_remove_style_all(chat_pane_);
    lv_obj_set_size(chat_pane_, kLeftW, kPaneH);
    lv_obj_align(chat_pane_, LV_ALIGN_TOP_LEFT, ui::px(2), kPaneTop);
    lv_obj_set_style_bg_color(chat_pane_, tok.surface, 0);
    lv_obj_set_style_bg_opa(chat_pane_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(chat_pane_, ui::px(2), 0);
    lv_obj_set_style_border_color(chat_pane_, tok.rule, 0);
    lv_obj_set_style_pad_all(chat_pane_, ui::px(3), 0);
    lv_obj_clear_flag(chat_pane_, LV_OBJ_FLAG_SCROLLABLE);

    auto* chat_cap = lv_label_create(chat_pane_);
    lv_label_set_text(chat_cap, tr("Chat"));
    lv_obj_set_style_text_font(chat_cap, font, 0);
    lv_obj_set_style_text_color(chat_cap, tok.main, 0);
    lv_obj_align(chat_cap, LV_ALIGN_TOP_LEFT, 0, 0);

    const int input_h = std::max(40, kPaneH * 40 / 100);
    const int log_h = std::max(28, kPaneH - input_h - 34);
    chat_log_ = lv_obj_create(chat_pane_);
    lv_obj_set_size(chat_log_, kLeftW - ui::px(10), log_h);
    lv_obj_align(chat_log_, LV_ALIGN_TOP_LEFT, 0, ui::px(16));
    lv_obj_set_style_bg_opa(chat_log_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(chat_log_, 0, 0);
    lv_obj_set_style_pad_all(chat_log_, 0, 0);
    lv_obj_add_flag(chat_log_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(chat_log_, LV_DIR_VER);
    lv_obj_set_flex_flow(chat_log_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(chat_log_, ui::px(2), 0);
    lv_obj_set_style_text_font(chat_log_, font, 0);

    chat_status_ = lv_label_create(chat_pane_);
    lv_obj_set_width(chat_status_, kLeftW - ui::px(10));
    lv_label_set_long_mode(chat_status_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(chat_status_, font, 0);
    lv_obj_set_style_text_color(chat_status_, tok.ink_dim, 0);
    lv_obj_align(chat_status_, LV_ALIGN_BOTTOM_LEFT, 0, -ui::px(28));

    chat_in_ = lv_textarea_create(chat_pane_);
    lv_textarea_set_one_line(chat_in_, false);
    lv_obj_set_size(chat_in_, kLeftW - ui::px(10), input_h);
    lv_obj_set_height(chat_in_, input_h);
    lv_obj_align(chat_in_, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    view::set_placeholder(chat_in_, tr("prompt or code…"));
    lv_obj_set_style_base_dir(chat_in_, LV_BASE_DIR_AUTO, 0); // typed text
    lv_obj_set_style_text_font(chat_in_, font, 0);
    lv_obj_set_style_text_color(chat_in_, tok.ink, 0);
    lv_obj_set_style_bg_color(chat_in_, tok.bg, 0);
    lv_obj_add_flag(chat_in_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(chat_in_, LV_DIR_VER);

    const int files_w = view::kScreenWidth - kLeftW - ui::px(6);
    files_pane_ = lv_obj_create(content());
    lv_obj_remove_style_all(files_pane_);
    lv_obj_set_size(files_pane_, files_w, kPaneH);
    view::align(files_pane_, LV_ALIGN_TOP_RIGHT, -ui::px(2), kPaneTop);
    lv_obj_set_style_bg_color(files_pane_, tok.surface, 0);
    lv_obj_set_style_bg_opa(files_pane_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(files_pane_, ui::px(2), 0);
    lv_obj_set_style_border_color(files_pane_, tok.accent, 0);
    lv_obj_set_style_pad_all(files_pane_, ui::px(3), 0);
    lv_obj_clear_flag(files_pane_, LV_OBJ_FLAG_SCROLLABLE);

    auto* files_cap = lv_label_create(files_pane_);
    lv_label_set_text(files_cap, tr("Files"));
    lv_obj_set_style_text_font(files_cap, font, 0);
    lv_obj_set_style_text_color(files_cap, tok.main, 0);
    lv_obj_align(files_cap, LV_ALIGN_TOP_LEFT, 0, 0);

    file_status_ = lv_label_create(files_pane_);
    lv_obj_set_width(file_status_, files_w - ui::px(10));
    lv_label_set_long_mode(file_status_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(file_status_, font, 0);
    lv_obj_set_style_text_color(file_status_, tok.ink_dim, 0);
    lv_obj_align(file_status_, LV_ALIGN_TOP_LEFT, 0, ui::px(16));

    file_list_ = view::make_list(files_pane_, ui::px(16));
    lv_obj_set_size(file_list_, files_w - ui::px(8), kPaneH - ui::px(40));
    lv_obj_align(file_list_, LV_ALIGN_TOP_LEFT, 0, ui::px(32));

    file_name_in_ = view::make_line_input(files_pane_, tok, font, view::kScreenWidth - kLeftW - ui::px(12));
    lv_obj_align(file_name_in_, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    view::set_placeholder(file_name_in_, tr("filename…"));
    lv_obj_add_flag(file_name_in_, LV_OBJ_FLAG_HIDDEN);

    runs_list_ = view::make_list(content(), ui::px(20));
    lv_obj_set_size(runs_list_, view::kScreenWidth - ui::px(8), kPaneH);
    lv_obj_align(runs_list_, LV_ALIGN_TOP_LEFT, ui::px(4), kPaneTop);
    lv_obj_add_flag(runs_list_, LV_OBJ_FLAG_HIDDEN);

    bind_escape_back();
    refresh_focus_borders();
    rebuild_files();
    hide_action_bar();
    timer_ = lv_timer_create(tick_cb, 100, this);
}

void AiCodeProjectScreen::on_shown() {
    hide_action_bar();
    show_toast(tr("Tab switches files and chat"), 2400);
    platform::set_text_entry(focus_ == Pane::Chat || naming_file_);
    if (tools::ai_code_active_project().empty()) {
        show_toast(tr("No project"));
        view_model().show_page(model::AppPage::AiCode);
        return;
    }
    rebuild_files();
}

const char* AiCodeProjectScreen::typing_hint() const {
    // i18n: max 264 px at 11
    if (naming_file_) return tr("File name · Enter · Esc cancel");
    // i18n: max 264 px at 11
    if (layout_ == Layout::Runs) return tr("Esc back to project");
    // i18n: max 264 px at 11
    if (focus_ == Pane::Chat) return tr("Tab files · type here · Enter send");
    // i18n: max 264 px at 11
    return (ui::kLarge ? tr("Tab chat · Enter edit · R run · N new · Shift+D del") : tr("Tab chat · Enter edit · R run · N new · D del"));
}

void AiCodeProjectScreen::refresh_focus_borders() {
    if (!chat_pane_ || !files_pane_) return;
    const auto tok = tokens();
    lv_obj_set_style_border_color(chat_pane_, focus_ == Pane::Chat ? tok.accent : tok.rule, 0);
    lv_obj_set_style_border_color(files_pane_, focus_ == Pane::Files ? tok.accent : tok.rule, 0);
}

void AiCodeProjectScreen::set_layout(Layout l) {
    layout_ = l;
    const bool split = l == Layout::Split;
    if (chat_pane_) split ? lv_obj_clear_flag(chat_pane_, LV_OBJ_FLAG_HIDDEN)
                          : lv_obj_add_flag(chat_pane_, LV_OBJ_FLAG_HIDDEN);
    if (files_pane_) split ? lv_obj_clear_flag(files_pane_, LV_OBJ_FLAG_HIDDEN)
                          : lv_obj_add_flag(files_pane_, LV_OBJ_FLAG_HIDDEN);
    if (runs_list_) split ? lv_obj_add_flag(runs_list_, LV_OBJ_FLAG_HIDDEN)
                          : lv_obj_clear_flag(runs_list_, LV_OBJ_FLAG_HIDDEN);
    if (l == Layout::Runs) rebuild_runs();
}

void AiCodeProjectScreen::rebuild_files() {
    files_ = files_in_dir(browse_dir_);
    file_rows_.clear();
    if (file_list_) lv_obj_clean(file_list_);
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);
    const lv_font_t* icon_font = assets().load_font("Phosphor-Fill.ttf", 14);

    if (!browse_dir_.empty()) {
        auto* row = view::make_list_row(file_list_, "..", view::ICON_ARROW_UP, font, icon_font, tok);
        file_rows_.push_back(row);
    }
    for (const auto& f : files_) {
        const std::string label = browse_dir_.empty() ? f : f.substr(browse_dir_.size() + 1);
        auto* row = view::make_list_row(file_list_, label.c_str(), view::ICON_CH_SCRIPTS, font, icon_font, tok);
        file_rows_.push_back(row);
    }
    if (file_sel_ >= static_cast<int>(file_rows_.size())) file_sel_ = 0;
    for (int i = 0; i < static_cast<int>(file_rows_.size()); ++i) {
        view::apply_row_state(file_rows_[static_cast<size_t>(i)], i == file_sel_, tok);
    }
    if (file_status_) {
        const std::string path = browse_dir_.empty() ? "/" : browse_dir_;
        view::set_label_text(file_status_, path.c_str());
    }
}

void AiCodeProjectScreen::rebuild_runs() {
    if (!runs_list_) return;
    lv_obj_clean(runs_list_);
    const auto tok = tokens();
    const lv_font_t* font = assets().load_standard_font(12);
    if (!font) font = KVX_FONT(12);
    const lv_font_t* icon_font = assets().load_font("Phosphor-Fill.ttf", 14);
    const auto& log = tools::ai_code_run_log();
    for (auto it = log.rbegin(); it != log.rend(); ++it) {
        const std::string detail = sfmt(tr("exit %d"), it->exit_code);
        view::make_list_row(runs_list_, it->rel_path.c_str(), view::ICON_PLAY, font, icon_font, tok, 0,
                            detail.c_str(), font);
    }
}

void AiCodeProjectScreen::move_file_sel(int delta) {
    if (file_rows_.empty()) return;
    file_sel_ = (file_sel_ + delta + static_cast<int>(file_rows_.size())) % static_cast<int>(file_rows_.size());
    const auto tok = tokens();
    for (int i = 0; i < static_cast<int>(file_rows_.size()); ++i) {
        view::apply_row_state(file_rows_[static_cast<size_t>(i)], i == file_sel_, tok);
    }
}

void AiCodeProjectScreen::parent_dir() {
    browse_dir_ = parent_of(browse_dir_);
    file_sel_ = 0;
    rebuild_files();
}

void AiCodeProjectScreen::open_editor() {
    if (file_rows_.empty()) return;
    const bool has_parent = !browse_dir_.empty();
    const int idx = file_sel_;
    if (has_parent && idx == 0) {
        parent_dir();
        return;
    }
    const int fi = idx - (has_parent ? 1 : 0);
    if (fi < 0 || fi >= static_cast<int>(files_.size())) return;
    const std::string rel = files_[static_cast<size_t>(fi)];
    tools::ai_code_set_active_file_rel(rel);
    view_model().show_page(model::AppPage::AiCodeEditor);
}

void AiCodeProjectScreen::new_file_prompt() {
    naming_file_ = true;
    focus_ = Pane::Files;
    platform::set_text_entry(true);
    if (file_name_in_) {
        lv_obj_clear_flag(file_name_in_, LV_OBJ_FLAG_HIDDEN);
        lv_textarea_set_text(file_name_in_, "");
    }
    hide_action_bar();
}

void AiCodeProjectScreen::confirm_delete_file() {
    if (files_.empty()) return;
    const bool has_parent = !browse_dir_.empty();
    const int fi = file_sel_ - (has_parent ? 1 : 0);
    if (fi < 0 || fi >= static_cast<int>(files_.size())) return;
    const std::string rel = files_[static_cast<size_t>(fi)];
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back(view::widgets::ContextAction{
        .label = tr("Delete"),
        .on_select = [this, rel]() {
            std::string err;
            if (!tools::ai_code_delete_file(rel, err)) {
                show_toast(err.empty() ? "failed" : err); // i18n-ignore: error
                return;
            }
            rebuild_files();
        },
        .destructive = true,
    });
    open_context_menu(sfmt(tr("Delete %s"), rel.c_str()), std::move(acts));
}

void AiCodeProjectScreen::confirm_run_file() {
    if (files_.empty()) return;
    const bool has_parent = !browse_dir_.empty();
    const int fi = file_sel_ - (has_parent ? 1 : 0);
    if (fi < 0 || fi >= static_cast<int>(files_.size())) return;
    const std::string rel = files_[static_cast<size_t>(fi)];
    std::vector<view::widgets::ContextAction> acts;
    acts.push_back(view::widgets::ContextAction{
        .label = tr("Run"),
        .on_select = [this, rel]() {
            tools::ai_code_set_pending_run_rel(rel);
            view_model().show_page(model::AppPage::AiCodeRun);
        },
    });
    open_context_menu(sfmt(tr("Run %s?"), rel.c_str()), std::move(acts));
}

void AiCodeProjectScreen::tick_cb(lv_timer_t* timer) {
    auto* self = static_cast<AiCodeProjectScreen*>(lv_timer_get_user_data(timer));
    if (self) self->pump_chat();
}

void AiCodeProjectScreen::pump_chat() {
    std::string delta;
    std::string status;
    bool dirty = false;
    {
        std::lock_guard<std::mutex> lock(chat_mu_);
        dirty = chat_dirty_;
        chat_dirty_ = false;
        delta.swap(chat_pending_);
        status = chat_status_text_;
    }
    if (!delta.empty() && chat_log_) {
        chat_view_ += delta;
        const bool pinned = chat_follow_;
        paint_code_log(chat_log_, chat_view_, tokens().ink);
        if (pinned) lv_obj_scroll_to_y(chat_log_, LV_COORD_MAX, LV_ANIM_OFF);
    }
    if (dirty && chat_status_) view::set_label_text(chat_status_, status.c_str());
    pump_chat_save_offer();
}

void AiCodeProjectScreen::send_chat() {
    if (chat_busy_ || !chat_in_) return;
    const char* raw = lv_textarea_get_text(chat_in_);
    std::string prompt = raw ? raw : "";
    while (!prompt.empty() && prompt.back() == ' ') prompt.pop_back();
    if (prompt.empty()) return;
    lv_textarea_set_text(chat_in_, "");

    if (tools::ai_active_model_key().empty()) {
        show_toast(tr("Select a model in Models"));
        return;
    }

    {
        std::lock_guard<std::mutex> lock(chat_mu_);
        chat_lines_.push_back("> " + prompt);
        chat_pending_ += "> " + prompt + "\n";
        chat_status_text_ = "...";
        chat_dirty_ = true;
    }
    chat_busy_ = true;
    cancel_ = false;
    if (chat_worker_.joinable()) chat_worker_.join();
    const std::string skills = tools::ai_device_skills_text();
    chat_worker_ = std::thread([this, prompt, skills]() {
        const std::string key = tools::ai_active_model_key();
        std::string err;
        if (!platform::llama_server_ensure(key, err, 90, [this]() { return cancel_.load(); })) {
            std::lock_guard<std::mutex> lock(chat_mu_);
            chat_status_text_ = err;
            chat_dirty_ = true;
            chat_busy_ = false;
            return;
        }
        std::vector<platform::LlamaChatMessage> msgs;
        msgs.push_back({"system", skills + "\nWrite the file the user asked for. Keep it short. " // i18n-ignore: AI prompt
                                       "Put the whole file in one fence and name it, like ```python hello.py. " // i18n-ignore: AI prompt
                                       "Put private reasoning inside <think></think>."}); // i18n-ignore: AI prompt
        {
            std::lock_guard<std::mutex> lock(chat_mu_);
            for (const auto& l : chat_lines_) {
                if (l.size() >= 2 && l[0] == '>' && l[1] == ' ') {
                    msgs.push_back({"user", l.substr(2)});
                } else if (!l.empty() && l[0] != '>') {
                    msgs.push_back({"assistant", l});
                }
            }
        }
        std::string reply;
        const bool ok = platform::llama_server_chat(
            msgs, [this]() { return cancel_.load(); },
            [&](const std::string& delta) {
                reply += delta;
                std::lock_guard<std::mutex> lock(chat_mu_);
                chat_pending_ += delta;
                chat_dirty_ = true;
            },
            err, 280, 0.4f);
        if (ok) {
            std::lock_guard<std::mutex> lock(chat_mu_);
            chat_lines_.push_back(reply);
            chat_pending_ += "\n";
            chat_status_text_ = tr("done");
            chat_dirty_ = true;
            last_reply_ = reply;
        } else {
            std::lock_guard<std::mutex> lock(chat_mu_);
            chat_status_text_ = err.empty() ? "failed" : err; // i18n-ignore: error
            chat_dirty_ = true;
        }
        std::string body;
        std::string lang;
        if (ok) {
            const std::string visible = strip_think(reply);
            bool have = extract_code_block(visible, body, lang);
            if (!have) {
                body = visible;
                while (!body.empty() && (body.front() == '\n' || body.front() == ' ')) body.erase(body.begin());
                have = body.find('\n') != std::string::npos || body.find('(') != std::string::npos ||
                       body.find('=') != std::string::npos;
            }
            if (lang.find('.') == std::string::npos) {
                const std::string named = filename_in(prompt + "\n" + visible);
                if (!named.empty()) lang += " " + named;
            }
            if (have && !body.empty()) {
                std::lock_guard<std::mutex> lock(chat_mu_);
                save_offer_pending_ = true;
                save_offer_body_ = body;
                save_offer_lang_ = lang;
            }
        }
        chat_busy_ = false;
    });
}

void AiCodeProjectScreen::pump_chat_save_offer() {
    if (!save_offer_pending_) return;
    std::string body;
    std::string lang;
    {
        std::lock_guard<std::mutex> lock(chat_mu_);
        if (!save_offer_pending_) return;
        save_offer_pending_ = false;
        body = save_offer_body_;
        lang = save_offer_lang_;
    }
    std::string named;
    {
        std::string tok;
        for (char c : lang) {
            if (c == ' ' || c == '\t') {
                if (tok.find('.') != std::string::npos && tok.find('/') == std::string::npos) named = tok;
                tok.clear();
            } else {
                tok.push_back(c);
            }
        }
        if (tok.find('.') != std::string::npos && tok.find('/') == std::string::npos) named = tok;
    }
    std::string ext = ".py";
    if (lang.find("sh") != std::string::npos || lang.find("bash") != std::string::npos) ext = ".sh";
    std::string rel;
    if (!named.empty()) {
        rel = browse_dir_.empty() ? named : browse_dir_ + "/" + named;
    } else {
        const auto existing = tools::ai_code_list_files();
        for (int i = 1; i < 100; ++i) {
            const std::string base = (i == 1 ? "script" : "script" + std::to_string(i)) + ext;
            const std::string cand = browse_dir_.empty() ? base : browse_dir_ + "/" + base;
            bool taken = false;
            for (const auto& f : existing) {
                if (f == cand) taken = true;
            }
            if (!taken) {
                rel = cand;
                break;
            }
        }
        if (rel.empty()) rel = default_save_name(lang, browse_dir_);
    }
    std::string err;
    if (!tools::ai_code_mkdir_parent(rel, err) || !tools::ai_code_write_file(rel, body, err)) {
        show_toast(err.empty() ? "could not save file" : err); // i18n-ignore: error
        return;
    }
    show_toast(sfmt(tr("Saved %s"), rel.c_str()));
    rebuild_files();
}

std::array<view::widgets::ActionSlot, 5> AiCodeProjectScreen::nav_actions() {
    using view::widgets::ActionSlot;
    if (layout_ == Layout::Runs) {
        return {ActionSlot{view::ICON_ARROW_LEFT, [this]() { set_layout(Layout::Split); }}};
    }
    return {ActionSlot{},
            ActionSlot{},
            ActionSlot{view::ICON_PLAY, [this]() { set_layout(Layout::Runs); }},
            ActionSlot{},
            ActionSlot{}};
}

bool AiCodeProjectScreen::handle_key(uint32_t key) {
    auto type_into = [](lv_obj_t* ta, uint32_t k) -> bool {
        if (!ta) return false;
        if (k == LV_KEY_BACKSPACE || k == 8) {
            lv_textarea_delete_char(ta);
            return true;
        }
        if (k == LV_KEY_DEL || k == 127) {
            lv_textarea_delete_char_forward(ta);
            return true;
        }
        if (k == LV_KEY_LEFT) {
            lv_textarea_cursor_left(ta);
            return true;
        }
        if (k == LV_KEY_RIGHT) {
            lv_textarea_cursor_right(ta);
            return true;
        }
        if (k >= 32 && k <= 126) {
            lv_textarea_add_char(ta, k);
            return true;
        }
        return false;
    };

    if (naming_file_ && file_name_in_) {
        if (key == LV_KEY_ESC) {
            naming_file_ = false;
            lv_obj_add_flag(file_name_in_, LV_OBJ_FLAG_HIDDEN);
            platform::set_text_entry(focus_ == Pane::Chat);
            hide_action_bar();
            return true;
        }
        if (key == LV_KEY_ENTER) {
            const char* raw = lv_textarea_get_text(file_name_in_);
            std::string name = raw ? raw : "";
            if (name.empty()) {
                show_toast(tr("Need a name"));
                return true;
            }
            std::string rel = browse_dir_.empty() ? name : browse_dir_ + "/" + name;
            std::string err;
            if (!tools::ai_code_mkdir_parent(rel, err) || !tools::ai_code_write_file(rel, "", err)) {
                show_toast(err.empty() ? "failed" : err); // i18n-ignore: error
                return true;
            }
            naming_file_ = false;
            lv_obj_add_flag(file_name_in_, LV_OBJ_FLAG_HIDDEN);
            platform::set_text_entry(focus_ == Pane::Chat);
            rebuild_files();
            hide_action_bar();
            return true;
        }
        if (type_into(file_name_in_, key)) return true;
        return KvxScreen::handle_key(key);
    }

    if (key == '\t' || key == platform::kKeyTab || key == LV_KEY_NEXT) {
        if (layout_ == Layout::Runs) {
            set_layout(Layout::Split);
            return true;
        }
        focus_ = focus_ == Pane::Files ? Pane::Chat : Pane::Files;
        refresh_focus_borders();
        platform::set_text_entry(focus_ == Pane::Chat);
        hide_action_bar();
        return true;
    }

    if (layout_ == Layout::Runs) {
        if (key == LV_KEY_ESC) {
            set_layout(Layout::Split);
            return true;
        }
        return true;
    }

    if (focus_ == Pane::Chat) {
        const auto mods = platform::last_key_mods();
        const bool fn_up = key == LV_KEY_UP || (mods.fn && (ui::cp_arrow(key, 'f') || mods.base == 'f'));
        const bool fn_down = key == LV_KEY_DOWN || (mods.fn && (ui::cp_arrow(key, 'x') || mods.base == 'x'));
        if (key == LV_KEY_ENTER) {
            send_chat();
            return true;
        }
        if (key == LV_KEY_ESC) {
            cancel_ = true;
            view_model().go_back();
            return true;
        }
        if (fn_up) {
            chat_follow_ = false;
            lv_obj_scroll_by_bounded(chat_log_, 0, ui::px(24), LV_ANIM_OFF);
            return true;
        }
        if (fn_down) {
            lv_obj_scroll_by_bounded(chat_log_, 0, -ui::px(24), LV_ANIM_OFF);
            if (chat_log_ && lv_obj_get_scroll_bottom(chat_log_) <= 2) chat_follow_ = true;
            return true;
        }
        if (type_into(chat_in_, key)) return true;
        return KvxScreen::handle_key(key);
    }

    // Files pane — Z parent, C focus chat (same as ADV-style shortcuts when not typing).
    if (ui::cp_arrow(key, 'z') || key == LV_KEY_LEFT) {
        parent_dir();
        return true;
    }
    if (key == 'c' || key == 'C') {
        focus_ = Pane::Chat;
        refresh_focus_borders();
        platform::set_text_entry(true);
        hide_action_bar();
        return true;
    }
    if (key == LV_KEY_UP || ui::cp_arrow(key, 'f')) {
        move_file_sel(-1);
        return true;
    }
    if (key == LV_KEY_DOWN || ui::cp_arrow(key, 'x')) {
        move_file_sel(1);
        return true;
    }
    if (key == LV_KEY_ENTER) {
        open_editor();
        return true;
    }
    if (key == 'n' || key == 'N') {
        new_file_prompt();
        return true;
    }
    if (key == 'd' || key == 'D') {
        confirm_delete_file();
        return true;
    }
    if (key == 'r' || key == 'R') {
        confirm_run_file();
        return true;
    }
    if (key == LV_KEY_ESC) {
        view_model().go_back();
        return true;
    }
    return KvxScreen::handle_key(key);
}

} // namespace screen
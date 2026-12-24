#include "ai_chat_screen.h"

#include "ai_catalog.h"
#include "asset_manager.h"
#include "i18n.h"
#include "kvx_style.h"
#include "linux_input.h"
#include "llama_server.h"
#include "theme.h"
#include "ui_const.h"

#include <algorithm>

namespace screen {
namespace {

constexpr int kMaxLines = 80;
constexpr int kHeaderH = ui::px(18);
constexpr int kStatusH = ui::px(14);
constexpr int kGap = ui::px(4);

enum class TurnKind { User, Think, Answer };

void paint_turns(lv_obj_t* box, const std::string& raw, const lv_font_t* font, int width) {
    if (!box) return;
    lv_obj_clean(box);
    struct Block {
        TurnKind kind;
        std::string text;
    };
    std::vector<Block> blocks;
    auto push = [&](TurnKind kind, std::string text) {
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
        if (text.empty()) return;
        if (!blocks.empty() && blocks.back().kind == kind) {
            blocks.back().text += "\n";
            blocks.back().text += text;
        } else {
            blocks.push_back({kind, std::move(text)});
        }
    };
    size_t i = 0;
    while (i < raw.size()) {
        if (raw.compare(i, 7, "<think>") == 0) { // i18n-ignore: tag
            const size_t end = raw.find("</think>", i + 7); // i18n-ignore: tag
            if (end == std::string::npos) {
                push(TurnKind::Think, raw.substr(i + 7));
                break;
            }
            push(TurnKind::Think, raw.substr(i + 7, end - (i + 7)));
            i = end + 8;
            continue;
        }
        const size_t nl = raw.find('\n', i);
        const size_t n = (nl == std::string::npos) ? raw.size() - i : nl - i;
        const std::string line = raw.substr(i, n);
        const bool user = line.size() >= 2 && line[0] == '>' && line[1] == ' ';
        push(user ? TurnKind::User : TurnKind::Answer, line);
        if (nl == std::string::npos) break;
        i = nl + 1;
    }
    const int label_w = std::max(20, width - 8);
    for (const auto& b : blocks) {
        auto* lb = lv_label_create(box);
        lv_label_set_long_mode(lb, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(lb, label_w);
        lv_obj_set_style_text_font(lb, font ? font : KVX_FONT(12), 0);
        const uint32_t hex = b.kind == TurnKind::User ? 0xE6A23C
                             : b.kind == TurnKind::Think ? 0xA3A3A3
                                                         : 0x8EC8FF;
        lv_obj_set_style_text_color(lb, lv_color_hex(hex), 0);
        lv_obj_set_style_base_dir(lb, LV_BASE_DIR_AUTO, 0); // any language
        lv_label_set_text(lb, b.text.c_str());
    }
}

} // namespace

AiChatScreen::AiChatScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

AiChatScreen::~AiChatScreen() {
    cancel_ = true;
    platform::set_text_entry(false);
    if (timer_) {
        lv_timer_delete(timer_);
        timer_ = nullptr;
    }
    if (worker_.joinable()) worker_.join();
}

void AiChatScreen::build() {
    const auto tok = tokens();
    const lv_font_t* loaded = assets().load_standard_font(12);
    const lv_font_t* font = loaded ? loaded : KVX_FONT(12);

    const std::string active = tools::ai_active_model_key();
    const std::string title = active.empty() ? tr("Chat") : i18n::join(tr("Chat"), " · ", active);
    make_header(content(), title.c_str());

    transcript_ = lv_obj_create(content());
    lv_obj_set_style_bg_color(transcript_, tok.surface, 0);
    lv_obj_set_style_bg_opa(transcript_, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(transcript_, ui::px(4), 0);
    lv_obj_set_style_radius(transcript_, ui::px(4), 0);
    lv_obj_set_style_border_width(transcript_, ui::px(2), 0);
    lv_obj_set_style_border_color(transcript_, tok.rule, 0);
    lv_obj_add_flag(transcript_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(transcript_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(transcript_, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_flex_flow(transcript_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(transcript_, ui::px(2), 0);
    lv_obj_set_style_text_font(transcript_, font, 0);

    status_ = lv_label_create(content());
    lv_label_set_long_mode(status_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(status_, font, 0);
    lv_obj_set_style_text_color(status_, tok.main, 0);
    lv_label_set_text(status_, "");

    input_ = lv_textarea_create(content());
    lv_textarea_set_one_line(input_, false);
    view::set_placeholder(input_, tr("message…"));
    lv_obj_set_style_base_dir(input_, LV_BASE_DIR_AUTO, 0); // typed text
    lv_textarea_set_max_length(input_, 800);
    lv_obj_set_style_text_font(input_, font, 0);
    lv_obj_set_style_text_color(input_, tok.ink, 0);
    lv_obj_set_style_bg_color(input_, tok.surface, 0);
    lv_obj_set_style_bg_opa(input_, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(input_, ui::px(4), 0);
    lv_obj_set_style_radius(input_, ui::px(4), 0);
    lv_obj_add_flag(input_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(input_, LV_DIR_VER);
    lv_obj_set_style_border_width(input_, ui::px(2), 0);
    lv_obj_set_style_border_color(input_, tok.rule, 0);

    apply_layout();
    set_focus(Focus::Input);
    bind_escape_back();
    timer_ = lv_timer_create(tick_cb, 80, this);
}

void AiChatScreen::apply_layout() {
    if (!transcript_ || !input_ || !status_) return;
    // No key bar on this screen. Title/status bar stays.
    hide_action_bar();
    const int content_h = view::kScreenHeight - view::kTitleBarHeight;
    const int body_top = kHeaderH + ui::px(2);
    const int usable = content_h - body_top - 2;

    if (fullscreen_) {
        if (focus_ == Focus::Transcript) {
            lv_obj_clear_flag(transcript_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_size(transcript_, view::kScreenWidth - ui::px(8), usable - kStatusH - ui::px(2));
            lv_obj_align(transcript_, LV_ALIGN_TOP_LEFT, ui::px(4), body_top);
            lv_obj_add_flag(input_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(transcript_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(input_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_size(input_, view::kScreenWidth - ui::px(8), usable - kStatusH - ui::px(2));
            lv_textarea_set_one_line(input_, false);
            lv_obj_set_scroll_dir(input_, LV_DIR_VER);
            lv_obj_align(input_, LV_ALIGN_TOP_LEFT, ui::px(4), body_top);
        }
        lv_obj_set_width(status_, view::kScreenWidth - ui::px(8));
        lv_obj_align(status_, LV_ALIGN_TOP_LEFT, ui::px(4), body_top + usable - kStatusH);
    } else {
        lv_obj_clear_flag(transcript_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(input_, LV_OBJ_FLAG_HIDDEN);
        lv_textarea_set_one_line(input_, false);
        lv_obj_set_scroll_dir(input_, LV_DIR_VER);

        // Two stacked panels: transcript 65%, prompt 35%. Status sits in the transcript footer.
        const int chat_h = std::max(48, (usable - kGap) * 65 / 100);
        const int input_h = std::max(36, usable - kGap - chat_h);
        const int log_h = std::max(28, chat_h - kStatusH);

        lv_obj_set_size(transcript_, view::kScreenWidth - ui::px(8), log_h);
        lv_obj_align(transcript_, LV_ALIGN_TOP_LEFT, ui::px(4), body_top);

        lv_obj_set_width(status_, view::kScreenWidth - ui::px(8));
        lv_obj_align(status_, LV_ALIGN_TOP_LEFT, ui::px(4), body_top + log_h);

        lv_obj_set_size(input_, view::kScreenWidth - ui::px(8), input_h);
        lv_obj_set_height(input_, input_h);
        lv_obj_align(input_, LV_ALIGN_TOP_LEFT, ui::px(4), body_top + chat_h + kGap);
    }
    // Refresh focus chrome without rebuilding the action bar (build() runs before it exists).
    const auto tok = tokens();
    if (transcript_) {
        lv_obj_set_style_border_color(transcript_,
                                      focus_ == Focus::Transcript ? tok.accent : tok.rule, 0);
    }
    if (input_) {
        lv_obj_set_style_border_color(input_, focus_ == Focus::Input ? tok.accent : tok.rule, 0);
    }
    platform::set_text_entry(focus_ == Focus::Input);
    if (!transcript_body_.empty()) {
        const lv_font_t* font = lv_obj_get_style_text_font(transcript_, LV_PART_MAIN);
        paint_turns(transcript_, transcript_body_, font, lv_obj_get_width(transcript_));
    }
}

void AiChatScreen::set_focus(Focus f) {
    focus_ = f;
    const auto tok = tokens();
    if (transcript_) {
        lv_obj_set_style_border_color(transcript_,
                                      f == Focus::Transcript ? tok.accent : tok.rule, 0);
    }
    if (input_) {
        lv_obj_set_style_border_color(input_, f == Focus::Input ? tok.accent : tok.rule, 0);
    }
    platform::set_text_entry(f == Focus::Input);
    hide_action_bar();
}

void AiChatScreen::toggle_fullscreen() {
    fullscreen_ = !fullscreen_;
    apply_layout();
    {
        std::lock_guard<std::mutex> lock(mu_);
        status_text_ = fullscreen_ ? tr("Fullscreen · Ctrl+F exit") : tr("Tab focus · Ctrl+F full");
        dirty_ = true;
    }
}

void AiChatScreen::scroll_focused(int dy) {
    lv_obj_t* target = (focus_ == Focus::Transcript) ? transcript_ : input_;
    if (!target) return;
    if (focus_ == Focus::Transcript) follow_tail_ = false;
    lv_obj_scroll_by_bounded(target, 0, dy, LV_ANIM_OFF);
    if (focus_ == Focus::Transcript && lv_obj_get_scroll_bottom(transcript_) <= 2) follow_tail_ = true;
}

void AiChatScreen::warm_server() {
    const std::string key = tools::ai_active_model_key();
    if (key.empty() || platform::find_llama_server().empty()) return;
    if (platform::llama_server_running() && platform::llama_server_loaded_key() == key) return;
    if (worker_.joinable()) return;
    worker_ = std::thread([this, key]() {
        {
            std::lock_guard<std::mutex> lock(mu_);
            status_text_ = tr("loading model…");
            dirty_ = true;
        }
        std::string err;
        const bool ok = platform::llama_server_ensure(
            key, err, 120, [this]() { return cancel_.load(); });
        std::lock_guard<std::mutex> lock(mu_);
        status_text_ = ok ? tr("ready") : err;
        dirty_ = true;
    });
}

void AiChatScreen::on_shown() {
    hide_action_bar();
    show_toast(tr("Press Tab to switch between chat and input"), 2800);
    platform::set_text_entry(focus_ == Focus::Input);
    if (tools::ai_active_model_key().empty()) {
        std::lock_guard<std::mutex> lock(mu_);
        status_text_ = tr("No model — open Models first");
        dirty_ = true;
    } else if (platform::find_llama_server().empty()) {
        std::lock_guard<std::mutex> lock(mu_);
        status_text_ = "llama-server missing (Cardputer package)"; // i18n-ignore: error
        dirty_ = true;
    } else {
        warm_server();
    }
}

const char* AiChatScreen::typing_hint() const {
    // i18n: max 264 px at 11
    if (fullscreen_) return tr("Ctrl+F exit full · Esc back");
    // i18n: max 264 px at 11
    if (focus_ == Focus::Transcript) return tr("Tab input · arrows scroll · Ctrl+F full");
    // i18n: max 264 px at 11
    return tr("Tab focus · Ctrl+F full · Enter send");
}

bool AiChatScreen::handle_key(uint32_t key) {
    const auto mods = platform::last_key_mods();
    if (key == platform::kKeyFullscreen ||
        (mods.ctrl && (key == 'f' || key == 'F' || key == 0x06 || mods.base == 'f'))) {
        toggle_fullscreen();
        return true;
    }
    if (key == platform::kKeyTab || key == LV_KEY_NEXT) {
        set_focus(focus_ == Focus::Transcript ? Focus::Input : Focus::Transcript);
        if (fullscreen_) apply_layout();
        return true;
    }
    if (key == LV_KEY_ESC) {
        if (fullscreen_) {
            fullscreen_ = false;
            apply_layout();
            return true;
        }
        cancel_ = true;
        view_model().go_back();
        return true;
    }
    if (key == LV_KEY_UP) {
        scroll_focused(24);
        return true;
    }
    if (key == LV_KEY_DOWN) {
        scroll_focused(-24);
        return true;
    }
    if (key == LV_KEY_ENTER) {
        if (focus_ == Focus::Input) {
            send();
            return true;
        }
        return true;
    }

    // Typing only in the input pane — Tab selects transcript for scroll-only reading.
    if (focus_ != Focus::Input) return true;

    if (!input_) return KvxScreen::handle_key(key);
    if (key == LV_KEY_BACKSPACE || key == 8) {
        lv_textarea_delete_char(input_);
        return true;
    }
    if (key == LV_KEY_DEL || key == 127) {
        lv_textarea_delete_char_forward(input_);
        return true;
    }
    if (key == LV_KEY_LEFT) {
        lv_textarea_cursor_left(input_);
        return true;
    }
    if (key == LV_KEY_RIGHT) {
        lv_textarea_cursor_right(input_);
        return true;
    }
    if (key >= 32 && key <= 126) {
        lv_textarea_add_char(input_, key);
        return true;
    }
    return KvxScreen::handle_key(key);
}

std::array<view::widgets::ActionSlot, 5> AiChatScreen::nav_actions() {
    using view::widgets::ActionSlot;
    if (fullscreen_) return {};
    return {
        ActionSlot{view::ICON_ARROW_UP, [this]() { scroll_focused(24); }},
        ActionSlot{view::ICON_MINUS, [this]() { if (!busy_) clear_thread(); }},
        ActionSlot{view::ICON_ARROW_DOWN, [this]() { scroll_focused(-24); }},
        ActionSlot{},
        ActionSlot{},
    };
}

void AiChatScreen::tick_cb(lv_timer_t* timer) {
    auto* self = static_cast<AiChatScreen*>(lv_timer_get_user_data(timer));
    if (self) self->append_pending();
}

void AiChatScreen::append_pending() {
    std::string delta;
    std::string status;
    bool dirty = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        dirty = dirty_;
        dirty_ = false;
        delta.swap(pending_delta_);
        status = status_text_;
    }
    if (!delta.empty() && transcript_) {
        transcript_body_ += delta;
        const lv_font_t* font = lv_obj_get_style_text_font(transcript_, LV_PART_MAIN);
        paint_turns(transcript_, transcript_body_, font, lv_obj_get_width(transcript_));
        if (follow_tail_) lv_obj_scroll_to_y(transcript_, LV_COORD_MAX, LV_ANIM_OFF);
    }
    if ((dirty || !status.empty()) && status_) {
        view::set_label_text(status_, status.c_str());
    }
}

void AiChatScreen::clear_thread() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        lines_.clear();
        pending_delta_.clear();
        status_text_ = tr("cleared");
        dirty_ = true;
    }
    transcript_body_.clear();
    follow_tail_ = true;
    if (transcript_) lv_obj_clean(transcript_);
}

void AiChatScreen::send() {
    if (busy_) return;
    const char* raw = lv_textarea_get_text(input_);
    std::string prompt = raw ? raw : "";
    while (!prompt.empty() && (prompt.back() == ' ' || prompt.back() == '\n')) prompt.pop_back();
    if (prompt.empty()) return;
    lv_textarea_set_text(input_, "");

    const std::string key = tools::ai_active_model_key();
    if (key.empty()) {
        show_toast(tr("Select a model in Models"));
        return;
    }

    {
        std::lock_guard<std::mutex> lock(mu_);
        lines_.push_back("> " + prompt);
        if (static_cast<int>(lines_.size()) > kMaxLines) {
            lines_.erase(lines_.begin(), lines_.begin() + 10);
        }
        pending_delta_ += "> " + prompt + "\n";
        status_text_ = tr("sending…");
        dirty_ = true;
    }

    busy_ = true;
    cancel_ = false;
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this, prompt, key]() {
        std::string err;
        {
            std::lock_guard<std::mutex> lock(mu_);
            status_text_ = tr("loading model…");
            dirty_ = true;
        }
        if (!platform::llama_server_ensure(key, err, 120, [this]() { return cancel_.load(); })) {
            std::lock_guard<std::mutex> lock(mu_);
            status_text_ = err;
            dirty_ = true;
            busy_ = false;
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mu_);
            status_text_ = tr("streaming…");
            dirty_ = true;
        }

        std::vector<platform::LlamaChatMessage> msgs;
        msgs.push_back({"system", "You are a helpful assistant on a small handheld. " // i18n-ignore: AI prompt
                                  "Finish the answer. Keep it to a few short sentences. " // i18n-ignore: AI prompt
                                  "Put any private reasoning inside <think></think>."}); // i18n-ignore: AI prompt
        {
            std::lock_guard<std::mutex> lock(mu_);
            for (const auto& l : lines_) {
                if (l.size() >= 2 && l[0] == '>' && l[1] == ' ') {
                    msgs.push_back({"user", l.substr(2)});
                } else if (!l.empty() && l[0] != '>') {
                    msgs.push_back({"assistant", l});
                }
            }
        }
        if (msgs.empty() || msgs.back().role != "user") {
            msgs.push_back({"user", prompt});
        }

        std::string reply;
        // Same defaults as known-good CM0 chat (max_tokens=300, stream=true).
        const bool ok = platform::llama_server_chat(
            msgs, [this]() { return cancel_.load(); },
            [this, &reply](const std::string& delta) {
                reply += delta;
                std::lock_guard<std::mutex> lock(mu_);
                pending_delta_ += delta;
                dirty_ = true;
            },
            err, 256, 0.7f);

        std::lock_guard<std::mutex> lock(mu_);
        if (!ok) {
            status_text_ = err.empty() ? "failed" : err; // i18n-ignore: error
            if (!reply.empty()) lines_.push_back(reply);
            pending_delta_ += "\n[" + status_text_ + "]\n";
        } else {
            lines_.push_back(reply);
            pending_delta_ += "\n";
            status_text_ = tr("done");
        }
        dirty_ = true;
        busy_ = false;
    });
}

} // namespace screen

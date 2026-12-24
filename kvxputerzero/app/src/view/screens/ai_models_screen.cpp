#include "ai_models_screen.h"

#include "asset_manager.h"
#include "i18n.h"
#include "kvx_style.h"
#include "llama_server.h"
#include "theme.h"
#include "ui_const.h"

#include <cstdio>

namespace screen {

AiModelsScreen::AiModelsScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

AiModelsScreen::~AiModelsScreen() {
    cancel_ = true;
    if (timer_) {
        lv_timer_delete(timer_);
        timer_ = nullptr;
    }
    if (worker_.joinable()) worker_.join();
}

void AiModelsScreen::build() {
    const auto tok = tokens();
    const lv_font_t* loaded = assets().load_standard_font(12);
    const lv_font_t* font = loaded ? loaded : KVX_FONT(12);

    make_header(content(), tr("Models"));
    status_ = lv_label_create(content());
    lv_obj_set_width(status_, view::kScreenWidth - ui::px(8));
    lv_label_set_long_mode(status_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(status_, font, 0);
    lv_obj_set_style_text_color(status_, tok.main, 0);
    lv_obj_align(status_, LV_ALIGN_TOP_LEFT, ui::px(4), ui::px(18));
    view::set_label_text(status_, "");

    list_ = view::make_list(content(), ui::px(34));
    bind_escape_back();
    rebuild_list();
    timer_ = lv_timer_create(tick_cb, 200, this);
}

void AiModelsScreen::on_shown() { rebuild_list(); }

std::array<view::widgets::ActionSlot, 5> AiModelsScreen::nav_actions() {
    using view::widgets::ActionSlot;
    return {
        ActionSlot{view::ICON_ARROW_UP, [this]() { move_selection(-1); }},
        ActionSlot{view::ICON_CHECK, [this]() { activate(); }},
        ActionSlot{view::ICON_OPTION, [this]() { open_row_menu(); }},
        ActionSlot{view::ICON_ARROW_DOWN, [this]() { move_selection(1); }},
        ActionSlot{},
    };
}

bool AiModelsScreen::handle_key(uint32_t key) {
    if (key == LV_KEY_UP || key == 'f' || key == 'F') {
        move_selection(-1);
        return true;
    }
    if (key == LV_KEY_DOWN || key == 'x' || key == 'X') {
        move_selection(1);
        return true;
    }
    if (key == LV_KEY_ENTER) {
        activate();
        return true;
    }
    if (key == '\t' || key == LV_KEY_RIGHT) {
        open_row_menu();
        return true;
    }
    if (key == LV_KEY_ESC) {
        if (downloading_) {
            cancel_ = true;
            return true;
        }
        view_model().go_back();
        return true;
    }
    return KvxScreen::handle_key(key);
}

void AiModelsScreen::tick_cb(lv_timer_t* timer) {
    auto* self = static_cast<AiModelsScreen*>(lv_timer_get_user_data(timer));
    if (self) self->pump_status();
}

void AiModelsScreen::pump_status() {
    std::string text;
    bool dirty = false;
    bool rebuild = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        dirty = status_dirty_;
        status_dirty_ = false;
        text = status_text_;
        rebuild = need_rebuild_;
        need_rebuild_ = false;
    }
    if (dirty && status_) view::set_label_text(status_, text.c_str());
    if (rebuild) rebuild_list();
}

void AiModelsScreen::rebuild_list() {
    entries_ = tools::ai_list_models();
    rows_.clear();
    if (list_) lv_obj_clean(list_);
    const auto tok = tokens();
    const lv_font_t* loaded = assets().load_standard_font(12);
    const lv_font_t* font = loaded ? loaded : KVX_FONT(12);
    const lv_font_t* icon_font = assets().load_font("Phosphor-Fill.ttf", 14);

    const std::uint64_t free_mb = tools::ai_models_free_bytes() / (1024ull * 1024ull);
    {
        std::lock_guard<std::mutex> lock(mu_);
        // Do not clobber a download error/done line with the free-space caption.
        if (!downloading_ && !status_sticky_) {
            // i18n: max 312 px at 12
            status_text_ = sfmt(tr("SD %llu MB free · Enter use · Tab menu"), static_cast<unsigned long long>(free_mb));
            status_dirty_ = true;
        }
    }

    for (const auto& e : entries_) {
        const char* icon = e.installed ? view::ICON_CHECK : view::ICON_DATABASE;
        auto* row = view::make_list_row(list_, e.label.c_str(), icon, font, icon_font, tok, 0,
                                        e.detail.c_str(), font);
        rows_.push_back(row);
    }
    if (selected_ >= static_cast<int>(rows_.size())) selected_ = 0;
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        view::apply_row_state(rows_[static_cast<size_t>(i)], i == selected_, tok);
    }
}

void AiModelsScreen::move_selection(int delta) {
    if (rows_.empty()) return;
    selected_ = (selected_ + delta + static_cast<int>(rows_.size())) % static_cast<int>(rows_.size());
    const auto tok = tokens();
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        view::apply_row_state(rows_[static_cast<size_t>(i)], i == selected_, tok);
    }
    if (selected_ >= 0 && selected_ < static_cast<int>(rows_.size())) {
        lv_obj_scroll_to_view(rows_[static_cast<size_t>(selected_)], LV_ANIM_OFF);
    }
}

void AiModelsScreen::activate() {
    if (selected_ < 0 || selected_ >= static_cast<int>(entries_.size())) return;
    const auto& e = entries_[static_cast<size_t>(selected_)];
    if (e.installed) {
        do_select(e.key);
    } else if (!e.url.empty()) {
        start_download(e.key);
    } else {
        show_toast(tr("Copy a .gguf into models folder"));
    }
}

void AiModelsScreen::open_row_menu() {
    if (selected_ < 0 || selected_ >= static_cast<int>(entries_.size())) return;
    const auto e = entries_[static_cast<size_t>(selected_)];
    std::vector<view::widgets::ContextAction> actions;
    if (e.installed) {
        actions.push_back(view::widgets::ContextAction{
            .label = tr("Use this model"),
            .on_select = [this, key = e.key]() { do_select(key); },
        });
        actions.push_back(view::widgets::ContextAction{
            .label = tr("Delete"),
            .on_select = [this, key = e.key]() { do_delete(key); },
            .destructive = true,
        });
    }
    if (!e.url.empty() && !e.installed) {
        actions.push_back(view::widgets::ContextAction{
            .label = tr("Download"),
            .on_select = [this, key = e.key]() { start_download(key); },
        });
    } else if (!e.url.empty() && e.installed) {
        actions.push_back(view::widgets::ContextAction{
            .label = tr("Re-download"),
            .on_select = [this, key = e.key]() { start_download(key); },
        });
    }
    if (actions.empty()) {
        show_toast(tr("Nothing to do"));
        return;
    }
    open_context_menu(e.label, std::move(actions));
}

void AiModelsScreen::do_select(const std::string& key) {
    tools::ai_set_active_model_key(key);
    platform::llama_server_stop();
    show_toast(sfmt(tr("Active: %s"), key.c_str()));
    {
        std::lock_guard<std::mutex> lock(mu_);
        status_sticky_ = false;
    }
    rebuild_list();
}

void AiModelsScreen::do_delete(const std::string& key) {
    std::string err;
    if (!tools::ai_delete_model(key, err)) {
        show_toast(err.empty() ? "delete failed" : err); // i18n-ignore: error
        return;
    }
    platform::llama_server_stop();
    show_toast(tr("Deleted"));
    {
        std::lock_guard<std::mutex> lock(mu_);
        status_sticky_ = false;
    }
    rebuild_list();
}

void AiModelsScreen::start_download(const std::string& key) {
    if (downloading_) {
        show_toast(tr("Already downloading"));
        return;
    }
    cancel_ = false;
    downloading_ = true;
    {
        std::lock_guard<std::mutex> lock(mu_);
        status_sticky_ = false;
        status_text_ = tr("Starting download…");
        status_dirty_ = true;
    }
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this, key]() {
        std::string err;
        const bool ok = tools::ai_download_model(
            key, [this]() { return cancel_.load(); },
            [this](std::uint64_t done, std::uint64_t total) {
                const std::string text =
                    total > 0 ? sfmt(tr("Downloading… %d%%"), static_cast<int>((done * 100) / total))
                              : sfmt(tr("Downloading… %llu KB"), static_cast<unsigned long long>(done / 1024));
                std::lock_guard<std::mutex> lock(mu_);
                status_text_ = text;
                status_dirty_ = true;
            },
            err);
        if (ok && tools::ai_active_model_key().empty()) tools::ai_set_active_model_key(key);
        {
            std::lock_guard<std::mutex> lock(mu_);
            status_text_ = ok ? tr("Download done — Enter to use") : (err.empty() ? "download failed" : err); // i18n-ignore: error
            status_dirty_ = true;
            status_sticky_ = true; // keep this line after rebuild_list
            downloading_ = false;
            need_rebuild_ = true;
        }
    });
}

} // namespace screen

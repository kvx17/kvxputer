#include "ai_vision_screen.h"

#include "i18n.h"
#include "ai_catalog.h"
#include "ai_code.h"
#include "asset_manager.h"
#include "backlight.h"
#include "base_model.h"
#include "camera_session.h"
#include "shell_util.h"
#include "theme.h"
#include "ui_const.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <thread>

namespace screen {
namespace {

constexpr int kClipFrames = 6;
constexpr int kDetectEveryTicks = 4; // 80 ms timer → ~320 ms between attempts
constexpr int kDetectJpegWidth = 320;
constexpr uint16_t kRgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

void flip_rgb565_row(std::vector<uint16_t>& rgb, int w, int h) {
    if (w <= 1) return;
    for (int y = 0; y < h; ++y) {
        uint16_t* row = rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int x = 0; x < w / 2; ++x) {
            std::swap(row[x], row[w - 1 - x]);
        }
    }
}

void put_px(uint8_t* data, int stride, int w, int h, int x, int y, uint16_t c) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    auto* row = reinterpret_cast<uint16_t*>(data + static_cast<size_t>(y) * static_cast<size_t>(stride));
    row[x] = c;
}

void hline(uint8_t* data, int stride, int w, int h, int x0, int y, int x1, uint16_t c) {
    if (x0 > x1) std::swap(x0, x1);
    for (int x = x0; x <= x1; ++x) put_px(data, stride, w, h, x, y, c);
}

void vline(uint8_t* data, int stride, int w, int h, int x, int y0, int y1, uint16_t c) {
    if (y0 > y1) std::swap(y0, y1);
    for (int y = y0; y <= y1; ++y) put_px(data, stride, w, h, x, y, c);
}

void draw_rect(uint8_t* data, int stride, int w, int h, int x0, int y0, int x1, int y1, uint16_t c) {
    hline(data, stride, w, h, x0, y0, x1, c);
    hline(data, stride, w, h, x0, y1, x1, c);
    vline(data, stride, w, h, x0, y0, y1, c);
    vline(data, stride, w, h, x1, y0, y1, c);
}

constexpr uint8_t kDigit[10][5] = {
    {0x7, 0x5, 0x5, 0x5, 0x7}, {0x2, 0x6, 0x2, 0x2, 0x7}, {0x7, 0x1, 0x7, 0x4, 0x7},
    {0x7, 0x1, 0x7, 0x1, 0x7}, {0x5, 0x5, 0x7, 0x1, 0x1}, {0x7, 0x4, 0x7, 0x1, 0x7},
    {0x7, 0x4, 0x7, 0x5, 0x7}, {0x7, 0x1, 0x1, 0x1, 0x1}, {0x7, 0x5, 0x7, 0x5, 0x7},
    {0x7, 0x5, 0x7, 0x1, 0x7},
};

void draw_digit(uint8_t* data, int stride, int w, int h, int x, int y, int d, uint16_t fg, uint16_t bg) {
    if (d < 0 || d > 9) return;
    for (int row = 0; row < 5; ++row) {
        const uint8_t bits = kDigit[d][row];
        for (int col = 0; col < 3; ++col) {
            const bool on = (bits >> (2 - col)) & 1;
            // Each dot is a scale x scale block in the large UI profile.
            for (int sy = 0; sy < ui::kUi.scale; ++sy) {
                for (int sx = 0; sx < ui::kUi.scale; ++sx) {
                    put_px(data, stride, w, h, x + col * ui::kUi.scale + sx, y + row * ui::kUi.scale + sy,
                           on ? fg : bg);
                }
            }
        }
    }
}

void draw_label_chip(uint8_t* data, int stride, int pw, int ph, int x, int y, const std::string& label, float conf,
                     uint16_t fg) {
    const uint16_t bg = kRgb565(0, 0, 0);
    std::string short_label = i18n::clip(label, 6);
    char pct_buf[8];
    const int pct = std::max(0, std::min(99, static_cast<int>(conf * 100.f + 0.5f)));
    std::snprintf(pct_buf, sizeof(pct_buf), "%d", pct);
    short_label += pct_buf;
    const int chip_w = static_cast<int>(short_label.size()) * ui::px(4) + ui::px(2);
    const int chip_h = ui::px(7);
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x + chip_w >= pw) return;
    for (int yy = 0; yy < chip_h; ++yy) {
        for (int xx = 0; xx < chip_w; ++xx) {
            put_px(data, stride, pw, ph, x + xx, y + yy, bg);
        }
    }
    int cx = x + ui::px(1);
    for (char ch : short_label) {
        if (ch >= 'A' && ch <= 'Z') {
            draw_digit(data, stride, pw, ph, cx, y + ui::px(1), (ch - 'A') % 10, fg, bg);
        } else if (ch >= 'a' && ch <= 'z') {
            draw_digit(data, stride, pw, ph, cx, y + ui::px(1), (ch - 'a') % 10, fg, bg);
        } else if (ch >= '0' && ch <= '9') {
            draw_digit(data, stride, pw, ph, cx, y + ui::px(1), ch - '0', fg, bg);
        }
        cx += ui::px(4);
    }
}

uint16_t class_color(const std::string& label) {
    unsigned h = 0;
    for (unsigned char c : label) h = h * 131 + c;
    const uint8_t r = static_cast<uint8_t>(80 + (h & 0x7F));
    const uint8_t g = static_cast<uint8_t>(80 + ((h >> 7) & 0x7F));
    const uint8_t b = static_cast<uint8_t>(80 + ((h >> 14) & 0x7F));
    return kRgb565(r, g, b);
}

std::string timestamp_name(const char* ext) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "ai-%04d%02d%02d-%02d%02d%02d%s", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, // i18n-ignore: name
                  tm.tm_hour, tm.tm_min, tm.tm_sec, ext);
    return buf;
}

std::string summarize_boxes(const std::vector<tools::AiVisionBox>& boxes) {
    std::map<std::string, int> counts;
    for (const auto& b : boxes) counts[b.label]++;
    std::string line;
    for (const auto& [label, n] : counts) {
        const std::string item = label + "×" + std::to_string(n);
        line = line.empty() ? item : i18n::join(line, " · ", item);
        if (line.size() > 100) break;
    }
    return line;
}

} // namespace

AiVisionScreen::AiVisionScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : KvxScreen(view_model, assets) {
    init();
}

AiVisionScreen::~AiVisionScreen() {
    stop_session();
    download_cancel_ = true;
    if (timer_) {
        lv_timer_delete(timer_);
        timer_ = nullptr;
    }
    if (worker_.joinable()) worker_.join();
    if (detect_worker_.joinable()) detect_worker_.join();
    tools::ai_vision_detect_shutdown();
}

void AiVisionScreen::stop_session() {
    session_.stop();
    platform::set_idle_blank_suspended(false);
    platform::note_user_activity();
}

void AiVisionScreen::build() {
    platform::note_user_activity();
    platform::set_idle_blank_suspended(true);
    const auto tok = tokens();
    auto* root = content();
    plot_w_ = view::kScreenWidth;
    plot_h_ = view::kContentHeight;
    fit_w_ = plot_w_;
    fit_h_ = plot_h_;

    draw_ = lv_draw_buf_create(plot_w_, plot_h_, LV_COLOR_FORMAT_RGB565, 0);
    if (draw_ && draw_->data) {
        stride_ = static_cast<int>(draw_->header.stride);
        canvas_ = lv_canvas_create(root);
        lv_canvas_set_draw_buf(canvas_, draw_);
        lv_obj_set_size(canvas_, plot_w_, plot_h_);
        lv_obj_align(canvas_, LV_ALIGN_TOP_LEFT, 0, 0);
        lv_canvas_fill_bg(canvas_, lv_color_black(), LV_OPA_COVER);
    }

    status_lbl_ = lv_label_create(root);
    lv_obj_set_style_text_color(status_lbl_, tok.accent, 0);
    const lv_font_t* font = assets().load_standard_font(11);
    if (font) lv_obj_set_style_text_font(status_lbl_, font, 0);
    lv_obj_align(status_lbl_, LV_ALIGN_BOTTOM_LEFT, ui::px(4), -ui::px(2));

    flip_note_ = tools::ai_camera_flip();
    std::string err;
    if (!session_.start(err)) {
        status_msg_ = err.empty() ? "camera unavailable" : err; // i18n-ignore: error
    } else {
        status_msg_ = session_.backend_name();
        if (flip_note_) status_msg_ = i18n::join(status_msg_, " · ", tr("flip in preview"));
    }

    bind_escape_back();
    timer_ = lv_timer_create(timer_cb, 80, this);
    update_status();
}

void AiVisionScreen::on_shown() {
    if (!tools::ai_vision_model_ready()) {
        model_prompt_shown_ = false; // re-offer every visit until a model is present
        maybe_prompt_model();
    } else if (!tools::ai_vision_onnxruntime_ready()) {
        status_msg_ = session_.backend_name();
        update_status();
        show_toast("onnxruntime missing — reinstall package"); // i18n-ignore: error
    }
}

void AiVisionScreen::maybe_prompt_model() {
    if (tools::ai_vision_model_ready()) return;
    if (model_prompt_shown_) return;
    model_prompt_shown_ = true;
    show_toast(tr("Download yolox-nano for detection"));
    std::vector<view::widgets::ContextAction> actions;
    actions.push_back(view::widgets::ContextAction{
        // i18n: max 168 px at 14
        .label = tr("Download yolox-nano"),
        .on_select = [this]() { start_download_yolox(); },
    });
    actions.push_back(view::widgets::ContextAction{
        .label = tr("Open Models"),
        .on_select = [this]() { view_model().show_page(model::AppPage::AiModels); },
    });
    actions.push_back(view::widgets::ContextAction{
        .label = tr("Cancel"),
        .on_select = []() {},
    });
    open_context_menu(tr("Vision model needed"), std::move(actions));
}

void AiVisionScreen::start_download_yolox() {
    if (worker_.joinable()) worker_.join();
    download_cancel_ = false;
    status_msg_ = tr("Downloading yolox-nano…");
    update_status();
    worker_ = std::thread([this]() {
        std::string err;
        const bool ok = tools::ai_download_model(
            "yolox-nano", [this]() { return download_cancel_.load(); },
            [this](std::uint64_t done, std::uint64_t total) {
                status_msg_ =
                    total > 0 ? sfmt(tr("YOLOX download %d%%"), static_cast<int>((done * 100) / total))
                              : sfmt("YOLOX %llu KB", static_cast<unsigned long long>(done / 1024)); // i18n-ignore: name
            },
            err);
        status_msg_ = ok ? tr("YOLOX ready") : (err.empty() ? "YOLOX download failed" : err); // i18n-ignore: error
    });
}

void AiVisionScreen::update_status() {
    if (!status_lbl_) return;
    std::string line = status_msg_;
    if (tools::ai_vision_model_ready()) {
        if (tools::ai_vision_onnxruntime_ready()) {
            std::string summary;
            {
                std::lock_guard<std::mutex> lock(detect_mu_);
                summary = detect_summary_;
            }
            line = i18n::join(line, " · ", summary.empty() ? tr("detecting") : summary);
        } else {
            line = i18n::join(line, " · ", "onnxruntime missing — OCR/photo OK"); // i18n-ignore: error
        }
    }
    view::set_label_text(status_lbl_, line.c_str());
}

void AiVisionScreen::timer_cb(lv_timer_t* t) {
    auto* self = static_cast<AiVisionScreen*>(lv_timer_get_user_data(t));
    if (self) self->on_timer();
}

void AiVisionScreen::draw_preview() {
    if (!draw_ || !draw_->data || !canvas_) return;
    platform::CameraFrame frame;
    if (!session_.copy_preview(frame) || frame.width <= 0 || frame.height <= 0) return;
    if (frame.rgb565.size() < static_cast<size_t>(frame.width) * static_cast<size_t>(frame.height)) return;

    std::vector<uint16_t> src = frame.rgb565;
    if (tools::ai_camera_flip()) flip_rgb565_row(src, frame.width, frame.height);

    const int frame_w = frame.width;
    const int frame_h = frame.height;
    int dw = plot_w_;
    int dh = frame_h * plot_w_ / frame_w;
    if (dh > plot_h_) {
        dh = plot_h_;
        dw = std::max(1, frame_w * plot_h_ / frame_h);
    }
    fit_w_ = dw;
    fit_h_ = dh;
    fit_x_ = (plot_w_ - dw) / 2;
    fit_y_ = (plot_h_ - dh) / 2;

    auto* dst = static_cast<uint8_t*>(draw_->data);
    std::memset(dst, 0, static_cast<size_t>(stride_) * static_cast<size_t>(plot_h_));
    for (int y = 0; y < fit_h_; ++y) {
        const int sy = y * frame_h / fit_h_;
        const uint16_t* srow = src.data() + static_cast<size_t>(sy) * static_cast<size_t>(frame_w);
        auto* drow = reinterpret_cast<uint16_t*>(dst + static_cast<size_t>(fit_y_ + y) * static_cast<size_t>(stride_));
        for (int x = 0; x < fit_w_; ++x) {
            const int sx = x * frame_w / fit_w_;
            drow[fit_x_ + x] = srow[sx];
        }
    }
    draw_detections();
    lv_obj_invalidate(canvas_);
}

void AiVisionScreen::draw_detections() {
    if (!draw_ || !draw_->data) return;
    std::vector<tools::AiVisionBox> boxes;
    int fw = 0;
    int fh = 0;
    {
        std::lock_guard<std::mutex> lock(detect_mu_);
        boxes = detections_;
        fw = detect_frame_w_;
        fh = detect_frame_h_;
    }
    if (boxes.empty() || fw <= 0 || fh <= 0) return;

    auto* data = static_cast<uint8_t*>(draw_->data);
    const float sx = static_cast<float>(fit_w_) / static_cast<float>(fw);
    const float sy = static_cast<float>(fit_h_) / static_cast<float>(fh);

    for (const auto& b : boxes) {
        int x = static_cast<int>(b.x * sx + 0.5f);
        int y = static_cast<int>(b.y * sy + 0.5f);
        int w = std::max(1, static_cast<int>(b.w * sx + 0.5f));
        int h = std::max(1, static_cast<int>(b.h * sy + 0.5f));
        if (tools::ai_camera_flip()) {
            x = fit_w_ - x - w;
        }
        x += fit_x_;
        y += fit_y_;
        const uint16_t col = class_color(b.label);
        draw_rect(data, stride_, plot_w_, plot_h_, x, y, x + w, y + h, col);
        draw_label_chip(data, stride_, plot_w_, plot_h_, x, std::max(0, y - 8), b.label, b.conf, col);
    }
}

void AiVisionScreen::schedule_detect() {
    if (!tools::ai_vision_model_ready() || !tools::ai_vision_onnxruntime_ready()) return;
    if (detect_busy_.exchange(true)) return;
    if (detect_worker_.joinable()) detect_worker_.join();
    const std::string script_hint = assets().resolve(std::filesystem::path{"ai/yolox_detect.py"}).string();
    detect_worker_ = std::thread([this, script_hint]() {
        std::vector<uint8_t> jpg;
        if (!session_.snapshot_jpeg(jpg, kDetectJpegWidth, 72)) {
            detect_busy_ = false;
            return;
        }
        int frame_w = 0;
        int frame_h = 0;
        std::vector<tools::AiVisionBox> boxes;
        std::string err;
        const bool ok = tools::ai_vision_detect_jpeg(jpg, {}, boxes, err, script_hint, &frame_w, &frame_h);
        {
            std::lock_guard<std::mutex> lock(detect_mu_);
            if (ok) {
                detections_ = std::move(boxes);
                detect_frame_w_ = frame_w;
                detect_frame_h_ = frame_h;
                detect_summary_ = summarize_boxes(detections_);
            } else {
                detections_.clear();
                detect_summary_ = err.empty() ? "detect failed" : err; // i18n-ignore: error
            }
        }
        detect_busy_ = false;
    });
}

void AiVisionScreen::on_timer() {
    draw_preview();
    update_status();
    if (!tools::ai_vision_model_ready() || !tools::ai_vision_onnxruntime_ready()) return;
    if (++tick_ >= kDetectEveryTicks) {
        tick_ = 0;
        schedule_detect();
    }
}

void AiVisionScreen::do_ocr() {
    if (busy_.exchange(true)) return;
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this]() {
        std::string err;
        std::vector<uint8_t> jpg;
        if (!session_.snapshot_jpeg(jpg, 640, 75)) {
            status_msg_ = "frame capture failed"; // i18n-ignore: error
            busy_ = false;
            return;
        }
        const std::string tmp = "/tmp/kvx-ai-ocr.jpg";
        {
            std::ofstream out(tmp, std::ios::binary);
            out.write(reinterpret_cast<const char*>(jpg.data()), static_cast<std::streamsize>(jpg.size()));
        }
        std::string which;
        const int t1 = platform::run_shell("command -v tesseract", which); // i18n-ignore: command
        if (t1 != 0 || which.empty()) {
            status_msg_ = "tesseract not installed"; // i18n-ignore: error
            busy_ = false;
            return;
        }
        while (!which.empty() && (which.back() == '\n' || which.back() == ' ')) which.pop_back();
        std::string out;
        const int rc = platform::run_shell(which + " " + tmp + " stdout 2>/dev/null", out); // i18n-ignore: command
        if (rc != 0 || out.empty()) {
            status_msg_ = tr("OCR: no text");
        } else {
            while (!out.empty() && out.size() > 120) out.pop_back();
            status_msg_ = out;
        }
        busy_ = false;
    });
}

void AiVisionScreen::do_detect(bool force_now) {
    if (!tools::ai_vision_model_ready()) {
        maybe_prompt_model();
        return;
    }
    if (!tools::ai_vision_onnxruntime_ready()) {
        status_msg_ = session_.backend_name();
        update_status();
        show_toast("onnxruntime missing"); // i18n-ignore: error
        return;
    }
    if (force_now) {
        tick_ = kDetectEveryTicks;
        schedule_detect();
        return;
    }
    schedule_detect();
}

void AiVisionScreen::do_photo() {
    if (busy_.exchange(true)) return;
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this]() {
        std::vector<uint8_t> jpg;
        if (!session_.snapshot_jpeg(jpg, 1280, 85)) {
            status_msg_ = "photo failed"; // i18n-ignore: error
            busy_ = false;
            return;
        }
        const std::string dir = tools::ai_vision_stills_dir();
        const std::string path = dir + "/" + timestamp_name(".jpg");
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(jpg.data()), static_cast<std::streamsize>(jpg.size()));
        status_msg_ = sfmt(tr("saved %s"), std::filesystem::path(path).filename().c_str());
        busy_ = false;
    });
}

void AiVisionScreen::do_clip_stub() {
    if (busy_.exchange(true)) return;
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this]() {
        const std::string dir = tools::ai_vision_stills_dir();
        int saved = 0;
        for (int i = 0; i < kClipFrames; ++i) {
            std::vector<uint8_t> jpg;
            if (!session_.snapshot_jpeg(jpg, 480, 70)) continue;
            const std::string path = dir + "/" + timestamp_name(".jpg");
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(jpg.data()), static_cast<std::streamsize>(jpg.size()));
            ++saved;
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
        }
        status_msg_ = sfmt(trn("%d clip frame saved", "%d clip frames saved", saved), saved);
        busy_ = false;
    });
}

std::array<view::widgets::ActionSlot, 5> AiVisionScreen::nav_actions() { return {}; }

bool AiVisionScreen::handle_key(uint32_t key) {
    if (key == 'o' || key == 'O') {
        do_ocr();
        return true;
    }
    if (key == 'd' || key == 'D') {
        do_detect(true);
        return true;
    }
    if (key == 'p' || key == 'P') {
        do_photo();
        return true;
    }
    if (key == 'v' || key == 'V') {
        do_clip_stub();
        return true;
    }
    if (key == LV_KEY_ESC) {
        stop_session();
        view_model().go_back();
        return true;
    }
    return KvxScreen::handle_key(key);
}

} // namespace screen
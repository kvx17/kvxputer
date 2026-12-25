#include "camera_session.h"

#include "camera_settings.h"
#include "i18n.h"
#include "photo_footer.h"

#include <jpeglib.h>
#include <png.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <pwd.h>
#include <unistd.h>

#if !USE_DESKTOP
#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <dirent.h>
#endif

namespace platform {
namespace {

#if USE_DESKTOP
constexpr bool kDesktop = true;
#else
constexpr bool kDesktop = false;
#endif

std::string home_dir() {
    if (const char* home = std::getenv("HOME")) return home;
    if (auto* pw = getpwuid(getuid())) return pw->pw_dir;
    return ".";
}

uint16_t pack_rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3));
}

void unpack_rgb565(uint16_t pixel, uint8_t& r, uint8_t& g, uint8_t& b) {
    r = static_cast<uint8_t>(((pixel >> 11) & 0x1f) * 255 / 31);
    g = static_cast<uint8_t>(((pixel >> 5) & 0x3f) * 255 / 63);
    b = static_cast<uint8_t>((pixel & 0x1f) * 255 / 31);
}

std::string timestamp_name(const char* ext) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "KVX_%04d%02d%02d_%02d%02d%02d%s", tm.tm_year + 1900, tm.tm_mon + 1,
                  tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, ext);
    return buf;
}

void write_u16_le(FILE* fp, uint16_t v) {
    const uint8_t b[2] = {static_cast<uint8_t>(v & 0xff), static_cast<uint8_t>((v >> 8) & 0xff)};
    std::fwrite(b, 1, 2, fp);
}

void write_u32_le(FILE* fp, uint32_t v) {
    const uint8_t b[4] = {static_cast<uint8_t>(v & 0xff), static_cast<uint8_t>((v >> 8) & 0xff),
                          static_cast<uint8_t>((v >> 16) & 0xff), static_cast<uint8_t>((v >> 24) & 0xff)};
    std::fwrite(b, 1, 4, fp);
}

struct JpegErrMgr {
    jpeg_error_mgr pub{};
    jmp_buf jump{};
};

void jpeg_fail(j_common_ptr cinfo) {
    auto* err = reinterpret_cast<JpegErrMgr*>(cinfo->err);
    longjmp(err->jump, 1);
}

bool encode_jpeg_mem(const std::vector<uint8_t>& rgb, int w, int h, std::vector<uint8_t>& out,
                     std::string& error, int quality = 70) {
    out.clear();
    if (w <= 0 || h <= 0 || w > 4096 || h > 3072 ||
        rgb.size() < static_cast<size_t>(w) * static_cast<size_t>(h) * 3) {
        error = "bad rgb buffer";
        return false;
    }
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;
    // libjpeg's default error handler calls exit(). A failed encode must not take down the app.
    jpeg_compress_struct cinfo{};
    JpegErrMgr jerr{};
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpeg_fail;
    unsigned char* mem = nullptr;
    unsigned long mem_size = 0;
    volatile bool created = false;
    if (setjmp(jerr.jump)) {
        if (created) jpeg_destroy_compress(&cinfo);
        if (mem) std::free(mem);
        error = "jpeg encode failed";
        return false;
    }
    jpeg_create_compress(&cinfo);
    created = true;
    jpeg_mem_dest(&cinfo, &mem, &mem_size);
    cinfo.image_width = static_cast<JDIMENSION>(w);
    cinfo.image_height = static_cast<JDIMENSION>(h);
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, quality, TRUE);
    jpeg_start_compress(&cinfo, TRUE);
    while (cinfo.next_scanline < cinfo.image_height) {
        JSAMPROW row = const_cast<JSAMPROW>(&rgb[static_cast<size_t>(cinfo.next_scanline) * static_cast<size_t>(w) * 3]);
        jpeg_write_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    created = false;
    if (!mem || mem_size == 0) {
        error = "jpeg encode failed";
        return false;
    }
    out.assign(mem, mem + mem_size);
    std::free(mem);
    return true;
}

bool encode_jpeg_i420(const std::vector<uint8_t>& i420, int width, int height, int stride, const std::string& path,
                      int quality, std::string& error) {
    if (width <= 0 || height <= 0 || stride < width || (width & 1) || (height & 1) || (stride & 1) ||
        (width % 16) != 0 || (height % 16) != 0) {
        error = "still geometry cannot be encoded";
        return false;
    }
    const size_t y_size = static_cast<size_t>(stride) * static_cast<size_t>(height);
    const int uv_stride = stride / 2;
    const size_t uv_size = static_cast<size_t>(uv_stride) * static_cast<size_t>(height / 2);
    if (i420.size() < y_size + uv_size * 2) {
        error = "short yuv frame";
        return false;
    }
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;

    FILE* fp = std::fopen(path.c_str(), "wb");
    if (!fp) {
        error = "cannot write jpeg";
        return false;
    }

    jpeg_compress_struct cinfo{};
    JpegErrMgr jerr{};
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpeg_fail;
    volatile bool created = false;
    if (setjmp(jerr.jump)) {
        if (created) jpeg_destroy_compress(&cinfo);
        std::fclose(fp);
        std::remove(path.c_str());
        error = "jpeg encode failed";
        return false;
    }
    jpeg_create_compress(&cinfo);
    created = true;
    jpeg_stdio_dest(&cinfo, fp);
    cinfo.image_width = static_cast<JDIMENSION>(width);
    cinfo.image_height = static_cast<JDIMENSION>(height);
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_YCbCr;
    jpeg_set_defaults(&cinfo);
    cinfo.raw_data_in = TRUE;
    cinfo.comp_info[0].h_samp_factor = 2;
    cinfo.comp_info[0].v_samp_factor = 2;
    cinfo.comp_info[1].h_samp_factor = 1;
    cinfo.comp_info[1].v_samp_factor = 1;
    cinfo.comp_info[2].h_samp_factor = 1;
    cinfo.comp_info[2].v_samp_factor = 1;
    jpeg_set_quality(&cinfo, quality, TRUE);
    jpeg_start_compress(&cinfo, TRUE);

    const uint8_t* y_plane = i420.data();
    const uint8_t* u_plane = y_plane + y_size;
    const uint8_t* v_plane = u_plane + uv_size;
    JSAMPROW y_rows[16];
    JSAMPROW u_rows[8];
    JSAMPROW v_rows[8];
    while (cinfo.next_scanline < cinfo.image_height) {
        const size_t y_row = cinfo.next_scanline;
        const size_t uv_row = y_row / 2;
        for (size_t i = 0; i < 16; ++i) {
            const size_t row = std::min(y_row + i, static_cast<size_t>(height - 1));
            y_rows[i] = const_cast<JSAMPROW>(y_plane + row * static_cast<size_t>(stride));
        }
        for (size_t i = 0; i < 8; ++i) {
            const size_t row = std::min(uv_row + i, static_cast<size_t>(height / 2 - 1));
            u_rows[i] = const_cast<JSAMPROW>(u_plane + row * static_cast<size_t>(uv_stride));
            v_rows[i] = const_cast<JSAMPROW>(v_plane + row * static_cast<size_t>(uv_stride));
        }
        JSAMPARRAY rows[] = {y_rows, u_rows, v_rows};
        jpeg_write_raw_data(&cinfo, rows, 16);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    created = false;
    std::fclose(fp);
    return true;
}

void i420_to_rgb888(const std::vector<uint8_t>& i420, int width, int height, int stride, std::vector<uint8_t>& rgb) {
    rgb.clear();
    if (width <= 0 || height <= 0 || stride < width) return;
    const size_t y_size = static_cast<size_t>(stride) * static_cast<size_t>(height);
    const int uv_stride = stride / 2;
    const size_t uv_size = static_cast<size_t>(uv_stride) * static_cast<size_t>(height / 2);
    if (i420.size() < y_size + uv_size * 2) return;
    const uint8_t* y_plane = i420.data();
    const uint8_t* u_plane = y_plane + y_size;
    const uint8_t* v_plane = u_plane + uv_size;
    rgb.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 3);
    for (int y = 0; y < height; ++y) {
        const uint8_t* yrow = y_plane + static_cast<size_t>(y) * static_cast<size_t>(stride);
        const uint8_t* urow = u_plane + static_cast<size_t>(y / 2) * static_cast<size_t>(uv_stride);
        const uint8_t* vrow = v_plane + static_cast<size_t>(y / 2) * static_cast<size_t>(uv_stride);
        uint8_t* dst = rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(width) * 3;
        for (int x = 0; x < width; ++x) {
            const int yy = yrow[x];
            const int uu = static_cast<int>(urow[x / 2]) - 128;
            const int vv = static_cast<int>(vrow[x / 2]) - 128;
            dst[x * 3] = static_cast<uint8_t>(std::max(0, std::min(255, yy + ((1436 * vv) >> 10))));
            dst[x * 3 + 1] = static_cast<uint8_t>(std::max(0, std::min(255, yy - ((352 * uu + 731 * vv) >> 10))));
            dst[x * 3 + 2] = static_cast<uint8_t>(std::max(0, std::min(255, yy + ((1815 * uu) >> 10))));
        }
    }
}

void scale_rgb565(const std::vector<uint16_t>& src, int sw, int sh, std::vector<uint16_t>& dst, int dw, int dh) {
    dst.assign(static_cast<size_t>(dw) * static_cast<size_t>(dh), 0);
    if (sw <= 0 || sh <= 0 || src.size() < static_cast<size_t>(sw) * static_cast<size_t>(sh)) return;
    for (int y = 0; y < dh; ++y) {
        const int sy = y * sh / dh;
        for (int x = 0; x < dw; ++x) {
            const int sx = x * sw / dw;
            dst[static_cast<size_t>(y * dw + x)] = src[static_cast<size_t>(sy * sw + sx)];
        }
    }
}

void record_size_for(int w, int h, int max_dim, int& dw, int& dh) {
    if (max_dim < 2) max_dim = 320;
    // Keep a 4:3-ish ceiling tied to the long edge so portrait and landscape
    // both honor the configured cap.
    const int max_w = max_dim;
    const int max_h = std::max(2, max_dim * 3 / 4);
    dw = std::max(2, w);
    dh = std::max(2, h);
    if (dw > max_w) {
        dh = std::max(2, dh * max_w / dw);
        dw = max_w;
    }
    if (dh > max_h) {
        dw = std::max(2, dw * max_h / dh);
        dh = max_h;
    }
    dw &= ~1;
    dh &= ~1;
    if (dw < 2) dw = 2;
    if (dh < 2) dh = 2;
}

// Downscale an interleaved RGB888 image in place so its long edge is at most
// max_dim. No-op when the image already fits or max_dim <= 0. Nearest sampling.
void resize_rgb888(std::vector<uint8_t>& rgb, int& w, int& h, int max_dim) {
    if (max_dim <= 0 || w <= 0 || h <= 0) return;
    const int longest = std::max(w, h);
    if (longest <= max_dim) return;
    const int dw = std::max(1, w * max_dim / longest);
    const int dh = std::max(1, h * max_dim / longest);
    if (rgb.size() < static_cast<size_t>(w) * static_cast<size_t>(h) * 3) return;
    std::vector<uint8_t> out(static_cast<size_t>(dw) * static_cast<size_t>(dh) * 3);
    for (int y = 0; y < dh; ++y) {
        const int sy = y * h / dh;
        for (int x = 0; x < dw; ++x) {
            const int sx = x * w / dw;
            const size_t si = (static_cast<size_t>(sy) * static_cast<size_t>(w) + sx) * 3;
            const size_t di = (static_cast<size_t>(y) * static_cast<size_t>(dw) + x) * 3;
            out[di] = rgb[si];
            out[di + 1] = rgb[si + 1];
            out[di + 2] = rgb[si + 2];
        }
    }
    rgb = std::move(out);
    w = dw;
    h = dh;
}

} // namespace

std::string pictures_dir() {
    return (std::filesystem::path(home_dir()) / "Pictures").string();
}

std::string camera_stills_dir() {
    return (std::filesystem::path(home_dir()) / "Pictures" / "DCIM" / "Camera").string();
}

std::string camera_videos_dir() {
    return (std::filesystem::path(home_dir()) / "Videos" / "Camera").string();
}

CameraSession::CameraSession() = default;

CameraSession::~CameraSession() {
    stop();
}

bool CameraSession::start(std::string& error) {
    if (running_.load()) return true;
    backend_ = "none";
    error.clear();

    if (kDesktop) {
        backend_ = "simulation";
    } else {
        std::string cam_err;
        std::string v4l_err;
        if (open_libcamera(cam_err)) {
            backend_ = "libcamera";
            error.clear();
        } else if (open_v4l2(v4l_err)) {
            backend_ = "v4l2";
            error.clear();
        } else {
            backend_ = "none";
            if (cam_err == "No libcamera camera found" && !v4l_err.empty()) {
                error = v4l_err; // nothing on the camera port: only the USB hint helps
            } else if (!cam_err.empty() && !v4l_err.empty()) {
                error = cam_err + "; " + v4l_err;
            } else if (!cam_err.empty()) {
                error = cam_err;
            } else {
                error = v4l_err.empty() ? "no camera" : v4l_err;
            }
            return false;
        }
    }

    cancel_ = false;
    running_ = true;
    worker_ = std::thread([this]() { worker_loop(); });
    return true;
}

void CameraSession::stop() {
    cancel_ = true;
    stop_recording();
    if (worker_.joinable()) worker_.join();
    running_ = false;
    close_libcamera();
    close_v4l2();
}

void CameraSession::set_filter(tools::camfilter::Filter filter) {
    filter_.store(static_cast<int>(filter));
}

tools::camfilter::Filter CameraSession::filter() const {
    return static_cast<tools::camfilter::Filter>(filter_.load());
}

void CameraSession::set_brightness(float gain) {
    if (gain < 0.4f) gain = 0.4f;
    if (gain > 2.0f) gain = 2.0f;
    brightness_.store(gain);
}

float CameraSession::brightness() const {
    return brightness_.load();
}

namespace {
struct WbPreset {
    const char* name;
    float r_gain;
    float b_gain;
};
// Software white-balance presets (red/blue gain, green = 1.0). Index 0 "Auto"
// is special: gains are computed per frame (gray-world), not from this table.
constexpr WbPreset kWbPresets[] = {
    {NC_("white balance", "Auto"), 1.00f, 1.00f},
    {NC_("white balance", "Neutral"), 1.00f, 1.00f},
    {NC_("white balance", "Daylight"), 1.05f, 0.97f},
    {NC_("white balance", "Cloudy"), 1.12f, 0.92f},
    {NC_("white balance", "Tungsten"), 0.82f, 1.22f},
    {NC_("white balance", "Fluorescent"), 0.98f, 1.10f},
    {NC_("white balance", "Warm"), 1.18f, 0.88f},
    {NC_("white balance", "Cool"), 0.88f, 1.18f},
};
constexpr int kWbCount = static_cast<int>(sizeof(kWbPresets) / sizeof(kWbPresets[0]));
constexpr int kWbNeutral = 1;

float clampg(float g) { return g < 0.5f ? 0.5f : (g > 2.0f ? 2.0f : g); }

// Gray-world auto white balance: average the channels and scale R/B so their
// means match green. Subsamples for speed.
void grayworld_565(const std::vector<uint16_t>& px, float& r_gain, float& b_gain) {
    r_gain = b_gain = 1.0f;
    uint64_t sr = 0, sg = 0, sb = 0, n = 0;
    const size_t step = px.size() > 20000 ? px.size() / 20000 : 1;
    for (size_t i = 0; i < px.size(); i += step) {
        const uint16_t p = px[i];
        sr += ((p >> 11) & 0x1f) * 255 / 31;
        sg += ((p >> 5) & 0x3f) * 255 / 63;
        sb += (p & 0x1f) * 255 / 31;
        ++n;
    }
    if (n == 0 || sr == 0 || sb == 0) return;
    const double gavg = static_cast<double>(sg) / n;
    r_gain = clampg(static_cast<float>(gavg / (static_cast<double>(sr) / n)));
    b_gain = clampg(static_cast<float>(gavg / (static_cast<double>(sb) / n)));
}

void grayworld_888(const std::vector<uint8_t>& rgb, float& r_gain, float& b_gain) {
    r_gain = b_gain = 1.0f;
    uint64_t sr = 0, sg = 0, sb = 0, n = 0;
    const size_t px = rgb.size() / 3;
    const size_t step = px > 20000 ? px / 20000 : 1;
    for (size_t i = 0; i + 2 < rgb.size(); i += 3 * step) {
        sr += rgb[i];
        sg += rgb[i + 1];
        sb += rgb[i + 2];
        ++n;
    }
    if (n == 0 || sr == 0 || sb == 0) return;
    const double gavg = static_cast<double>(sg) / n;
    r_gain = clampg(static_cast<float>(gavg / (static_cast<double>(sr) / n)));
    b_gain = clampg(static_cast<float>(gavg / (static_cast<double>(sb) / n)));
}
} // namespace

void CameraSession::set_white_balance(int index) {
    if (index < 0) index = kWbCount - 1;
    if (index >= kWbCount) index = 0;
    wb_.store(index);
}

int CameraSession::white_balance() const { return wb_.load(); }

const char* CameraSession::white_balance_name() const {
    int i = wb_.load();
    if (i < 0 || i >= kWbCount) i = 0;
    return kWbPresets[i].name;
}

int CameraSession::white_balance_count() { return kWbCount; }

bool CameraSession::copy_preview(CameraFrame& out) const {
    std::lock_guard<std::mutex> lock(frame_mu_);
    if (!frame_ready_.load()) return false;
    out = latest_;
    return true;
}

void CameraSession::rgb565_to_rgb888(const std::vector<uint16_t>& src, std::vector<uint8_t>& dst) {
    dst.resize(src.size() * 3);
    for (size_t i = 0; i < src.size(); ++i) {
        uint8_t r, g, b;
        unpack_rgb565(src[i], r, g, b);
        dst[i * 3] = r;
        dst[i * 3 + 1] = g;
        dst[i * 3 + 2] = b;
    }
}

bool CameraSession::encode_jpeg_rgb888(const std::vector<uint8_t>& rgb, int w, int h,
                                       const std::string& path, std::string& error, int quality) {
    std::vector<uint8_t> jpeg;
    if (!encode_jpeg_mem(rgb, w, h, jpeg, error, quality)) return false;
    FILE* fp = std::fopen(path.c_str(), "wb");
    if (!fp) {
        error = "cannot write jpeg";
        return false;
    }
    const size_t n = std::fwrite(jpeg.data(), 1, jpeg.size(), fp);
    std::fclose(fp);
    if (n != jpeg.size()) {
        error = "short jpeg write";
        return false;
    }
    return true;
}

void CameraSession::set_details_footer(bool enabled) {
    details_footer_.store(enabled);
}

bool CameraSession::snapshot_jpeg(std::vector<uint8_t>& out, int max_dim, int quality) {
    CameraFrame frame;
    if (!copy_preview(frame) || frame.width <= 0 || frame.height <= 0) return false;
    std::vector<uint8_t> rgb;
    rgb565_to_rgb888(frame.rgb565, rgb);
    int w = frame.width;
    int h = frame.height;
    resize_rgb888(rgb, w, h, max_dim);  // preview is already filtered; just scale for the wire
    std::string error;
    return encode_jpeg_mem(rgb, w, h, out, error, quality);
}

bool CameraSession::capture_still(std::string& out_path, std::string& error, int* saved_w, int* saved_h,
                                  int* me_shot, int* me_total) {
    if (me_shot) *me_shot = 0;
    if (me_total) *me_total = 0;
    const CameraConfig cfg = camera_load_config();
    if (cfg.multi_exposure >= 2) {
        return me_capture_shot(cfg.multi_exposure, out_path, error, saved_w, saved_h, me_shot, me_total);
    }
    const std::string dir = cfg.photo_dir.empty() ? camera_stills_dir() : cfg.photo_dir;
    const int quality = cfg.photo_quality;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    out_path = (std::filesystem::path(dir) / timestamp_name(".jpg")).string();

    std::vector<uint8_t> rgb;
    int w = 0;
    int h = 0;
    SensorStill sensor;
    const bool full_still = backend_ == "libcamera" && !recording_.load() && libcamera_.still_ready();
    if (full_still) {
        if (!libcamera_.capture_sensor_still(sensor, error)) return false;
        w = sensor.width;
        h = sensor.height;
    } else {
        CameraFrame frame;
        if (!copy_preview(frame) || frame.width <= 0 || frame.height <= 0) {
            error = "no preview frame";
            return false;
        }
        w = frame.width;
        h = frame.height;
        rgb565_to_rgb888(frame.rgb565, rgb);
    }

    const auto filt = filter();
    const int stride = sensor.stride > 0 ? sensor.stride : w;
    // The I420 fast path keeps the full sensor image untouched; it can only be used
    // when no size cap is set (a cap requires resampling through the RGB path).
    const bool sensor_color = full_still && filt == tools::camfilter::Filter::Original &&
                              cfg.photo_max_dim == 0 && wb_.load() == kWbNeutral &&
                              std::fabs(brightness_.load() - 1.0f) < 0.05f;
    bool footer_in_yuv = false;
    if (sensor_color && !sensor.i420.empty()) {
        if (details_footer_.load()) {
            apply_photo_footer_i420(sensor.i420, w, h, stride, tools::camfilter::filter_name(filt));
            footer_in_yuv = true;
        }
        if (encode_jpeg_i420(sensor.i420, w, h, stride, out_path, quality, error)) {
            if (saved_w) *saved_w = w;
            if (saved_h) *saved_h = h;
            return true;
        }
    }

    try {
        if (full_still) {
            if (!sensor.rgb888.empty()) {
                rgb = std::move(sensor.rgb888);
            } else {
                i420_to_rgb888(sensor.i420, w, h, stride, rgb);
            }
            sensor.i420.clear();
            sensor.i420.shrink_to_fit();
            sensor.rgb888.clear();
            sensor.rgb888.shrink_to_fit();
            if (rgb.empty()) {
                error = "still convert failed";
                return false;
            }
            // The preview copy is already filtered. The still is the sensor image.
            tools::camfilter::apply_gain_rgb888(rgb, brightness_.load());
            {
                const int wi = wb_.load();
                if (wi == 0) {  // Auto (gray-world)
                    float rg, bg;
                    grayworld_888(rgb, rg, bg);
                    tools::camfilter::apply_white_balance_rgb888(rgb, rg, bg);
                } else if (wi > kWbNeutral && wi < kWbCount) {
                    tools::camfilter::apply_white_balance_rgb888(rgb, kWbPresets[wi].r_gain,
                                                                 kWbPresets[wi].b_gain);
                }
            }
            tools::camfilter::apply_rgb888(rgb, w, h, filt);
        }
        // Honor the configured photo size cap before stamping/encoding.
        resize_rgb888(rgb, w, h, cfg.photo_max_dim);
        if (details_footer_.load() && !footer_in_yuv) {
            apply_photo_footer(rgb, w, h, tools::camfilter::filter_name(filt));
        }
    } catch (const std::bad_alloc&) {
        error = "out of memory";
        return false;
    }
    if (!encode_jpeg_rgb888(rgb, w, h, out_path, error, quality)) return false;
    if (saved_w) *saved_w = w;
    if (saved_h) *saved_h = h;
    return true;
}

bool CameraSession::acquire_rgb888(std::vector<uint8_t>& rgb, int& w, int& h, std::string& error) {
    rgb.clear();
    w = 0;
    h = 0;
    const bool full_still = backend_ == "libcamera" && !recording_.load() && libcamera_.still_ready();
    if (full_still) {
        SensorStill sensor;
        if (!libcamera_.capture_sensor_still(sensor, error)) return false;
        w = sensor.width;
        h = sensor.height;
        const int stride = sensor.stride > 0 ? sensor.stride : w;
        if (!sensor.rgb888.empty()) rgb = std::move(sensor.rgb888);
        else i420_to_rgb888(sensor.i420, w, h, stride, rgb);
    } else {
        CameraFrame frame;
        if (!copy_preview(frame) || frame.width <= 0 || frame.height <= 0) {
            error = "no preview frame";
            return false;
        }
        w = frame.width;
        h = frame.height;
        rgb565_to_rgb888(frame.rgb565, rgb);
    }
    if (rgb.empty() || w <= 0 || h <= 0) {
        error = "acquire failed";
        return false;
    }
    tools::camfilter::apply_gain_rgb888(rgb, brightness_.load());
    const int wi = wb_.load();
    if (wi == 0) {  // Auto (gray-world)
        float rg, bg;
        grayworld_888(rgb, rg, bg);
        tools::camfilter::apply_white_balance_rgb888(rgb, rg, bg);
    } else if (wi > kWbNeutral && wi < kWbCount) {
        tools::camfilter::apply_white_balance_rgb888(rgb, kWbPresets[wi].r_gain, kWbPresets[wi].b_gain);
    }
    return true;
}

void CameraSession::me_abort() {
    me_acc_.clear();
    me_acc_.shrink_to_fit();
    me_cov_.clear();
    me_cov_.shrink_to_fit();
    me_w_ = me_h_ = me_total_ = me_done_ = 0;
    me_out_path_.clear();
}

bool CameraSession::me_capture_shot(int shots, std::string& out_path, std::string& error, int* saved_w,
                                    int* saved_h, int* me_shot, int* me_total) {
    out_path.clear();
    shots = shots < 2 ? 2 : (shots > 9 ? 9 : shots);
    if (me_total_ == 0) {  // start a fresh blend
        const CameraConfig cfg = camera_load_config();
        const std::string dir = cfg.photo_dir.empty() ? camera_stills_dir() : cfg.photo_dir;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        me_out_path_ = (std::filesystem::path(dir) / timestamp_name(".jpg")).string();
        // Honor the configured Photo size (0 = Full sensor), but cap the working long
        // edge: the blend needs float accumulator (w*h*3*4 B) + coverage buffers, which
        // the 512MB device OOM-kills (process just closes) at full sensor resolution.
        // 1920 keeps peak memory ~80MB and is plenty for this panel / sharing.
        constexpr int kMeMaxDim = 1920;
        me_cap_ = cfg.photo_max_dim;
        if (me_cap_ <= 0 || me_cap_ > kMeMaxDim) me_cap_ = kMeMaxDim;
        me_k_ = cfg.me_k_tenths / 10.0f;
        me_grain_ = cfg.me_grain;
        me_fade_ = cfg.me_fade;
        me_quality_ = cfg.photo_quality;
        me_total_ = shots;
        me_done_ = 0;
        me_acc_.clear();
        me_cov_.clear();
        me_w_ = me_h_ = 0;
    }

    // Nearest resample of an RGB888 frame to an exact w x h (frames from one sensor
    // already match; this only guards a backend that changes size between shots).
    auto resample_to = [](std::vector<uint8_t>& src, int sw, int sh, int dw, int dh) {
        if (sw == dw && sh == dh) return;
        std::vector<uint8_t> dst(static_cast<size_t>(dw) * dh * 3);
        for (int y = 0; y < dh; ++y) {
            const int sy = sh > 0 ? y * sh / dh : 0;
            for (int x = 0; x < dw; ++x) {
                const int sx = sw > 0 ? x * sw / dw : 0;
                const size_t si = (static_cast<size_t>(sy) * sw + sx) * 3;
                const size_t di = (static_cast<size_t>(y) * dw + x) * 3;
                dst[di] = src[si];
                dst[di + 1] = src[si + 1];
                dst[di + 2] = src[si + 2];
            }
        }
        src = std::move(dst);
    };

    try {
        std::vector<uint8_t> rgb;
        int fw = 0;
        int fh = 0;
        if (!acquire_rgb888(rgb, fw, fh, error)) return false;  // keep state; user can retry this shot
        resize_rgb888(rgb, fw, fh, me_cap_);
        if (me_done_ == 0) {
            me_w_ = fw;
            me_h_ = fh;
            me_acc_.assign(static_cast<size_t>(me_w_) * me_h_ * 3, 0.0f);
            me_cov_.assign(static_cast<size_t>(me_w_) * me_h_, 0.0f);
        } else if (fw != me_w_ || fh != me_h_) {
            resample_to(rgb, fw, fh, me_w_, me_h_);
        }
        // Skip the masked region (not accumulated, coverage unchanged) so other
        // exposures keep ownership of those pixels instead of being blacked out.
        tools::camfilter::me_accumulate(rgb, me_w_, me_h_,
                                        static_cast<tools::camfilter::MeMask>(me_mask_.load()),
                                        me_circle_pct_.load(), me_fade_, me_acc_, me_cov_);
        ++me_done_;
        if (me_shot) *me_shot = me_done_;
        if (me_total) *me_total = me_total_;
        if (me_done_ < me_total_) return true;  // more shots to go; file not written yet

        std::vector<uint8_t> blend;
        tools::camfilter::me_finish(me_acc_, me_cov_, me_w_, me_h_, me_k_, me_grain_, blend);
        if (blend.empty()) {
            error = "multi-exposure failed";
            me_abort();
            return false;
        }
        tools::camfilter::apply_rgb888(blend, me_w_, me_h_, filter());  // creative filter on the blend
        if (details_footer_.load()) {
            apply_photo_footer(blend, me_w_, me_h_, tools::camfilter::filter_name(filter()));
        }
        out_path = me_out_path_;
        const int w = me_w_;
        const int h = me_h_;
        const int quality = me_quality_;
        me_abort();  // blend consumed; reset for the next one
        if (!encode_jpeg_rgb888(blend, w, h, out_path, error, quality)) {
            out_path.clear();
            return false;
        }
        if (saved_w) *saved_w = w;
        if (saved_h) *saved_h = h;
    } catch (const std::bad_alloc&) {
        error = "out of memory";
        me_abort();
        return false;
    }
    return true;
}

bool CameraSession::start_recording(std::string& out_path, std::string& error) {
    if (recording_.load()) {
        out_path = record_path_;
        return true;
    }
    int src_w = 0;
    int src_h = 0;
    {
        std::lock_guard<std::mutex> fl(frame_mu_);
        if (!frame_ready_.load() || latest_.width <= 0 || latest_.height <= 0 || latest_.rgb565.empty()) {
            error = "no preview frame";
            return false;
        }
        src_w = latest_.width;
        src_h = latest_.height;
    }
    const CameraConfig cfg = camera_load_config();
    video_quality_.store(cfg.video_quality);
    int dw = 0;
    int dh = 0;
    record_size_for(src_w, src_h, cfg.video_max_dim, dw, dh);

    std::lock_guard<std::mutex> lock(record_mu_);
    if (recording_.load()) {
        out_path = record_path_;
        return true;
    }
    const std::string dir = cfg.video_dir.empty() ? camera_videos_dir() : cfg.video_dir;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    record_path_ = (std::filesystem::path(dir) / timestamp_name(".avi")).string();
    avi_fp_ = std::fopen(record_path_.c_str(), "wb+");
    if (!avi_fp_) {
        error = "cannot open avi";
        record_path_.clear();
        return false;
    }
    avi_w_ = dw;
    avi_h_ = dh;
    avi_frames_ = 0;
    avi_index_.clear();

    auto fourcc = [&](const char* tag) { std::fwrite(tag, 1, 4, avi_fp_); };

    fourcc("RIFF");
    write_u32_le(avi_fp_, 0);
    fourcc("AVI ");

    const long hdrl_list = std::ftell(avi_fp_);
    fourcc("LIST");
    write_u32_le(avi_fp_, 0);
    fourcc("hdrl");

    fourcc("avih");
    write_u32_le(avi_fp_, 56);
    write_u32_le(avi_fp_, 100000);
    write_u32_le(avi_fp_, 0);
    write_u32_le(avi_fp_, 0);
    write_u32_le(avi_fp_, 0x10);
    avi_frames_pos_ = std::ftell(avi_fp_);
    write_u32_le(avi_fp_, 0);
    write_u32_le(avi_fp_, 0);
    write_u32_le(avi_fp_, 1);
    write_u32_le(avi_fp_, static_cast<uint32_t>(dw * dh * 3));
    write_u32_le(avi_fp_, static_cast<uint32_t>(dw));
    write_u32_le(avi_fp_, static_cast<uint32_t>(dh));
    write_u32_le(avi_fp_, 0);
    write_u32_le(avi_fp_, 0);
    write_u32_le(avi_fp_, 0);
    write_u32_le(avi_fp_, 0);

    const long strl_list = std::ftell(avi_fp_);
    fourcc("LIST");
    write_u32_le(avi_fp_, 0);
    fourcc("strl");
    fourcc("strh");
    write_u32_le(avi_fp_, 56);
    fourcc("vids");
    fourcc("MJPG");
    write_u32_le(avi_fp_, 0);
    write_u16_le(avi_fp_, 0);
    write_u16_le(avi_fp_, 0);
    write_u32_le(avi_fp_, 0);
    write_u32_le(avi_fp_, 1);
    write_u32_le(avi_fp_, 10);
    write_u32_le(avi_fp_, 0);
    avi_strh_len_pos_ = std::ftell(avi_fp_);
    write_u32_le(avi_fp_, 0);
    write_u32_le(avi_fp_, static_cast<uint32_t>(dw * dh * 3));
    write_u32_le(avi_fp_, 0);
    write_u16_le(avi_fp_, 0);
    write_u16_le(avi_fp_, 0);
    write_u16_le(avi_fp_, static_cast<uint16_t>(dw));
    write_u16_le(avi_fp_, static_cast<uint16_t>(dh));
    fourcc("strf");
    write_u32_le(avi_fp_, 40);
    write_u32_le(avi_fp_, 40);
    write_u32_le(avi_fp_, static_cast<uint32_t>(dw));
    write_u32_le(avi_fp_, static_cast<uint32_t>(dh));
    write_u16_le(avi_fp_, 1);
    write_u16_le(avi_fp_, 24);
    fourcc("MJPG");
    write_u32_le(avi_fp_, static_cast<uint32_t>(dw * dh * 3));
    write_u32_le(avi_fp_, 0);
    write_u32_le(avi_fp_, 0);
    write_u32_le(avi_fp_, 0);
    write_u32_le(avi_fp_, 0);

    const long strl_end = std::ftell(avi_fp_);
    std::fseek(avi_fp_, strl_list + 4, SEEK_SET);
    write_u32_le(avi_fp_, static_cast<uint32_t>(strl_end - (strl_list + 8)));
    const long hdrl_end = strl_end;
    std::fseek(avi_fp_, hdrl_list + 4, SEEK_SET);
    write_u32_le(avi_fp_, static_cast<uint32_t>(hdrl_end - (hdrl_list + 8)));
    std::fseek(avi_fp_, 0, SEEK_END);

    avi_movi_list_pos_ = std::ftell(avi_fp_);
    fourcc("LIST");
    write_u32_le(avi_fp_, 0);
    fourcc("movi");

    recording_ = true;
    out_path = record_path_;
    return true;
}

bool CameraSession::append_avi_frame(const std::vector<uint8_t>& jpeg) {
    std::lock_guard<std::mutex> lock(record_mu_);
    if (!avi_fp_ || !recording_.load() || jpeg.empty()) return false;
    const long chunk = std::ftell(avi_fp_);
    if (chunk < 0) return false;
    if (std::fwrite("00dc", 1, 4, avi_fp_) != 4) return false;
    write_u32_le(avi_fp_, static_cast<uint32_t>(jpeg.size()));
    if (std::fwrite(jpeg.data(), 1, jpeg.size(), avi_fp_) != jpeg.size()) return false;
    if (jpeg.size() & 1) {
        const uint8_t pad = 0;
        std::fwrite(&pad, 1, 1, avi_fp_);
    }
    const long movi_data = avi_movi_list_pos_ + 8;
    avi_index_.push_back(AviChunk{static_cast<uint32_t>(chunk - movi_data), static_cast<uint32_t>(jpeg.size())});
    ++avi_frames_;
    return true;
}

bool CameraSession::finish_avi() {
    if (!avi_fp_) return false;
    const long movi_end = std::ftell(avi_fp_);
    if (movi_end >= avi_movi_list_pos_ + 8) {
        std::fseek(avi_fp_, avi_movi_list_pos_ + 4, SEEK_SET);
        write_u32_le(avi_fp_, static_cast<uint32_t>(movi_end - (avi_movi_list_pos_ + 8)));
    }
    std::fseek(avi_fp_, 0, SEEK_END);
    std::fwrite("idx1", 1, 4, avi_fp_);
    write_u32_le(avi_fp_, static_cast<uint32_t>(avi_index_.size() * 16));
    for (const auto& chunk : avi_index_) {
        std::fwrite("00dc", 1, 4, avi_fp_);
        write_u32_le(avi_fp_, 0x10);
        write_u32_le(avi_fp_, chunk.offset);
        write_u32_le(avi_fp_, chunk.size);
    }
    if (avi_frames_pos_ > 0) {
        std::fseek(avi_fp_, avi_frames_pos_, SEEK_SET);
        write_u32_le(avi_fp_, avi_frames_);
    }
    if (avi_strh_len_pos_ > 0) {
        std::fseek(avi_fp_, avi_strh_len_pos_, SEEK_SET);
        write_u32_le(avi_fp_, avi_frames_);
    }
    std::fseek(avi_fp_, 0, SEEK_END);
    const long file_end = std::ftell(avi_fp_);
    if (file_end >= 8) {
        std::fseek(avi_fp_, 4, SEEK_SET);
        write_u32_le(avi_fp_, static_cast<uint32_t>(file_end - 8));
    }
    std::fclose(avi_fp_);
    avi_fp_ = nullptr;
    avi_index_.clear();
    return true;
}

void CameraSession::stop_recording() {
    std::lock_guard<std::mutex> lock(record_mu_);
    if (!recording_.load()) return;
    recording_ = false;
    finish_avi();
}

void CameraSession::generate_simulation_frame(std::vector<uint16_t>& out, int w, int h, uint32_t tick) {
    out.resize(static_cast<size_t>(w * h));
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int cx = (x + static_cast<int>(tick)) % w;
            const uint8_t r = static_cast<uint8_t>((cx * 255) / std::max(1, w - 1));
            const uint8_t g = static_cast<uint8_t>((y * 255) / std::max(1, h - 1));
            const uint8_t b = static_cast<uint8_t>((std::sin((x + tick) * 0.05f) * 0.5f + 0.5f) * 255);
            out[static_cast<size_t>(y * w + x)] = pack_rgb565(r, g, b);
        }
    }
}

bool CameraSession::open_libcamera(std::string& error) {
#if USE_DESKTOP
    error = "no libcamera on desktop";
    return false;
#else
    return libcamera_.start(error);
#endif
}

void CameraSession::close_libcamera() {
    libcamera_.stop();
}

bool CameraSession::grab_libcamera(std::vector<uint16_t>& out, int& w, int& h) {
    return libcamera_.copy_frame(out, w, h);
}

bool CameraSession::open_v4l2(std::string& error) {
#if USE_DESKTOP
    (void)error;
    return false;
#else
    close_v4l2();
    std::vector<int> indices;
    DIR* dir = opendir("/dev");
    if (!dir) {
        error = "cannot list /dev";
        return false;
    }
    while (auto* ent = readdir(dir)) {
        if (std::strncmp(ent->d_name, "video", 5) != 0) continue;
        char* end = nullptr;
        const long n = std::strtol(ent->d_name + 5, &end, 10);
        if (end && *end == '\0' && n >= 0) indices.push_back(static_cast<int>(n));
    }
    closedir(dir);
    std::sort(indices.begin(), indices.end());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    if (indices.empty()) {
        error = "no /dev/video*";
        return false;
    }

    std::string last;
    bool saw_usb = false; // a USB capture node existed but failed to open
    for (int idx : indices) {
        const std::string path = "/dev/video" + std::to_string(idx);
        std::string err;
        if (open_v4l2_device(path, err)) {
            error.clear();
            return true;
        }
        if (err.find("skip non-USB") == std::string::npos &&
            err.find("not a streaming capture device") == std::string::npos) {
            saw_usb = true;
            if (!err.empty()) last = err;
        }
    }
    // Onboard ISP / codec nodes are not cameras: say what the user can do about it.
    error = saw_usb ? (last.empty() ? "USB camera failed to start" : last) // i18n-ignore: error
                    : "No USB camera found. Plug one in."; // i18n-ignore: error
    return false;
#endif
}

bool CameraSession::open_v4l2_device(const std::string& path, std::string& error) {
#if USE_DESKTOP
    (void)path;
    (void)error;
    return false;
#else
    close_v4l2();
    v4l2_fd_ = ::open(path.c_str(), O_RDWR | O_NONBLOCK);
    if (v4l2_fd_ < 0) {
        error = path + ": open failed";
        return false;
    }

    v4l2_capability cap{};
    if (ioctl(v4l2_fd_, VIDIOC_QUERYCAP, &cap) < 0) {
        error = path + ": QUERYCAP failed";
        close_v4l2();
        return false;
    }
    const uint32_t caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
    if (!(caps & V4L2_CAP_VIDEO_CAPTURE) || !(caps & V4L2_CAP_STREAMING)) {
        error = path + ": not a streaming capture device";
        close_v4l2();
        return false;
    }

    // Prefer USB UVC. Onboard CSI nodes often advertise capture but need libcamera;
    // STREAMON fails on those (what you saw as VIDIOC_STREAMON failed).
    const std::string driver(reinterpret_cast<const char*>(cap.driver));
    const std::string bus(reinterpret_cast<const char*>(cap.bus_info));
    const bool usb = driver == "uvcvideo" || bus.rfind("usb", 0) == 0;
    if (!usb) {
        error = path + ": skip non-USB (" + driver + ")";
        close_v4l2();
        return false;
    }

    const uint32_t formats[] = {V4L2_PIX_FMT_YUYV, V4L2_PIX_FMT_RGB565, V4L2_PIX_FMT_MJPEG};
    bool fmt_ok = false;
    v4l2_format fmt{};
    for (uint32_t pix : formats) {
        fmt = {};
        fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        fmt.fmt.pix.width = 640;
        fmt.fmt.pix.height = 480;
        fmt.fmt.pix.pixelformat = pix;
        fmt.fmt.pix.field = V4L2_FIELD_ANY;
        if (ioctl(v4l2_fd_, VIDIOC_S_FMT, &fmt) == 0 && fmt.fmt.pix.pixelformat == pix) {
            fmt_ok = true;
            break;
        }
    }
    if (!fmt_ok) {
        error = path + ": S_FMT failed";
        close_v4l2();
        return false;
    }
    v4l2_w_ = static_cast<int>(fmt.fmt.pix.width);
    v4l2_h_ = static_cast<int>(fmt.fmt.pix.height);
    v4l2_pixfmt_ = fmt.fmt.pix.pixelformat;

    v4l2_requestbuffers req{};
    req.count = 4;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(v4l2_fd_, VIDIOC_REQBUFS, &req) < 0 || req.count < 2) {
        error = path + ": REQBUFS failed";
        close_v4l2();
        return false;
    }
    v4l2_bufs_.assign(req.count, {});
    for (uint32_t i = 0; i < req.count; ++i) {
        v4l2_buffer buf{};
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (ioctl(v4l2_fd_, VIDIOC_QUERYBUF, &buf) < 0) {
            error = path + ": QUERYBUF failed";
            close_v4l2();
            return false;
        }
        void* mem = mmap(nullptr, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, v4l2_fd_, buf.m.offset);
        if (mem == MAP_FAILED) {
            error = path + ": mmap failed";
            close_v4l2();
            return false;
        }
        v4l2_bufs_[i] = {mem, buf.length};
    }
    for (uint32_t i = 0; i < req.count; ++i) {
        v4l2_buffer buf{};
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (ioctl(v4l2_fd_, VIDIOC_QBUF, &buf) < 0) {
            error = path + ": QBUF failed";
            close_v4l2();
            return false;
        }
    }
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(v4l2_fd_, VIDIOC_STREAMON, &type) < 0) {
        error = path + ": STREAMON failed";
        close_v4l2();
        return false;
    }
    return true;
#endif
}

void CameraSession::close_v4l2() {
#if !USE_DESKTOP
    if (v4l2_fd_ >= 0) {
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl(v4l2_fd_, VIDIOC_STREAMOFF, &type);
    }
    for (auto& b : v4l2_bufs_) {
        if (b.start && b.start != MAP_FAILED) munmap(b.start, b.length);
    }
    v4l2_bufs_.clear();
    if (v4l2_fd_ >= 0) {
        ::close(v4l2_fd_);
        v4l2_fd_ = -1;
    }
#endif
}

bool CameraSession::grab_v4l2(std::vector<uint16_t>& out, int& w, int& h) {
#if USE_DESKTOP
    (void)out;
    (void)w;
    (void)h;
    return false;
#else
    if (v4l2_fd_ < 0 || v4l2_bufs_.empty()) return false;
    v4l2_buffer buf{};
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    if (ioctl(v4l2_fd_, VIDIOC_DQBUF, &buf) < 0) return false;
    if (buf.index >= v4l2_bufs_.size()) {
        ioctl(v4l2_fd_, VIDIOC_QBUF, &buf);
        return false;
    }
    w = v4l2_w_;
    h = v4l2_h_;
    out.resize(static_cast<size_t>(w * h));
    const auto* src = static_cast<const uint8_t*>(v4l2_bufs_[buf.index].start);
    if (v4l2_pixfmt_ == V4L2_PIX_FMT_RGB565) {
        std::memcpy(out.data(), src, out.size() * sizeof(uint16_t));
    } else if (v4l2_pixfmt_ == V4L2_PIX_FMT_YUYV) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; x += 2) {
                const size_t i = static_cast<size_t>((y * w + x) * 2);
                const int y0 = src[i];
                const int u = src[i + 1];
                const int y1 = src[i + 2];
                const int v = src[i + 3];
                auto yuv = [](int yy, int uu, int vv, uint8_t& r, uint8_t& g, uint8_t& b) {
                    const int c = yy - 16;
                    const int d = uu - 128;
                    const int e = vv - 128;
                    r = static_cast<uint8_t>(std::max(0, std::min(255, (298 * c + 409 * e + 128) >> 8)));
                    g = static_cast<uint8_t>(
                        std::max(0, std::min(255, (298 * c - 100 * d - 208 * e + 128) >> 8)));
                    b = static_cast<uint8_t>(std::max(0, std::min(255, (298 * c + 516 * d + 128) >> 8)));
                };
                uint8_t r, g, b;
                yuv(y0, u, v, r, g, b);
                out[static_cast<size_t>(y * w + x)] = pack_rgb565(r, g, b);
                if (x + 1 < w) {
                    yuv(y1, u, v, r, g, b);
                    out[static_cast<size_t>(y * w + x + 1)] = pack_rgb565(r, g, b);
                }
            }
        }
    } else {
        // MJPEG or unknown: keep last frame / black
        std::fill(out.begin(), out.end(), 0);
    }
    ioctl(v4l2_fd_, VIDIOC_QBUF, &buf);
    return true;
#endif
}

void CameraSession::worker_loop() {
    constexpr int kW = 320;
    constexpr int kH = 134; // content height when chrome visible; screen may resize
    std::vector<uint16_t> raw;
    while (!cancel_.load()) {
        int w = kW;
        int h = kH;
        bool ok = false;
        if (backend_ == "simulation") {
            generate_simulation_frame(raw, w, h, tick_++);
            ok = true;
        } else if (backend_ == "libcamera") {
            ok = grab_libcamera(raw, w, h);
            if (!ok) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                continue;
            }
        } else if (backend_ == "v4l2") {
            ok = grab_v4l2(raw, w, h);
            if (!ok) {
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
                continue;
            }
        } else {
            break;
        }

        const float gain = brightness_.load();
        tools::camfilter::apply_gain_rgb565(raw, gain);
        {
            const int wi = wb_.load();
            if (wi == 0) {  // Auto (gray-world)
                float rg, bg;
                grayworld_565(raw, rg, bg);
                tools::camfilter::apply_white_balance_rgb565(raw, rg, bg);
            } else if (wi > kWbNeutral && wi < kWbCount) {
                tools::camfilter::apply_white_balance_rgb565(raw, kWbPresets[wi].r_gain, kWbPresets[wi].b_gain);
            }
        }
        const auto filt = static_cast<tools::camfilter::Filter>(filter_.load());
        tools::camfilter::apply_rgb565(raw, w, h, filt);

        {
            std::lock_guard<std::mutex> lock(frame_mu_);
            latest_.width = w;
            latest_.height = h;
            latest_.rgb565 = raw;
            frame_ready_ = true;
        }

        if (recording_.load() && w > 0 && h > 0 &&
            raw.size() >= static_cast<size_t>(w) * static_cast<size_t>(h)) {
            try {
                std::vector<uint16_t> scaled;
                const uint16_t* src = raw.data();
                int fw = w;
                int fh = h;
                if (w != avi_w_ || h != avi_h_) {
                    scale_rgb565(raw, w, h, scaled, avi_w_, avi_h_);
                    src = scaled.data();
                    fw = avi_w_;
                    fh = avi_h_;
                }
                std::vector<uint8_t> rgb(static_cast<size_t>(fw) * static_cast<size_t>(fh) * 3);
                for (size_t i = 0; i < static_cast<size_t>(fw) * static_cast<size_t>(fh); ++i) {
                    uint8_t r, g, b;
                    unpack_rgb565(src[i], r, g, b);
                    rgb[i * 3] = r;
                    rgb[i * 3 + 1] = g;
                    rgb[i * 3 + 2] = b;
                }
                std::vector<uint8_t> jpeg;
                std::string err;
                if (encode_jpeg_mem(rgb, fw, fh, jpeg, err, video_quality_.load())) append_avi_frame(jpeg);
            } catch (const std::exception&) {
                // Drop this frame. A failed encode must not kill the camera thread.
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100)); // ~10 fps
    }
}

bool decode_image_rgb565(const std::string& path, std::vector<uint16_t>& out, int& width, int& height,
                         std::string& error, int max_pixels) {
    out.clear();
    width = 0;
    height = 0;
    error.clear();
    const std::filesystem::path p(path);
    std::string ext = p.extension().string();
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    auto finish_rgb = [&](std::vector<uint8_t>& rgb, int w, int h) {
        int dw = w;
        int dh = h;
        if (w * h > max_pixels && max_pixels > 0) {
            const float scale = std::sqrt(static_cast<float>(max_pixels) / static_cast<float>(w * h));
            dw = std::max(1, static_cast<int>(w * scale));
            dh = std::max(1, static_cast<int>(h * scale));
        }
        out.resize(static_cast<size_t>(dw * dh));
        for (int y = 0; y < dh; ++y) {
            const int sy = y * h / dh;
            for (int x = 0; x < dw; ++x) {
                const int sx = x * w / dw;
                const size_t si = static_cast<size_t>(sy * w + sx) * 3;
                out[static_cast<size_t>(y * dw + x)] = pack_rgb565(rgb[si], rgb[si + 1], rgb[si + 2]);
            }
        }
        width = dw;
        height = dh;
        return true;
    };

    if (ext == ".png") {
        FILE* fp = std::fopen(path.c_str(), "rb");
        if (!fp) {
            error = "open failed";
            return false;
        }
        png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
        png_infop info = png ? png_create_info_struct(png) : nullptr;
        if (!png || !info || setjmp(png_jmpbuf(png))) {
            if (png) png_destroy_read_struct(&png, info ? &info : nullptr, nullptr);
            std::fclose(fp);
            error = "png decode failed";
            return false;
        }
        png_init_io(png, fp);
        png_read_info(png, info);
        const int w = static_cast<int>(png_get_image_width(png, info));
        const int h = static_cast<int>(png_get_image_height(png, info));
        const png_byte color = png_get_color_type(png, info);
        const png_byte bit = png_get_bit_depth(png, info);
        if (bit == 16) png_set_strip_16(png);
        if (color == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
        if (color == PNG_COLOR_TYPE_GRAY && bit < 8) png_set_expand_gray_1_2_4_to_8(png);
        if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
        if (color == PNG_COLOR_TYPE_GRAY || color == PNG_COLOR_TYPE_GRAY_ALPHA) png_set_gray_to_rgb(png);
        if (color == PNG_COLOR_TYPE_RGB_ALPHA || color == PNG_COLOR_TYPE_GRAY_ALPHA) {
            png_set_strip_alpha(png);
        }
        png_read_update_info(png, info);
        std::vector<uint8_t> rgb(static_cast<size_t>(w * h * 3));
        std::vector<png_bytep> rows(static_cast<size_t>(h));
        for (int y = 0; y < h; ++y) {
            rows[static_cast<size_t>(y)] = rgb.data() + static_cast<size_t>(y) * w * 3;
        }
        png_read_image(png, rows.data());
        png_destroy_read_struct(&png, &info, nullptr);
        std::fclose(fp);
        return finish_rgb(rgb, w, h);
    }

    if (ext == ".jpg" || ext == ".jpeg") {
        FILE* fp = std::fopen(path.c_str(), "rb");
        if (!fp) {
            error = "open failed";
            return false;
        }
        jpeg_decompress_struct cinfo{};
        jpeg_error_mgr jerr{};
        cinfo.err = jpeg_std_error(&jerr);
        jpeg_create_decompress(&cinfo);
        jpeg_stdio_src(&cinfo, fp);
        if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
            jpeg_destroy_decompress(&cinfo);
            std::fclose(fp);
            error = "jpeg header failed";
            return false;
        }
        cinfo.out_color_space = JCS_RGB;
        jpeg_start_decompress(&cinfo);
        const int w = static_cast<int>(cinfo.output_width);
        const int h = static_cast<int>(cinfo.output_height);
        std::vector<uint8_t> rgb(static_cast<size_t>(w * h * 3));
        while (cinfo.output_scanline < cinfo.output_height) {
            JSAMPROW row = &rgb[static_cast<size_t>(cinfo.output_scanline) * w * 3];
            jpeg_read_scanlines(&cinfo, &row, 1);
        }
        jpeg_finish_decompress(&cinfo);
        jpeg_destroy_decompress(&cinfo);
        std::fclose(fp);
        return finish_rgb(rgb, w, h);
    }

    error = "unsupported image type";
    return false;
}

bool decode_jpeg_rgb565(const uint8_t* data, size_t size, std::vector<uint16_t>& out, int& width, int& height,
                        std::string& error, int max_pixels) {
    out.clear();
    width = 0;
    height = 0;
    error.clear();
    if (!data || size < 4) {
        error = "empty jpeg";
        return false;
    }
    jpeg_decompress_struct cinfo{};
    JpegErrMgr jerr{};
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpeg_fail;
    // malloc, not a C++ vector: libjpeg errors longjmp, which must not skip a destructor.
    uint8_t* rgb = nullptr;
    volatile bool created = false;
    int w = 0;
    int h = 0;
    if (setjmp(jerr.jump)) {
        if (created) jpeg_destroy_decompress(&cinfo);
        std::free(rgb);
        error = "jpeg decode failed";
        return false;
    }
    jpeg_create_decompress(&cinfo);
    created = true;
    jpeg_mem_src(&cinfo, const_cast<unsigned char*>(data), static_cast<unsigned long>(size));
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        error = "jpeg header failed";
        return false;
    }
    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);
    w = static_cast<int>(cinfo.output_width);
    h = static_cast<int>(cinfo.output_height);
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) {
        jpeg_destroy_decompress(&cinfo);
        error = "bad jpeg size";
        return false;
    }
    rgb = static_cast<uint8_t*>(std::malloc(static_cast<size_t>(w) * static_cast<size_t>(h) * 3));
    if (!rgb) {
        jpeg_destroy_decompress(&cinfo);
        error = "out of memory";
        return false;
    }
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW row = rgb + static_cast<size_t>(cinfo.output_scanline) * static_cast<size_t>(w) * 3;
        jpeg_read_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    created = false;

    int dw = w;
    int dh = h;
    if (w * h > max_pixels && max_pixels > 0) {
        const float scale = std::sqrt(static_cast<float>(max_pixels) / static_cast<float>(w * h));
        dw = std::max(1, static_cast<int>(w * scale));
        dh = std::max(1, static_cast<int>(h * scale));
    }
    out.resize(static_cast<size_t>(dw) * static_cast<size_t>(dh));
    for (int y = 0; y < dh; ++y) {
        const int sy = y * h / dh;
        for (int x = 0; x < dw; ++x) {
            const int sx = x * w / dw;
            const size_t si = (static_cast<size_t>(sy) * static_cast<size_t>(w) + static_cast<size_t>(sx)) * 3;
            out[static_cast<size_t>(y * dw + x)] = pack_rgb565(rgb[si], rgb[si + 1], rgb[si + 2]);
        }
    }
    std::free(rgb);
    width = dw;
    height = dh;
    return true;
}

} // namespace platform

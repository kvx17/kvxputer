/*
 * SPDX-License-Identifier: MIT
 */

#include "pointer_map.h"

#include "linux_input.h"
#include "theme.h"
#include "ui_profile.h"

#include "lvgl.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace platform {

void pointer_right_click(bool pressed) {
    inject_key_state(kKeyTab, pressed);
}

bool pointer_wheel(int32_t x, int32_t y, int32_t wheel_x, int32_t wheel_y) {
    if (wheel_x == 0 && wheel_y == 0) return true;
    lv_point_t p{x, y};
    lv_obj_t* obj = lv_indev_search_obj(lv_layer_top(), &p);
    if (!obj) obj = lv_indev_search_obj(lv_screen_active(), &p);
    constexpr int32_t kStep = 64;
    for (lv_obj_t* o = obj; o; o = lv_obj_get_parent(o)) {
        if (wheel_y != 0 && lv_obj_has_flag(o, LV_OBJ_FLAG_USER_1)) {
            int32_t diff = -wheel_y;
            lv_obj_send_event(o, LV_EVENT_ROTARY, &diff);
            return true;
        }
        if (!lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE)) continue;
        if (!(lv_obj_get_scroll_dir(o) & (wheel_y != 0 ? LV_DIR_VER : LV_DIR_HOR))) continue;
        constexpr int32_t kMinRoom = 12;
        const int32_t room_px = ui::px(kMinRoom);
        const bool room = wheel_y > 0 ? lv_obj_get_scroll_top(o) > room_px
                        : wheel_y < 0 ? lv_obj_get_scroll_bottom(o) > room_px
                        : wheel_x > 0 ? lv_obj_get_scroll_right(o) > room_px
                                      : lv_obj_get_scroll_left(o) > room_px;
        if (!room) continue;
        lv_obj_scroll_by_bounded(o, -wheel_x * kStep, wheel_y * kStep, LV_ANIM_ON);
        return true;
    }
    const uint32_t key = wheel_y > 0 ? LV_KEY_UP : wheel_y < 0 ? LV_KEY_DOWN
                       : wheel_x > 0 ? LV_KEY_RIGHT : LV_KEY_LEFT;
    const int n = std::abs(wheel_y != 0 ? wheel_y : wheel_x);
    for (int i = 0; i < n; ++i) inject_key(key);
    return true;
}

lv_obj_t* attach_pointer_cursor(lv_indev_t* indev) {
    if (!indev) return nullptr;
    lv_obj_t* cursor = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(cursor);
    lv_obj_set_size(cursor, ui::px(7), ui::px(7));
    lv_obj_set_style_bg_color(cursor, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(cursor, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(cursor, lv_color_hex(0x000000), 0);
    lv_obj_set_style_border_width(cursor, 1, 0);
    lv_obj_set_style_radius(cursor, LV_RADIUS_CIRCLE, 0);
    lv_obj_clear_flag(cursor, LV_OBJ_FLAG_CLICKABLE);
    lv_indev_set_cursor(indev, cursor);
    return cursor;
}

} // namespace platform

#if !KVX_SDL_HOST
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>

namespace platform {
namespace {

struct EvdevMouse {
    int fd{-1};
    int32_t x{view::kScreenWidth / 2};
    int32_t y{view::kScreenHeight / 2};
    bool left{false};
    lv_indev_t* indev{nullptr};
    lv_obj_t* cursor{nullptr};
    lv_display_t* display{nullptr};
    lv_timer_t* hotplug{nullptr};
    std::string path;
};

EvdevMouse g_mouse;

bool test_bit(const unsigned long* bits, int bit) {
    const int bits_per_word = static_cast<int>(sizeof(unsigned long) * 8);
    return (bits[bit / bits_per_word] & (1UL << (bit % bits_per_word))) != 0;
}

bool is_mouse_device(int fd) {
    unsigned long ev_bits[(EV_MAX / (sizeof(unsigned long) * 8)) + 1] = {};
    unsigned long rel_bits[(REL_MAX / (sizeof(unsigned long) * 8)) + 1] = {};
    unsigned long key_bits[(KEY_MAX / (sizeof(unsigned long) * 8)) + 1] = {};
    if (ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits) < 0) return false;
    if (!test_bit(ev_bits, EV_REL) || !test_bit(ev_bits, EV_KEY)) return false;
    if (ioctl(fd, EVIOCGBIT(EV_REL, sizeof(rel_bits)), rel_bits) < 0) return false;
    if (!test_bit(rel_bits, REL_X) || !test_bit(rel_bits, REL_Y)) return false;
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) < 0) return false;
    if (!test_bit(key_bits, BTN_LEFT)) return false;
    char name[128] = {};
    ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
    return std::strstr(name, "tca8418") == nullptr;
}

void close_mouse() {
    if (g_mouse.fd >= 0) {
        ioctl(g_mouse.fd, EVIOCGRAB, 0);
        close(g_mouse.fd);
        g_mouse.fd = -1;
    }
    g_mouse.path.clear();
    g_mouse.left = false;
    if (g_mouse.cursor) lv_obj_add_flag(g_mouse.cursor, LV_OBJ_FLAG_HIDDEN);
}

bool open_mouse_path(const char* path) {
    const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    if (!is_mouse_device(fd)) {
        close(fd);
        return false;
    }
    if (ioctl(fd, EVIOCGRAB, 1) < 0) {
        LV_LOG_WARN("mouse grab failed on %s: %s", path, strerror(errno));
    }
    g_mouse.fd = fd;
    g_mouse.path = path;
    char name[128] = {};
    ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
    LV_LOG_INFO("using evdev mouse %s (%s)", path, name[0] ? name : "unknown");
    if (g_mouse.cursor) lv_obj_clear_flag(g_mouse.cursor, LV_OBJ_FLAG_HIDDEN);
    return true;
}

void discover_mouse() {
    if (g_mouse.fd >= 0) return;
    auto* dir = opendir("/dev/input");
    if (!dir) return;
    while (auto* entry = readdir(dir)) {
        if (std::strncmp(entry->d_name, "event", 5) != 0) continue;
        std::string path = std::string("/dev/input/") + entry->d_name;
        if (open_mouse_path(path.c_str())) break;
    }
    closedir(dir);
}

void mouse_read_cb(lv_indev_t* indev, lv_indev_data_t* data) {
    LV_UNUSED(indev);
    if (g_mouse.fd >= 0) {
        input_event ev{};
        ssize_t n = 0;
        while ((n = read(g_mouse.fd, &ev, sizeof(ev))) == static_cast<ssize_t>(sizeof(ev))) {
            if (ev.type == EV_REL) {
                if (ev.code == REL_X) g_mouse.x += ev.value;
                else if (ev.code == REL_Y) g_mouse.y += ev.value;
                else if (ev.code == REL_WHEEL) pointer_wheel(g_mouse.x, g_mouse.y, 0, ev.value);
                else if (ev.code == REL_HWHEEL) pointer_wheel(g_mouse.x, g_mouse.y, ev.value, 0);
            } else if (ev.type == EV_KEY) {
                if (ev.code == BTN_LEFT) g_mouse.left = ev.value != 0;
                else if (ev.code == BTN_RIGHT) pointer_right_click(ev.value != 0);
            }
        }
        if (n < 0 && (errno == ENODEV || errno == EBADF || errno == ENOENT)) close_mouse();
        g_mouse.x = std::clamp(g_mouse.x, 0, view::kScreenWidth - 1);
        g_mouse.y = std::clamp(g_mouse.y, 0, view::kScreenHeight - 1);
    }
    data->point.x = g_mouse.x;
    data->point.y = g_mouse.y;
    data->state = g_mouse.left ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void hotplug_cb(lv_timer_t* timer) {
    LV_UNUSED(timer);
    if (g_mouse.fd >= 0) {
        if (fcntl(g_mouse.fd, F_GETFD) < 0) close_mouse();
        else return;
    }
    discover_mouse();
}

} // namespace

void init_pointer_input(lv_display_t* display) {
    if (!display || g_mouse.indev) return;
    g_mouse.display = display;
    g_mouse.indev = lv_indev_create();
    lv_indev_set_type(g_mouse.indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(g_mouse.indev, mouse_read_cb);
    lv_indev_set_display(g_mouse.indev, display);
    g_mouse.cursor = attach_pointer_cursor(g_mouse.indev);
    if (g_mouse.cursor) lv_obj_add_flag(g_mouse.cursor, LV_OBJ_FLAG_HIDDEN);
    discover_mouse();
    g_mouse.hotplug = lv_timer_create(hotplug_cb, 1000, nullptr);
}

} // namespace platform
#else
namespace platform {
void init_pointer_input(lv_display_t* display) { LV_UNUSED(display); }
} // namespace platform
#endif


/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "lvgl.h"

#include <cstdint>

namespace platform {

// Right click / two-finger tap opens the Tab context menu.
void pointer_right_click(bool pressed);
// Wheel: scroll the list under (x, y), rotary widgets, else one arrow key per notch.
bool pointer_wheel(int32_t x, int32_t y, int32_t wheel_x, int32_t wheel_y);
// Small arrow cursor bound to a pointer indev. Returns the cursor object.
lv_obj_t* attach_pointer_cursor(lv_indev_t* indev);

} // namespace platform

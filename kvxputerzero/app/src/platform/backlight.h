#pragma once

#include <cstdint>

namespace platform {

bool read_brightness_percent(int32_t& percent);
// The backlight's max_brightness (number of steps above off), or 0 when unknown.
// 1 means an on/off backlight with no dimming (HackberryPi CM5 DPI panel).
int32_t brightness_max_level();
bool write_brightness_percent(int32_t percent);

// Brightness the user last chose. While the panel is dimmed or off, this is
// the level to restore, not the temporary backlight value.
bool user_brightness_percent(int32_t& percent);

// Any key or pointer press. Restores the backlight when it was dimmed or off,
// unless idle blanking is suspended (pocket lock, flashlight).
void note_user_activity();

// Pocket lock and the flashlight own the backlight. While suspended, idle
// blanking does not read or write brightness.
void set_idle_blank_suspended(bool suspended);

// `dim_seconds` 0 keeps the panel on. Otherwise the backlight drops after that
// many idle seconds, then turns off 5 seconds later.
void tick_idle_display(int dim_seconds);

// Put the backlight back if this process dimmed or blanked it.
void restore_idle_display();

} // namespace platform

#pragma once

// DuckyScript engine for BadUSB / Bad BLE: parses a Ducky payload into a flat
// list of actions that the kvxkeyboard HID session replays. Transport-agnostic
// (the same list drives the USB gadget or the BLE HID-over-GATT link), so the
// one runner covers both the ADV BadUSB and Bad BLE apps.

#include <cstdint>
#include <string>
#include <vector>

namespace tools::ducky {

struct Action {
    enum class Kind {
        String,       // type `text` literally
        StringLn,     // type `text`, then Enter
        Tap,          // press mods+usage once
        Delay,        // sleep `value` ms
        DefaultDelay, // set the inter-command delay to `value` ms
        StringDelay,  // set the per-character type delay to `value` ms
        Pause,        // WAIT_FOR_BUTTON_PRESS: wait for the operator
        Comment,      // REM / // — ignored when run
        Unknown,      // unrecognised line; `text` keeps it for the log
    };
    Kind kind{Kind::Comment};
    std::string text; // String / StringLn / Unknown payload
    uint8_t mods{0};  // Tap
    uint8_t usage{0}; // Tap
    int value{0};     // Delay / DefaultDelay / StringDelay (ms)
};

// Parse a DuckyScript payload into a flat action list. `REPEAT n` duplicates the
// previous action n times (DuckyScript semantics). A line that resolves to
// nothing recognisable becomes Kind::Unknown so the runner can report it.
std::vector<Action> parse(const std::string& text);

#ifndef NDEBUG
// Assert-based self-check (this app ships no unit-test harness); call once.
void self_check();
#endif

} // namespace tools::ducky

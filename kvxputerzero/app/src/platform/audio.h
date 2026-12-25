#pragma once

#include "device_traits.h"
#include "sandbox.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace platform {

// Ghost OS gives the app a Pulse socket and PipeWire holds the ES8389, so
// opening ALSA fails (device busy, no sound). Stock M5 Debian keeps aplay.
// Desktop-distro devices (HackberryPi CM5) always go through PipeWire.
inline bool playback_uses_pulse() { return kDevice.audio_via_pulse || is_ghostos(); }

// stdin raw mono S16_LE. `pulse` picks pacat vs aplay (tests pass it directly).
inline std::string raw_pcm_player(int sample_rate, bool pulse) {
    if (pulse) {
        return "pacat --playback --raw --format=s16le --rate=" + std::to_string(sample_rate) +
               " --channels=1 --latency-msec=30 2>/dev/null";
    }
    return "aplay -q -t raw -f S16_LE -r " + std::to_string(sample_rate) + " -c 1 2>/dev/null";
}
inline std::string raw_pcm_player(int sample_rate) {
    return raw_pcm_player(sample_rate, playback_uses_pulse());
}

inline std::string raw_pcm_file_cmd(int sample_rate, const std::string& path, bool background,
                                    bool pulse) {
    if (pulse) {
        std::string cmd = "pacat --playback --raw --format=s16le --rate=" +
                          std::to_string(sample_rate) + " --channels=1 --latency-msec=30 " + path;
        cmd += background ? " >/dev/null 2>&1 &" : " 2>&1";
        return cmd;
    }
    std::string cmd =
        "aplay -q -t raw -f S16_LE -r " + std::to_string(sample_rate) + " -c 1 " + path;
    cmd += background ? " >/dev/null 2>&1 &" : " 2>&1";
    return cmd;
}

inline std::string wav_play_cmd(const std::string& path, bool pulse) {
    if (pulse) return "paplay \"" + path + "\" 2>&1";
    return "aplay -q \"" + path + "\" 2>&1";
}

inline std::string pcm_capture_cmd(int sample_rate, int duration_s, const std::string& path,
                                   bool pulse) {
    if (pulse) {
        return "timeout -s INT " + std::to_string(duration_s) +
               "s parec --raw --format=s16le --rate=" + std::to_string(sample_rate) +
               " --channels=1 --latency-msec=30 2>&1 >" + path;
    }
    return "arecord -q -t raw -f S16_LE -r " + std::to_string(sample_rate) + " -c 1 -d " +
           std::to_string(duration_s) + " " + path + " 2>&1";
}

// Tone and capture helpers. Pulse on Ghost OS, ALSA aplay/arecord on stock M5 Debian.
bool play_tone(float freq_hz, int duration_ms, std::string& error);
bool play_dual_tone(float f1, float f2, int duration_ms, std::string& error);
bool beep(std::string& error);

// Play a pre-rendered mono S16_LE buffer without blocking the caller (the
// player is launched in the background). Returns false only if the buffer
// can't be staged; playback errors are not reported since the call returns
// immediately.
bool play_samples_async(const std::vector<int16_t>& samples, int sample_rate, std::string& error);

// Speaker mixer used by the orange Fn volume / mute keys. Matches the OS
// (PipeWire / Pulse). False when no mixer is installed (desktop simulator).
struct OutputLevel {
    int percent{0};
    bool muted{false};
};

bool adjust_output_volume(int delta_percent, OutputLevel& level);
bool toggle_output_mute(OutputLevel& level);
// Read current sink level without changing it. False when no mixer is available.
bool get_output_volume(OutputLevel& level);

// MPRIS transport for Fn play / previous / next. action is play-pause, next,
// or previous. False when nothing is playing or playerctl is absent.
bool media_transport(const char* action, std::string& error);

// Capture mono PCM 16-bit at sample_rate for duration_ms into samples.
bool capture_pcm(std::vector<int16_t>& samples, int sample_rate, int duration_ms, std::string& error,
                 bool* cancel = nullptr);

bool write_wav(const std::string& path, const std::vector<int16_t>& samples, int sample_rate,
               std::string& error);
bool play_wav(const std::string& path, std::string& error);

} // namespace platform

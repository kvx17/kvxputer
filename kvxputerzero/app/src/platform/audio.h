#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace platform {

// Tone and capture helpers. Prefer miniaudio when linked; otherwise clear error / ALSA aplay/arecord.
bool play_tone(float freq_hz, int duration_ms, std::string& error);
bool play_dual_tone(float f1, float f2, int duration_ms, std::string& error);
bool beep(std::string& error);

// Play a pre-rendered mono S16_LE buffer without blocking the caller (aplay is
// launched in the background). Returns false only if the buffer can't be staged;
// playback errors are not reported since the call returns immediately.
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

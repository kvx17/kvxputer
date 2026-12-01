#pragma once

#include <cstdint>
#include <string>
#include <vector>

// SAM (Software Automatic Mouth) text-to-speech.
//
// Ported from the Flipper Zero "flipperzero-text2sam" app
// (xMasterX/all-the-plugins), itself a port of https://github.com/s-macke/SAM .
// SAM is the classic 1982 speech synthesizer by Don't Ask Software and is in the
// public domain. The original Flipper port streamed 8-bit samples straight to the
// STM32 PWM speaker; here the engine renders into a PCM buffer instead so the voice
// plays through the normal kvxputerzero audio path.

namespace tools {

// Native SAM output rate (mono).
constexpr int kSamSampleRate = 22050;

// Voice knobs, matching SAM's defaults (the "Sam" voice).
struct SamVoice {
    uint8_t pitch{64};
    uint8_t speed{72};
    uint8_t mouth{128};
    uint8_t throat{128};
    bool sing{false};     // sustain pitch (singing mode)
    bool phonetic{false}; // text is already phonemes + stress markers
};

// A named SAM preset for the UI.
struct SamPreset {
    const char* name;
    SamVoice voice;
};

// The classic SAM voices. index 0 is the default "Sam".
const std::vector<SamPreset>& sam_presets();

// Render text to signed 16-bit mono PCM at kSamSampleRate.
// Underscores in text are treated as spaces (the Flipper convention, kept so saved
// phrases behave the same). Returns false and sets error when nothing was produced.
bool sam_render(const std::string& text, const SamVoice& voice, std::vector<int16_t>& out,
                std::string& error);

} // namespace tools

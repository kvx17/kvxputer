#pragma once

#include <string>
#include <vector>

// Bluetooth A2DP "Audio Bypass" sink control (kvxputer zero only).
//
// The device acts as a Bluetooth audio receiver: a phone connects and streams
// audio, BlueZ + PipeWire decode it, and it is routed to a local output (3.5mm
// jack or speaker). This module drives BlueZ (bluetoothctl / busctl) and the
// audio sink from the shell; it degrades to available()==false when that stack
// is not present (e.g. the desktop simulator), so the UI can show a clear state.
namespace platform::btsink {

struct NowPlaying {
    bool connected = false;
    std::string device;    // connected phone's name
    std::string addr;      // its BD_ADDR
    std::string codec;     // "SBC" / "AAC" / ... when known
    std::string status;    // "playing" / "paused" / "stopped" / ""
    std::string title;
    std::string artist;
    std::string album;
    int position_s = 0;
    int duration_s = 0;
};

struct PairedDevice {
    std::string name;
    std::string addr;
    bool connected = false;
    bool trusted = false;
};

struct Output {
    std::string id;     // sink name (pactl) used to select it
    std::string label;  // human description
    bool is_default = false;
};

// A pending pairing confirmation from the live agent (phone is pairing now).
struct PairRequest {
    bool pending = false;
    std::string device;   // phone name/addr, when known
    std::string passkey;  // 6-digit code to confirm, or "" for a plain yes/no
};

// True when the Bluetooth + audio tooling needed to run as a sink is present.
bool available();

// Power the adapter on, set the advertised alias, and register a pairing agent.
// Starts a persistent background bluetoothctl session (idempotent).
bool start(const std::string& alias, std::string& error);

// End the background session (quit the agent). Any active A2DP stream keeps
// playing, since BlueZ/PipeWire own it.
void stop();

// Make the adapter discoverable + pairable (pairing mode) or hide it.
void set_pairing_mode(bool on);
bool pairing_mode();

// Pairing confirmation from the live agent. pair_request() returns true while a
// phone is waiting to be confirmed; pair_respond() answers yes/no instantly.
bool pair_request(PairRequest& out);
void pair_respond(bool accept);

// Instant: returns the last status cached by the background session (no blocking
// shell calls on the caller's thread).
void poll(NowPlaying& out);

// Transport control of the phone's player: "play-pause", "next", "previous".
void transport(const char* action);

// Paired/known devices, for auto-reconnect and manage (connect/disconnect/forget).
std::vector<PairedDevice> paired();
void connect(const std::string& addr);
void disconnect(const std::string& addr);
void trust(const std::string& addr);
void forget(const std::string& addr);

// Audio outputs (PipeWire/Pulse sinks) and selecting one for playback.
std::vector<Output> outputs();
void set_output(const std::string& id);

// True when a root-owned `bluealsa-aplay` service is holding the A2DP PCM. On
// images where BlueALSA (not PipeWire) handles Bluetooth audio, that system
// service runs as root and cannot reach the user's PipeWire session, so it
// receives the stream but plays nothing — and its single-reader lock blocks the
// app from routing the audio itself. The UI stops it (with elevation) and the
// background worker then runs bluealsa-aplay in the app's own user session.
bool bluealsa_conflict();

}  // namespace platform::btsink

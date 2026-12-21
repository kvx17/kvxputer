#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace tools {

enum class AiFitTag {
    StockRam,   // ~90 MB or less — fits with stock gpu_mem
    PowerMode,  // needs gpu_mem=16
    Storage,    // runs from SD / leave-it-thinking
    Vision,     // ONNX detector
    Local,      // user-copied file, no catalog tag
};

struct AiModelEntry {
    std::string key;       // filename stem or catalog id
    std::string filename;  // on disk under models_dir()
    std::string label;     // short UI name
    std::string detail;    // size / fit caption
    std::string url;       // empty => not downloadable from catalog
    int size_mb{0};
    AiFitTag fit{AiFitTag::Local};
    bool installed{false};
    bool selected{false};
};

// Model weights live on the large user store (microSD / home): ~/kvxputer/models.
// They stay on disk until Chat/Code/Vision loads one into RAM.
std::string ai_models_dir();
std::string ai_data_dir(); // runtime state: ~/.local/share/kvxputerzero (slots, logs)
std::string ai_slots_dir();

std::string ai_active_model_key();
void ai_set_active_model_key(const std::string& key);
std::string ai_model_path(const std::string& key_or_filename);

const char* ai_fit_label(AiFitTag tag);
std::vector<AiModelEntry> ai_list_models(); // catalog + local .gguf/.onnx

bool ai_model_installed(const std::string& key);
bool ai_delete_model(const std::string& key, std::string& error);

// Free bytes on the filesystem that holds models_dir.
std::uint64_t ai_models_free_bytes();

// Download catalog model to models_dir. progress(done, total); cancel stops curl.
bool ai_download_model(const std::string& key, const std::function<bool()>& cancel,
                       const std::function<void(std::uint64_t done, std::uint64_t total)>& progress,
                       std::string& error);

// Power mode (gpu_mem) — reversible edits to /boot/firmware/config.txt.
bool ai_power_mode_active();
// Shell scripts for sudo_exec(/bin/sh, -c, …). Empty if already in the desired state.
std::string ai_power_mode_enable_script();
std::string ai_power_mode_disable_script();

bool ai_camera_flip();
void ai_set_camera_flip(bool flip);

// Device capability notes fed into Code chat.
std::string ai_device_skills_text();

} // namespace tools

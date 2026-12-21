#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace tools {

// ~/kvxputer-code (under $HOME).
std::string ai_code_root();

std::vector<std::string> ai_code_list_projects();
bool ai_code_create_project(const std::string& name, std::string& error);
bool ai_code_delete_project(const std::string& name, std::string& error);

std::string ai_code_active_project();
void ai_code_set_active_project(const std::string& name);

std::string ai_code_project_path(); // root + active, empty if none

// Files relative to project root (recursive, forward slashes).
std::vector<std::string> ai_code_list_files(const std::string& subdir = "");
bool ai_code_read_file(const std::string& rel, std::string& out, std::string& error);
bool ai_code_write_file(const std::string& rel, const std::string& body, std::string& error);
bool ai_code_delete_file(const std::string& rel, std::string& error);
bool ai_code_mkdir_parent(const std::string& rel, std::string& error);

// Resolve rel under project; false if escapes (..) or inactive project.
bool ai_code_resolve_path(const std::string& rel, std::string& absolute, std::string& error);

std::string ai_code_active_file_rel();
void ai_code_set_active_file_rel(const std::string& rel);

std::string ai_code_pending_run_rel();
void ai_code_set_pending_run_rel(const std::string& rel);

struct AiCodeRunLogEntry {
    std::string rel_path;
    int exit_code{0};
    std::string summary;
};

const std::vector<AiCodeRunLogEntry>& ai_code_run_log();

// Run script as the current user (never root). .py => python3, else /bin/sh.
bool ai_code_run_script(const std::string& rel, std::atomic<bool>& cancel,
                        const std::function<void(const std::string&)>& on_line, int& exit_code,
                        std::string& error);

std::string ai_vision_stills_dir();

} // namespace tools
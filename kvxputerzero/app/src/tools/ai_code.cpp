#include "ai_code.h"

#include "user_paths.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

namespace tools {
namespace {

namespace fs = std::filesystem;

constexpr const char* kProjectCfg = "ai_code_project.txt";
constexpr int kMaxRunLog = 40;

std::string& editor_rel_slot() {
    static std::string slot;
    return slot;
}

std::string& pending_run_slot() {
    static std::string slot;
    return slot;
}

std::vector<AiCodeRunLogEntry>& run_log() {
    static std::vector<AiCodeRunLogEntry> log;
    return log;
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string read_text(const fs::path& path) {
    std::ifstream in(path);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool write_text(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << text;
    return static_cast<bool>(out);
}

std::string normalize_rel(std::string rel) {
    rel = trim(std::move(rel));
    while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
    std::replace(rel.begin(), rel.end(), '\\', '/');
    return rel;
}

bool valid_project_name(const std::string& name) {
    if (name.empty() || name == "." || name == "..") return false;
    if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) return false;
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c))) continue;
        if (c == '-' || c == '_' || c == '.') continue;
        return false;
    }
    return true;
}

bool path_has_dotdot(const std::string& rel) {
    const std::string n = normalize_rel(rel);
    std::istringstream iss(n);
    std::string part;
    while (std::getline(iss, part, '/')) {
        if (part == "..") return true;
    }
    return false;
}

} // namespace

std::string ai_code_root() {
    if (const char* home = std::getenv("HOME"); home && *home) {
        const fs::path p = fs::path(home) / "kvxputer-code";
        std::error_code ec;
        fs::create_directories(p, ec);
        return p.string();
    }
    return (fs::current_path() / "kvxputer-code").string();
}

std::vector<std::string> ai_code_list_projects() {
    std::vector<std::string> out;
    std::error_code ec;
    const fs::path root(ai_code_root());
    if (!fs::is_directory(root, ec)) return out;
    for (const auto& ent : fs::directory_iterator(root, ec)) {
        if (ec) break;
        if (!ent.is_directory()) continue;
        const std::string name = ent.path().filename().string();
        if (!valid_project_name(name)) continue;
        out.push_back(name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool ai_code_create_project(const std::string& name, std::string& error) {
    if (!valid_project_name(name)) {
        error = "bad name";
        return false;
    }
    const fs::path dir = fs::path(ai_code_root()) / name;
    std::error_code ec;
    if (fs::exists(dir, ec)) {
        error = "exists";
        return false;
    }
    if (!fs::create_directory(dir, ec) || ec) {
        error = ec.message().empty() ? "mkdir failed" : ec.message();
        return false;
    }
    write_text(dir / "README.txt", "kvxputer code project\n");
    return true;
}

bool ai_code_delete_project(const std::string& name, std::string& error) {
    if (!valid_project_name(name)) {
        error = "bad name";
        return false;
    }
    const fs::path dir = fs::path(ai_code_root()) / name;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        error = "not found";
        return false;
    }
    fs::remove_all(dir, ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    if (ai_code_active_project() == name) ai_code_set_active_project("");
    return true;
}

std::string ai_code_active_project() { return trim(read_text(fs::path(config_dir()) / kProjectCfg)); }

void ai_code_set_active_project(const std::string& name) {
    write_text(fs::path(config_dir()) / kProjectCfg, name.empty() ? "" : name + "\n");
}

std::string ai_code_project_path() {
    const std::string name = ai_code_active_project();
    if (name.empty() || !valid_project_name(name)) return {};
    return (fs::path(ai_code_root()) / name).string();
}

bool ai_code_resolve_path(const std::string& rel, std::string& absolute, std::string& error) {
    const std::string base = ai_code_project_path();
    if (base.empty()) {
        error = "no project";
        return false;
    }
    if (path_has_dotdot(rel)) {
        error = "path escapes project";
        return false;
    }
    fs::path resolved = fs::path(base) / fs::path(normalize_rel(rel));
    resolved = resolved.lexically_normal();
    const fs::path root = fs::path(base).lexically_normal();
    for (const auto& part : resolved.lexically_relative(root)) {
        if (part == "..") {
            error = "outside project";
            return false;
        }
    }
    absolute = resolved.string();
    return true;
}

std::vector<std::string> ai_code_list_files(const std::string& subdir) {
    std::vector<std::string> out;
    std::string abs;
    std::string err;
    const std::string rel_dir = normalize_rel(subdir);
    if (!ai_code_resolve_path(rel_dir.empty() ? "." : rel_dir, abs, err)) return out;
    std::error_code ec;
    if (!fs::is_directory(abs, ec)) return out;
    const std::string base = ai_code_project_path();
    const fs::path base_path(base);
    for (auto it = fs::recursive_directory_iterator(abs, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
        if (it->is_regular_file()) {
            std::error_code ec2;
            const fs::path rel = fs::relative(it->path(), base_path, ec2);
            if (!ec2) out.push_back(rel.generic_string());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool ai_code_read_file(const std::string& rel, std::string& out, std::string& error) {
    std::string abs;
    if (!ai_code_resolve_path(rel, abs, error)) return false;
    std::ifstream in(abs, std::ios::binary);
    if (!in) {
        error = "open failed";
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

bool ai_code_write_file(const std::string& rel, const std::string& body, std::string& error) {
    std::string abs;
    if (!ai_code_resolve_path(rel, abs, error)) return false;
    std::error_code ec;
    fs::create_directories(fs::path(abs).parent_path(), ec);
    std::ofstream out(abs, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "write failed";
        return false;
    }
    out << body;
    return static_cast<bool>(out);
}

bool ai_code_delete_file(const std::string& rel, std::string& error) {
    std::string abs;
    if (!ai_code_resolve_path(rel, abs, error)) return false;
    std::error_code ec;
    if (!fs::remove(abs, ec) || ec) {
        error = ec.message().empty() ? "delete failed" : ec.message();
        return false;
    }
    return true;
}

bool ai_code_mkdir_parent(const std::string& rel, std::string& error) {
    std::string abs;
    if (!ai_code_resolve_path(rel, abs, error)) return false;
    std::error_code ec;
    fs::create_directories(fs::path(abs).parent_path(), ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    return true;
}

std::string ai_code_active_file_rel() { return editor_rel_slot(); }

void ai_code_set_active_file_rel(const std::string& rel) { editor_rel_slot() = normalize_rel(rel); }

std::string ai_code_pending_run_rel() { return pending_run_slot(); }

void ai_code_set_pending_run_rel(const std::string& rel) { pending_run_slot() = normalize_rel(rel); }

const std::vector<AiCodeRunLogEntry>& ai_code_run_log() { return run_log(); }

bool ai_code_run_script(const std::string& rel, std::atomic<bool>& cancel,
                        const std::function<void(const std::string&)>& on_line, int& exit_code,
                        std::string& error) {
    exit_code = -1;
    if (::geteuid() == 0) {
        error = "refusing to run as root";
        return false;
    }
    std::string abs;
    if (!ai_code_resolve_path(rel, abs, error)) return false;
    std::error_code ec;
    if (!fs::is_regular_file(abs, ec)) {
        error = "not a file";
        return false;
    }

    std::string cmd;
    const std::string lower = fs::path(abs).extension().string();
    if (lower == ".py") {
        cmd = "python3 " + abs;
    } else {
        cmd = "/bin/sh " + abs;
    }

    FILE* fp = ::popen((cmd + " 2>&1").c_str(), "r");
    if (!fp) {
        error = "popen failed";
        return false;
    }
  char buf[512];
    std::string summary;
    while (fgets(buf, sizeof(buf), fp)) {
        if (cancel.load()) {
            pclose(fp);
            error = "cancelled";
            return false;
        }
        std::string line(buf);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        if (on_line) on_line(line);
        if (summary.empty() && !line.empty()) summary = line;
    }
    const int st = pclose(fp);
    exit_code = (st >= 0) ? WEXITSTATUS(st) : -1;

    AiCodeRunLogEntry e;
    e.rel_path = normalize_rel(rel);
    e.exit_code = exit_code;
    if (summary.empty()) summary = "exit " + std::to_string(exit_code);
    e.summary = summary;
    auto& log = run_log();
    log.push_back(std::move(e));
    if (static_cast<int>(log.size()) > kMaxRunLog) log.erase(log.begin());

    return exit_code == 0;
}

std::string ai_vision_stills_dir() {
    const fs::path dir = fs::path(data_root()) / "ai-vision";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir.string();
}

} // namespace tools
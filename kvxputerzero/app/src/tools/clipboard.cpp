#include "clipboard.h"

#include <unistd.h>
#include <sys/wait.h>
#include <utility>
#include <vector>

namespace tools {
namespace {
std::string g_clip;

bool pipe_to(const char* bin, const std::vector<const char*>& argv, const std::string& text) {
    if (!bin || ::access(bin, X_OK) != 0) return false;
    int fds[2]{-1, -1};
    if (::pipe(fds) != 0) return false;
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        return false;
    }
    if (pid == 0) {
        ::close(fds[1]);
        if (::dup2(fds[0], STDIN_FILENO) < 0) _exit(127);
        ::close(fds[0]);
        std::vector<char*> args;
        args.reserve(argv.size() + 1);
        for (const char* a : argv) args.push_back(const_cast<char*>(a));
        args.push_back(nullptr);
        ::execv(bin, args.data());
        _exit(127);
    }
    ::close(fds[0]);
    const char* p = text.data();
    size_t left = text.size();
    while (left > 0) {
        const ssize_t n = ::write(fds[1], p, left);
        if (n < 0) {
            ::close(fds[1]);
            int st = 0;
            ::waitpid(pid, &st, 0);
            return false;
        }
        p += static_cast<size_t>(n);
        left -= static_cast<size_t>(n);
    }
    ::close(fds[1]);
    int st = 0;
    if (::waitpid(pid, &st, 0) < 0) return false;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

} // namespace

const std::string& clipboard_get() { return g_clip; }
void clipboard_set(std::string value) { g_clip = std::move(value); }
bool clipboard_has() { return !g_clip.empty(); }

bool clipboard_set_system(std::string value) {
    clipboard_set(value);
    const std::string& text = g_clip;
    if (pipe_to("/usr/bin/wl-copy", {"wl-copy"}, text)) return true;
    if (pipe_to("/bin/wl-copy", {"wl-copy"}, text)) return true;
    if (pipe_to("/usr/bin/xclip", {"xclip", "-selection", "clipboard"}, text)) return true;
    if (pipe_to("/usr/bin/xsel", {"xsel", "--clipboard", "--input"}, text)) return true;
    return false;
}

} // namespace tools

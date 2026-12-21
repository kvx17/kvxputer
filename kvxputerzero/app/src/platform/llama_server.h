#pragma once

#include <functional>
#include <string>
#include <vector>

namespace platform {

struct LlamaChatMessage {
    std::string role; // "system" | "user" | "assistant"
    std::string content;
};

// Locate bundled or PATH llama-server. Empty if missing (desktop without engine).
std::string find_llama_server();

bool llama_server_running();
std::string llama_server_loaded_key();

// Start (or restart) llama-server with the GGUF for key. Blocks until /health or timeout.
// If cancel() returns true, aborts promptly so screen teardown can join without hanging Exit.
bool llama_server_ensure(const std::string& model_key, std::string& error, int timeout_sec = 90,
                         const std::function<bool()>& cancel = {});

// Stop the managed llama-server child (SIGTERM then SIGKILL).
void llama_server_stop();

// App quit: mark shutdown, kill llama-server and any orphan on our port.
// Unblocks in-flight ensure/chat so AI screen destructors can join quickly.
void llama_server_shutdown();

// Stream OpenAI-style chat completions from the local server.
// on_delta is called with each text piece; cancel/shutdown wake recv within ~1s.
bool llama_server_chat(const std::vector<LlamaChatMessage>& messages,
                       const std::function<bool()>& cancel,
                       const std::function<void(const std::string&)>& on_delta, std::string& error,
                       int max_tokens = 300, float temperature = 0.8f);

int llama_server_port();

} // namespace platform

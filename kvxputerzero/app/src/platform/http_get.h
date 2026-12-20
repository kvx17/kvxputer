#pragma once

#include <string>

namespace platform {

struct HttpResult {
    int status{-1};
    std::string headers;
    std::string body; // capped
    std::string error;
};

HttpResult http_request(const std::string& method, const std::string& url, const std::string& body = {},
                        int timeout_sec = 8, size_t body_cap = 4096);

// HTTPS-capable GET by shelling out to curl (the built-in http_request is plaintext only).
// Captures the response body (up to cap); returns false with error set on any failure.
bool curl_fetch(const std::string& url, std::string& out, std::string& error, int timeout_sec = 30,
                size_t cap = 64u * 1024 * 1024);

} // namespace platform

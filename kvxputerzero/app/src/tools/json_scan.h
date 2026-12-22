#pragma once

// Shared jsmn navigation helpers (flat token array, no parent links).
// Include jsmn.h before this header (with JSMN_STATIC if desired).

#include <cstdlib>
#include <cstring>
#include <string>

namespace tools {
namespace json {

inline bool tok_eq(const char* js, const jsmntok_t& t, const char* s) {
    const int len = t.end - t.start;
    return t.type == JSMN_STRING && static_cast<int>(std::strlen(s)) == len &&
           std::strncmp(js + t.start, s, static_cast<size_t>(len)) == 0;
}

// Index one past the subtree rooted at token i.
inline int tok_end(const jsmntok_t* t, int i) {
    if (t[i].type == JSMN_OBJECT) {
        int j = i + 1;
        for (int m = 0; m < t[i].size; ++m) {
            j = tok_end(t, j); // key
            j = tok_end(t, j); // value
        }
        return j;
    }
    if (t[i].type == JSMN_ARRAY) {
        int j = i + 1;
        for (int m = 0; m < t[i].size; ++m) j = tok_end(t, j);
        return j;
    }
    return i + 1;
}

// Value token index for `key` inside object token obj_i, or -1.
inline int obj_get(const char* js, const jsmntok_t* t, int obj_i, const char* key) {
    if (obj_i < 0 || t[obj_i].type != JSMN_OBJECT) return -1;
    int j = obj_i + 1;
    for (int m = 0; m < t[obj_i].size; ++m) {
        const int k = j;
        const int v = tok_end(t, k);
        if (tok_eq(js, t[k], key)) return v;
        j = tok_end(t, v);
    }
    return -1;
}

inline std::string tok_str(const char* js, const jsmntok_t* t, int i) {
    if (i < 0 || t[i].type != JSMN_STRING) return {};
    return std::string(js + t[i].start, static_cast<size_t>(t[i].end - t[i].start));
}

inline double tok_num(const char* js, const jsmntok_t* t, int i) {
    if (i < 0 || t[i].type != JSMN_PRIMITIVE) return 0.0;
    const char c = js[t[i].start];
    if (c == 'n' || c == 't' || c == 'f') return 0.0;
    return std::strtod(js + t[i].start, nullptr);
}

inline std::string escape(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (unsigned char c : in) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c == '\n') {
            out += "\\n";
        } else if (c >= 0x20) {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

} // namespace json
} // namespace tools

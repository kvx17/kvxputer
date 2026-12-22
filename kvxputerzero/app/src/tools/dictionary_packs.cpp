#include "dictionary_packs.h"

#include "codec_lib.h"
#include "dictionary_lang_prefs.h"
#include "user_paths.h"

#define JSMN_STATIC
#include "third_party/jsmn/jsmn.h"
#include "json_scan.h"

#include <zlib.h>

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace tools::dictionary_packs {
namespace {

constexpr const char* kUserAgent =
    "Mozilla/5.0 (X11; Linux x86_64) kvxputerzero-dictionary/1.0";
constexpr size_t kBodyCap = 512 * 1024;
constexpr int kMaxTokens = 65536;
namespace fs = std::filesystem;

bool have_cmd(const char* name) {
    const std::string cmd = std::string("command -v ") + name + " >/dev/null 2>&1";
    return std::system(cmd.c_str()) == 0;
}

bool curl_get(const std::string& url, std::string& body, std::string& error, int timeout_sec = 30) {
    body.clear();
    if (!have_cmd("curl")) {
        error = "no curl";
        return false;
    }
    int pipefd[2];
    if (::pipe(pipefd) != 0) {
        error = "no network";
        return false;
    }
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        error = "no network";
        return false;
    }
    if (pid == 0) {
        ::close(pipefd[0]);
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::close(pipefd[1]);
        ::dup2(STDOUT_FILENO, STDERR_FILENO);
        char tbuf[16];
        std::snprintf(tbuf, sizeof(tbuf), "%d", timeout_sec);
        const char* argv[] = {"curl",
                              "-fsSL",
                              "--max-time",
                              tbuf,
                              "-A",
                              kUserAgent,
                              "--compressed",
                              url.c_str(),
                              nullptr};
        ::execvp("curl", const_cast<char* const*>(argv));
        _exit(127);
    }
    ::close(pipefd[1]);
    char buf[4096];
    while (true) {
        const ssize_t n = ::read(pipefd[0], buf, sizeof(buf));
        if (n <= 0) break;
        if (body.size() + static_cast<size_t>(n) > kBodyCap) {
            body.append(buf, static_cast<size_t>(kBodyCap - body.size()));
            break;
        }
        body.append(buf, static_cast<size_t>(n));
    }
    ::close(pipefd[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        error = "no network";
        body.clear();
        return false;
    }
    return true;
}

std::string read_file(const std::string& path) {
    std::ifstream in(path);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool write_file(const std::string& path, const std::string& data) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << data;
    return static_cast<bool>(out);
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r')) ++i;
    return s.substr(i);
}

std::string cstr_field(const uint8_t* p, size_t n) {
    size_t i = 0;
    while (i < n && p[i]) ++i;
    return std::string(reinterpret_cast<const char*>(p), i);
}

bool parse_index_json(const std::string& body, std::vector<PackInfo>& out, std::string& error) {
    out.clear();
    jsmn_parser parser;
    std::vector<jsmntok_t> tok(static_cast<size_t>(kMaxTokens));
    jsmn_init(&parser);
    const int n = jsmn_parse(&parser, body.c_str(), body.size(), tok.data(), kMaxTokens);
    if (n < 1 || tok[0].type != JSMN_OBJECT) {
        error = "bad header";
        return false;
    }
    const int packs_i = tools::json::obj_get(body.c_str(), tok.data(), 0, "packs");
    if (packs_i < 0 || tok[static_cast<size_t>(packs_i)].type != JSMN_ARRAY) {
        error = "bad header";
        return false;
    }
    int j = packs_i + 1;
    for (int m = 0; m < tok[static_cast<size_t>(packs_i)].size; ++m) {
        if (tok[static_cast<size_t>(j)].type != JSMN_OBJECT) {
            j = tools::json::tok_end(tok.data(), j);
            continue;
        }
        const int obj = j;
        auto get = [&](const char* key) {
            return tools::json::obj_get(body.c_str(), tok.data(), obj, key);
        };
        PackInfo p;
        p.code = tools::json::tok_str(body.c_str(), tok.data(), get("code"));
        p.name_en = tools::json::tok_str(body.c_str(), tok.data(), get("name_en"));
        p.name_native = tools::json::tok_str(body.c_str(), tok.data(), get("name_native"));
        p.translation_lang = tools::json::tok_str(body.c_str(), tok.data(), get("translation_lang"));
        p.tier = tools::json::tok_str(body.c_str(), tok.data(), get("tier"));
        p.version = static_cast<uint32_t>(tools::json::tok_num(body.c_str(), tok.data(), get("version")));
        p.bytes_gz = static_cast<uint64_t>(tools::json::tok_num(body.c_str(), tok.data(), get("bytes_gz")));
        p.words = static_cast<uint32_t>(tools::json::tok_num(body.c_str(), tok.data(), get("words")));
        p.url = tools::json::tok_str(body.c_str(), tok.data(), get("url"));
        p.sha256 = tools::json::tok_str(body.c_str(), tok.data(), get("sha256"));
        p.licence = tools::json::tok_str(body.c_str(), tok.data(), get("licence"));
        p.attribution = tools::json::tok_str(body.c_str(), tok.data(), get("attribution"));
        p.dict_schema = static_cast<int>(tools::json::tok_num(body.c_str(), tok.data(), get("dict_schema")));
        p.min_app = static_cast<int>(tools::json::tok_num(body.c_str(), tok.data(), get("min_app")));
        if (!p.code.empty() && !p.tier.empty() && !p.url.empty()) out.push_back(std::move(p));
        j = tools::json::tok_end(tok.data(), obj);
    }
    return true;
}

bool gunzip_file(const std::string& gz_path, const std::string& out_path, std::string& error) {
    std::ifstream in(gz_path, std::ios::binary);
    if (!in) {
        error = "bad header";
        return false;
    }
    std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "not enough space";
        return false;
    }
    z_stream strm{};
    if (inflateInit2(&strm, 16 + MAX_WBITS) != Z_OK) {
        error = "bad header";
        return false;
    }
    std::vector<unsigned char> inbuf(64 * 1024);
    std::vector<unsigned char> outbuf(64 * 1024);
    int ret = Z_OK;
    do {
        in.read(reinterpret_cast<char*>(inbuf.data()), static_cast<std::streamsize>(inbuf.size()));
        const auto got = static_cast<size_t>(in.gcount());
        if (got == 0 && in.eof()) break;
        strm.avail_in = static_cast<uInt>(got);
        strm.next_in = inbuf.data();
        do {
            strm.avail_out = static_cast<uInt>(outbuf.size());
            strm.next_out = outbuf.data();
            ret = inflate(&strm, Z_NO_FLUSH);
            if (ret == Z_STREAM_ERROR || ret == Z_DATA_ERROR || ret == Z_MEM_ERROR) {
                inflateEnd(&strm);
                error = "bad header";
                fs::remove(out_path);
                return false;
            }
            const size_t have = outbuf.size() - strm.avail_out;
            out.write(reinterpret_cast<char*>(outbuf.data()), static_cast<std::streamsize>(have));
            if (!out) {
                inflateEnd(&strm);
                error = "not enough space";
                fs::remove(out_path);
                return false;
            }
        } while (strm.avail_out == 0);
    } while (ret != Z_STREAM_END);
    inflateEnd(&strm);
    if (ret != Z_STREAM_END) {
        error = "bad header";
        fs::remove(out_path);
        return false;
    }
    return true;
}

std::string file_sha256_hex(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string data = ss.str();
    return tools::codec::sha256_hex(reinterpret_cast<const uint8_t*>(data.data()), data.size());
}

bool finish_install(const PackInfo& pack, DownloadState& state) {
    const std::string partial = pack_partial_path(pack.id());
    const std::string tmp = pack_tmp_path(pack.id());
    const std::string dest = pack_path(pack.id());

    const std::string digest = file_sha256_hex(partial);
    if (digest.empty() || digest != pack.sha256) {
        state.error = "bad hash";
        state.ok = false;
        fs::remove(tmp);
        return false;
    }
    std::string err;
    if (!gunzip_file(partial, tmp, err)) {
        state.error = err.empty() ? "bad header" : err;
        state.ok = false;
        fs::remove(tmp);
        return false;
    }
    const HeaderPeek peek = peek_header(tmp);
    if (!peek.ok) {
        state.error = "bad header";
        state.ok = false;
        fs::remove(tmp);
        return false;
    }
    fs::create_directories(packs_dir());
    std::error_code ec;
    fs::rename(tmp, dest, ec);
    if (ec) {
        // Cross-device fallback.
        fs::copy_file(tmp, dest, fs::copy_options::overwrite_existing, ec);
        fs::remove(tmp);
        if (ec) {
            state.error = "not enough space";
            state.ok = false;
            return false;
        }
    }
    fs::remove(partial);
    tools::dictionary_lang_prefs::ensure_pack(pack.id());
    state.ok = true;
    state.error.clear();
    return true;
}

} // namespace

std::string dict_dir() { return tools::data_dir("dictionary"); }

std::string packs_dir() { return dict_dir() + "/packs"; }

std::string index_url_path() { return dict_dir() + "/index_url"; }

std::string index_cache_path() { return dict_dir() + "/index.json"; }

std::string active_path() { return dict_dir() + "/active"; }

std::string pack_path(const std::string& id) { return packs_dir() + "/" + id + ".dct2"; }

std::string pack_partial_path(const std::string& id) {
    return packs_dir() + "/" + id + ".dct2.gz.partial";
}

std::string pack_tmp_path(const std::string& id) { return packs_dir() + "/" + id + ".dct2.tmp"; }

std::string load_index_url() {
    const std::string path = index_url_path();
    std::string url = trim(read_file(path));
    // Prefer the published Pages index; migrate empty or non-kvxputer-dicts URLs.
    if (url.empty() || url.find("kvxputer-dicts") == std::string::npos) {
        write_file(path, std::string(kDefaultIndexUrl) + "\n");
        return kDefaultIndexUrl;
    }
    return url;
}

void save_index_url(const std::string& url) {
    write_file(index_url_path(), trim(url) + "\n");
}

std::string load_active_id() { return trim(read_file(active_path())); }

void set_active_id(const std::string& id) { write_file(active_path(), trim(id) + "\n"); }

void clear_active() { write_file(active_path(), "\n"); }

bool pack_installed(const std::string& id) {
    return fs::is_regular_file(pack_path(id));
}

HeaderPeek peek_header(const std::string& path) {
    HeaderPeek h;
    std::ifstream in(path, std::ios::binary);
    if (!in) return h;
    std::vector<uint8_t> buf(512);
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    const auto n = static_cast<size_t>(in.gcount());
    if (n < 117) return h;
    if (std::memcmp(buf.data(), "DCT2", 4) != 0) return h;
    uint16_t schema = 0, header_bytes = 0;
    std::memcpy(&schema, buf.data() + 4, 2);
    std::memcpy(&header_bytes, buf.data() + 6, 2);
    if (schema != 1) return h;
    if (header_bytes > 64 * 1024) return h;
    if (n < header_bytes) {
        buf.resize(header_bytes);
        in.clear();
        in.seekg(0);
        in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(header_bytes));
        if (static_cast<size_t>(in.gcount()) < header_bytes) return h;
    }
    std::memcpy(&h.pack_version, buf.data() + 8, 4);
    std::memcpy(&h.word_count, buf.data() + 12, 4);
    h.tier = buf[16];
    h.lang = cstr_field(buf.data() + 21, 8);
    h.translation_lang = cstr_field(buf.data() + 29, 8);
    h.name_en = cstr_field(buf.data() + 37, 32);
    h.name_native = cstr_field(buf.data() + 69, 32);
    size_t off = 117;
    if (off >= header_bytes) return h;
    const uint8_t src_count = buf[off++];
    for (uint8_t i = 0; i < src_count; ++i) {
        if (off + 3 > header_bytes) return h;
        ++off; // kind
        uint16_t slen = 0;
        std::memcpy(&slen, buf.data() + off, 2);
        off += 2;
        if (off + slen > header_bytes) return h;
        off += slen;
    }
    if (off + 2 > header_bytes) return h;
    uint16_t alen = 0;
    std::memcpy(&alen, buf.data() + off, 2);
    off += 2;
    if (off + alen > header_bytes) return h;
    h.attribution.assign(reinterpret_cast<const char*>(buf.data() + off), alen);
    h.ok = true;
    return h;
}

std::string strip_file_url(const std::string& url) {
    if (url.rfind("file://", 0) == 0) return url.substr(7);
    return {};
}

bool fetch_index(std::vector<PackInfo>& out, std::string& error) {
    auto try_url = [&](const std::string& url) -> bool {
        std::string body;
        std::string err;
        const std::string local = strip_file_url(url);
        if (!local.empty()) {
            body = read_file(local);
            if (body.empty()) {
                err = "no network";
                error = err;
                return false;
            }
        } else if (!curl_get(url, body, err)) {
            error = err;
            return false;
        }
        if (!parse_index_json(body, out, err)) {
            error = err;
            return false;
        }
        write_file(index_cache_path(), body);
        error.clear();
        return true;
    };

    const std::string primary = load_index_url();
    if (try_url(primary)) return true;
    // Pages can 403 behind some networks; try the Release asset mirror.
    if (primary != kFallbackIndexUrl && try_url(kFallbackIndexUrl)) {
        // Keep the preferred Pages URL on disk; cache already updated.
        return true;
    }
    if (primary != kDefaultIndexUrl && try_url(kDefaultIndexUrl)) return true;
    return false;
}

bool load_cached_index(std::vector<PackInfo>& out) {
    std::string error;
    const std::string body = read_file(index_cache_path());
    if (body.empty()) return false;
    return parse_index_json(body, out, error);
}

bool find_cached_pack(const std::string& id, PackInfo& out) {
    std::vector<PackInfo> index;
    if (!load_cached_index(index)) return false;
    for (const auto& p : index) {
        if (p.id() == id) {
            out = p;
            return true;
        }
    }
    return false;
}

std::vector<InstalledPack> list_installed() {
    std::vector<InstalledPack> out;
    std::vector<PackInfo> index;
    load_cached_index(index);
    std::error_code ec;
    if (!fs::is_directory(packs_dir(), ec)) return out;
    for (const auto& ent : fs::directory_iterator(packs_dir(), ec)) {
        if (!ent.is_regular_file()) continue;
        const auto name = ent.path().filename().string();
        if (name.size() < 6 || name.substr(name.size() - 5) != ".dct2") continue;
        if (name.find(".tmp") != std::string::npos) continue;
        const std::string id = name.substr(0, name.size() - 5);
        const HeaderPeek peek = peek_header(ent.path().string());
        if (!peek.ok) continue;
        InstalledPack ip;
        ip.id = id;
        ip.code = peek.lang;
        ip.tier = (peek.tier == 2) ? "full" : "lite";
        ip.name_en = peek.name_en;
        ip.name_native = peek.name_native;
        ip.translation_lang = peek.translation_lang;
        ip.version = peek.pack_version;
        ip.bytes = static_cast<uint64_t>(ent.file_size());
        ip.words = peek.word_count;
        ip.attribution = peek.attribution;
        for (const auto& row : index) {
            if (row.id() == id && row.version > ip.version) {
                ip.update_available = true;
                break;
            }
        }
        out.push_back(std::move(ip));
    }
    std::sort(out.begin(), out.end(),
              [](const InstalledPack& a, const InstalledPack& b) { return a.id < b.id; });
    return out;
}

bool start_download(const PackInfo& pack, DownloadState& state, std::string& error) {
    cancel_download(state);
    state = {};
    state.id = pack.id();
    fs::create_directories(packs_dir());
    std::error_code ec;
    const auto space = fs::space(packs_dir(), ec);
    const uint64_t need = pack.bytes_gz + (16ull * 1024ull * 1024ull);
    if (!ec && space.available < need) {
        error = "not enough space";
        state.error = error;
        return false;
    }

    const std::string partial = pack_partial_path(pack.id());
    state.bytes_total = pack.bytes_gz;
    if (fs::is_regular_file(partial, ec)) {
        state.bytes_have = static_cast<uint64_t>(fs::file_size(partial, ec));
    }

    // Local file:// URLs (offline / pre-Pages testing): copy then finish install.
    const std::string local = strip_file_url(pack.url);
    if (!local.empty()) {
        if (!fs::is_regular_file(local, ec)) {
            error = "no network";
            state.error = error;
            return false;
        }
        fs::copy_file(local, partial, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            error = "not enough space";
            state.error = error;
            return false;
        }
        state.running = false;
        state.done = true;
        state.pid = -1;
        state.bytes_have = static_cast<uint64_t>(fs::file_size(partial, ec));
        finish_install(pack, state);
        return state.ok;
    }

    if (!have_cmd("curl")) {
        error = "no curl";
        state.error = error;
        return false;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        error = "no network";
        state.error = error;
        return false;
    }
    if (pid == 0) {
        // curl -C - -o partial -L -A ua url
        const char* argv[] = {"curl",
                              "-fL",
                              "-C",
                              "-",
                              "-o",
                              partial.c_str(),
                              "-A",
                              kUserAgent,
                              "--max-time",
                              "600",
                              pack.url.c_str(),
                              nullptr};
        ::execvp("curl", const_cast<char* const*>(argv));
        _exit(127);
    }
    state.pid = pid;
    state.running = true;
    state.done = false;
    return true;
}

void poll_download(DownloadState& state) {
    if (!state.running || state.pid < 0) return;
    std::error_code ec;
    const std::string partial = pack_partial_path(state.id);
    if (fs::is_regular_file(partial, ec)) {
        state.bytes_have = static_cast<uint64_t>(fs::file_size(partial, ec));
    }
    int status = 0;
    const pid_t r = ::waitpid(state.pid, &status, WNOHANG);
    if (r == 0) return; // still running
    state.running = false;
    state.pid = -1;
    state.done = true;
    if (r < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        state.ok = false;
        if (state.error.empty()) state.error = "no network";
        return;
    }
    // Need pack info for sha — re-read from cached index.
    std::vector<PackInfo> index;
    load_cached_index(index);
    PackInfo pack;
    bool found = false;
    for (const auto& p : index) {
        if (p.id() == state.id) {
            pack = p;
            found = true;
            break;
        }
    }
    if (!found) {
        state.ok = false;
        state.error = "bad header";
        return;
    }
    finish_install(pack, state);
}

void cancel_download(DownloadState& state) {
    if (state.pid > 0) {
        ::kill(state.pid, SIGTERM);
        int status = 0;
        ::waitpid(state.pid, &status, 0);
    }
    state.running = false;
    state.pid = -1;
    // Leave partial for resume.
}

bool delete_pack(const std::string& id) {
    std::error_code ec;
    fs::remove(pack_path(id), ec);
    fs::remove(pack_partial_path(id), ec);
    fs::remove(pack_tmp_path(id), ec);
    if (load_active_id() == id) clear_active();
    return true;
}

bool set_active_pack(const std::string& id) {
    if (!pack_installed(id)) return false;
    set_active_id(id);
    return true;
}

} // namespace tools::dictionary_packs

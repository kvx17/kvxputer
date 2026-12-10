#include "vault_lib.h"

#include "user_paths.h"

#include "monocypher.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace tools::vault {
namespace {

namespace fs = std::filesystem;

constexpr char kMagic[8] = {'K', 'V', 'X', 'V', 'A', 'U', 'L', 'T'};
constexpr uint32_t kVersion = 1;
constexpr uint32_t kSaltLen = 16;
constexpr uint32_t kNonceLen = 24;
constexpr uint32_t kMacLen = 16;
constexpr uint32_t kKeyLen = 32;
constexpr uint32_t kMaxBlocks = 64; // 64 KiB work area
constexpr uint32_t kMaxPasses = 8;
constexpr uint32_t kDefaultBlocks = 64;
constexpr uint32_t kDefaultPasses = 3;

constexpr size_t kHeaderSize = 8 + 4 + 4 + 4 + kSaltLen + kNonceLen + kMacLen;

void put_u32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

uint32_t get_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

struct Session {
    bool unlocked = false;
    bool notes_mode = false;
    bool import_done = false;
    uint8_t key[kKeyLen]{};
    uint32_t nb_blocks = kDefaultBlocks;
    uint32_t nb_passes = kDefaultPasses;
    uint8_t salt[kSaltLen]{};
    std::vector<Note> notes;
    std::vector<std::string> passwords;
    std::vector<tools::totp::Account> totp;
};

Session g;

void wipe_session_secrets() {
    crypto_wipe(g.key, sizeof(g.key));
    g.unlocked = false;
    g.notes_mode = false;
    g.import_done = false;
    g.notes.clear();
    g.passwords.clear();
    g.totp.clear();
    std::memset(g.salt, 0, sizeof(g.salt));
    g.nb_blocks = kDefaultBlocks;
    g.nb_passes = kDefaultPasses;
}

std::string escape_field(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out.push_back(c);
    }
    return out;
}

std::string unescape_field(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char n = s[++i];
            if (n == 'n') out.push_back('\n');
            else if (n == 'r') out.push_back('\r');
            else if (n == 't') out.push_back('\t');
            else if (n == '\\') out.push_back('\\');
            else {
                out.push_back('\\');
                out.push_back(n);
            }
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string note_title_from_body(const std::string& content) {
    const auto nl = content.find('\n');
    std::string t = (nl == std::string::npos) ? content : content.substr(0, nl);
    while (!t.empty() && (t.back() == ' ' || t.back() == '\r')) t.pop_back();
    size_t i = 0;
    while (i < t.size() && (t[i] == ' ' || t[i] == '\t')) ++i;
    t = t.substr(i);
    if (t.empty()) t = "(untitled)";
    if (t.size() > 40) t = t.substr(0, 40);
    return t;
}

std::string new_note_id() {
    static uint32_t seq = 0;
    ++seq;
    char buf[40];
    std::snprintf(buf, sizeof(buf), "v%u-%u", static_cast<unsigned>(::getpid()), seq);
    return buf;
}

std::string serialize() {
    std::ostringstream ss;
    ss << "V1\n";
    ss << "I" << (g.import_done ? '1' : '0') << '\n';
    ss << "N\n";
    for (const auto& n : g.notes) {
        ss << escape_field(n.id) << '\t' << escape_field(n.title) << '\t' << escape_field(n.body) << '\n';
    }
    ss << "P\n";
    for (const auto& p : g.passwords) ss << escape_field(p) << '\n';
    ss << "T\n";
    for (const auto& a : g.totp) {
        ss << escape_field(a.name) << '\t' << escape_field(a.secret_b32) << '\n';
    }
    ss << "E\n";
    return ss.str();
}

bool parse(const std::string& raw, std::string& error) {
    g.notes.clear();
    g.passwords.clear();
    g.totp.clear();
    g.import_done = false;
    std::istringstream in(raw);
    std::string line;
    if (!std::getline(in, line) || line != "V1") {
        error = "bad vault payload";
        return false;
    }
    enum class Sec { None, Notes, Pass, Totp } sec = Sec::None;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "N") {
            sec = Sec::Notes;
            continue;
        }
        if (line == "P") {
            sec = Sec::Pass;
            continue;
        }
        if (line == "T") {
            sec = Sec::Totp;
            continue;
        }
        if (line == "E") break;
        if (line.size() == 2 && line[0] == 'I' && (line[1] == '0' || line[1] == '1')) {
            g.import_done = (line[1] == '1');
            continue;
        }
        if (sec == Sec::Notes) {
            const auto t1 = line.find('\t');
            const auto t2 = t1 == std::string::npos ? std::string::npos : line.find('\t', t1 + 1);
            if (t1 == std::string::npos || t2 == std::string::npos) continue;
            Note n;
            n.id = unescape_field(line.substr(0, t1));
            n.title = unescape_field(line.substr(t1 + 1, t2 - t1 - 1));
            n.body = unescape_field(line.substr(t2 + 1));
            if (!n.id.empty()) g.notes.push_back(std::move(n));
        } else if (sec == Sec::Pass) {
            const std::string p = unescape_field(line);
            if (!p.empty()) g.passwords.push_back(p);
        } else if (sec == Sec::Totp) {
            const auto t1 = line.find('\t');
            if (t1 == std::string::npos) continue;
            tools::totp::Account a;
            a.name = unescape_field(line.substr(0, t1));
            a.secret_b32 = unescape_field(line.substr(t1 + 1));
            if (!a.name.empty() && !a.secret_b32.empty()) g.totp.push_back(std::move(a));
        }
    }
    return true;
}

bool derive_key(const std::string& passphrase, const uint8_t salt[kSaltLen], uint32_t nb_blocks,
                uint32_t nb_passes, uint8_t key_out[kKeyLen], std::string& error) {
    if (nb_blocks < 8 || nb_blocks > kMaxBlocks || nb_passes < 1 || nb_passes > kMaxPasses) {
        error = "bad vault KDF params";
        return false;
    }
    std::vector<uint8_t> work(static_cast<size_t>(nb_blocks) * 1024u);
    crypto_argon2_config cfg{};
    cfg.algorithm = CRYPTO_ARGON2_I;
    cfg.nb_blocks = nb_blocks;
    cfg.nb_passes = nb_passes;
    cfg.nb_lanes = 1;
    crypto_argon2_inputs inputs{};
    inputs.pass = reinterpret_cast<const uint8_t*>(passphrase.data());
    inputs.pass_size = static_cast<uint32_t>(passphrase.size());
    inputs.salt = salt;
    inputs.salt_size = kSaltLen;
    crypto_argon2(key_out, kKeyLen, work.data(), cfg, inputs, crypto_argon2_no_extras);
    crypto_wipe(work.data(), work.size());
    return true;
}

void fill_random(uint8_t* out, size_t n) {
    std::random_device rd;
    for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>(rd());
#if defined(__linux__)
    const int fd = ::open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        ssize_t got = ::read(fd, out, n);
        (void)got;
        ::close(fd);
    }
#endif
}

bool write_file_bytes(const std::string& path, const std::vector<uint8_t>& data, std::string& error) {
    const fs::path dest(path);
    const fs::path tmp = dest.parent_path() / (dest.filename().string() + ".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "cannot write vault temp";
            return false;
        }
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!out) {
            std::error_code ec;
            fs::remove(tmp, ec);
            error = "vault write failed";
            return false;
        }
    }
    std::error_code ec;
    fs::rename(tmp, dest, ec);
    if (ec) {
        fs::remove(tmp, ec);
        error = "vault rename failed";
        return false;
    }
#if !defined(_WIN32)
    ::chmod(path.c_str(), 0600);
#endif
    return true;
}

bool encrypt_and_store(std::string& error) {
    const std::string plain = serialize();
    uint8_t nonce[kNonceLen]{};
    uint8_t mac[kMacLen]{};
    fill_random(nonce, kNonceLen);

    std::vector<uint8_t> cipher(plain.size());
    crypto_aead_lock(cipher.data(), mac, g.key, nonce, nullptr, 0,
                     reinterpret_cast<const uint8_t*>(plain.data()), plain.size());

    std::vector<uint8_t> file(kHeaderSize + cipher.size());
    std::memcpy(file.data(), kMagic, 8);
    put_u32(file.data() + 8, kVersion);
    put_u32(file.data() + 12, g.nb_blocks);
    put_u32(file.data() + 16, g.nb_passes);
    std::memcpy(file.data() + 20, g.salt, kSaltLen);
    std::memcpy(file.data() + 20 + kSaltLen, nonce, kNonceLen);
    std::memcpy(file.data() + 20 + kSaltLen + kNonceLen, mac, kMacLen);
    if (!cipher.empty()) std::memcpy(file.data() + kHeaderSize, cipher.data(), cipher.size());
    crypto_wipe(cipher.data(), cipher.size());
    crypto_wipe(nonce, sizeof(nonce));
    crypto_wipe(mac, sizeof(mac));
    return write_file_bytes(storage_path(), file, error);
}

bool file_exists(const std::string& path) {
    std::error_code ec;
    return fs::is_regular_file(path, ec);
}

std::string read_all(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

std::string storage_path() {
    return tools::config_file("vault.dat");
}

bool is_unlocked() {
    return g.unlocked;
}

bool notes_mode() {
    return g.unlocked && g.notes_mode;
}

void set_notes_mode(bool on) {
    g.notes_mode = on && g.unlocked;
}

bool exists() {
    return file_exists(storage_path());
}

void lock() {
    wipe_session_secrets();
}

bool create(const std::string& passphrase, std::string& error) {
    error.clear();
    if (passphrase.empty()) {
        error = "Passphrase required";
        return false;
    }
    if (file_exists(storage_path())) {
        error = "Vault already exists";
        return false;
    }
    wipe_session_secrets();
    fill_random(g.salt, kSaltLen);
    g.nb_blocks = kDefaultBlocks;
    g.nb_passes = kDefaultPasses;
    if (!derive_key(passphrase, g.salt, g.nb_blocks, g.nb_passes, g.key, error)) {
        wipe_session_secrets();
        return false;
    }
    g.unlocked = true;
    g.import_done = false;
    if (!encrypt_and_store(error)) {
        wipe_session_secrets();
        return false;
    }
    return true;
}

bool change_passphrase(const std::string& new_passphrase, std::string& error) {
    error.clear();
    if (!g.unlocked) {
        error = "Vault is locked";
        return false;
    }
    if (new_passphrase.empty()) {
        error = "Passphrase required";
        return false;
    }
    uint8_t new_salt[kSaltLen]{};
    uint8_t new_key[kKeyLen]{};
    fill_random(new_salt, kSaltLen);
    if (!derive_key(new_passphrase, new_salt, g.nb_blocks, g.nb_passes, new_key, error)) {
        crypto_wipe(new_key, sizeof(new_key));
        return false;
    }
    crypto_wipe(g.key, sizeof(g.key));
    std::memcpy(g.key, new_key, kKeyLen);
    crypto_wipe(new_key, sizeof(new_key));
    std::memcpy(g.salt, new_salt, kSaltLen);
    crypto_wipe(new_salt, sizeof(new_salt));
    if (!encrypt_and_store(error)) return false;
    return true;
}

bool unlock(const std::string& passphrase, std::string& error) {
    error.clear();
    wipe_session_secrets();
    if (passphrase.empty()) {
        error = "Passphrase required";
        return false;
    }
    const std::string path = storage_path();
    if (!file_exists(path)) {
        error = "No vault yet — set a password first";
        return false;
    }

    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open vault";
        return false;
    }
    uint8_t hdr[kHeaderSize]{};
    in.read(reinterpret_cast<char*>(hdr), static_cast<std::streamsize>(kHeaderSize));
    if (!in || std::memcmp(hdr, kMagic, 8) != 0 || get_u32(hdr + 8) != kVersion) {
        error = "bad vault file";
        return false;
    }
    const uint32_t nb_blocks = get_u32(hdr + 12);
    const uint32_t nb_passes = get_u32(hdr + 16);
    if (nb_blocks < 8 || nb_blocks > kMaxBlocks || nb_passes < 1 || nb_passes > kMaxPasses) {
        error = "bad vault KDF params";
        return false;
    }
    const uint8_t* salt = hdr + 20;
    const uint8_t* nonce = hdr + 20 + kSaltLen;
    const uint8_t* mac = hdr + 20 + kSaltLen + kNonceLen;
    std::vector<uint8_t> cipher((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    uint8_t key[kKeyLen]{};
    if (!derive_key(passphrase, salt, nb_blocks, nb_passes, key, error)) {
        crypto_wipe(key, sizeof(key));
        return false;
    }
    std::vector<uint8_t> plain(cipher.size());
    if (crypto_aead_unlock(plain.data(), mac, key, nonce, nullptr, 0, cipher.data(), cipher.size()) != 0) {
        crypto_wipe(key, sizeof(key));
        crypto_wipe(plain.data(), plain.size());
        error = "wrong passphrase";
        return false;
    }
    std::string payload(reinterpret_cast<const char*>(plain.data()), plain.size());
    crypto_wipe(plain.data(), plain.size());
    if (!parse(payload, error)) {
        crypto_wipe(key, sizeof(key));
        wipe_session_secrets();
        return false;
    }
    std::memcpy(g.key, key, kKeyLen);
    crypto_wipe(key, sizeof(key));
    std::memcpy(g.salt, salt, kSaltLen);
    g.nb_blocks = nb_blocks;
    g.nb_passes = nb_passes;
    g.unlocked = true;
    return true;
}

bool save(std::string& error) {
    if (!g.unlocked) {
        error = "Vault is locked";
        return false;
    }
    return encrypt_and_store(error);
}

bool import_done() {
    return g.import_done;
}

bool offer_import() {
    if (!g.unlocked || g.import_done) return false;
    return file_exists(tools::config_file("passwords.txt")) || file_exists(tools::config_file("totp.json"));
}

bool import_plaintext_secrets(std::string& error) {
    if (!g.unlocked) {
        error = "Vault is locked";
        return false;
    }
    const std::string pw_path = tools::config_file("passwords.txt");
    if (file_exists(pw_path)) {
        std::ifstream in(pw_path);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) g.passwords.push_back(line);
        }
    }
    const std::string totp_path = tools::config_file("totp.json");
    if (file_exists(totp_path)) {
        // Parse plaintext totp.json without going through totp::load_accounts (vault choke point).
        const std::string raw = read_all(totp_path);
        auto skip_ws = [](const std::string& s, size_t& i) {
            while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i;
        };
        auto json_unescape = [](const std::string& s, size_t& i, std::string& out) -> bool {
            out.clear();
            if (i >= s.size() || s[i] != '"') return false;
            ++i;
            while (i < s.size() && s[i] != '"') {
                if (s[i] == '\\' && i + 1 < s.size()) {
                    out.push_back(s[i + 1]);
                    i += 2;
                } else {
                    out.push_back(s[i++]);
                }
            }
            if (i >= s.size() || s[i] != '"') return false;
            ++i;
            return true;
        };
        size_t i = 0;
        skip_ws(raw, i);
        if (i >= raw.size() || raw[i] != '[') {
            error = "bad totp.json";
            return false;
        }
        ++i;
        while (true) {
            skip_ws(raw, i);
            if (i < raw.size() && raw[i] == ']') break;
            if (i >= raw.size() || raw[i] != '{') {
                error = "bad totp.json object";
                return false;
            }
            ++i;
            tools::totp::Account acc;
            while (true) {
                skip_ws(raw, i);
                if (i < raw.size() && raw[i] == '}') {
                    ++i;
                    break;
                }
                std::string key, val;
                if (!json_unescape(raw, i, key)) {
                    error = "bad key";
                    return false;
                }
                skip_ws(raw, i);
                if (i >= raw.size() || raw[i] != ':') {
                    error = "expected :";
                    return false;
                }
                ++i;
                skip_ws(raw, i);
                if (!json_unescape(raw, i, val)) {
                    error = "bad value";
                    return false;
                }
                if (key == "name") acc.name = val;
                else if (key == "secret") acc.secret_b32 = val;
                skip_ws(raw, i);
                if (i < raw.size() && raw[i] == ',') ++i;
            }
            if (!acc.name.empty() && !acc.secret_b32.empty()) g.totp.push_back(std::move(acc));
            skip_ws(raw, i);
            if (i < raw.size() && raw[i] == ',') {
                ++i;
                continue;
            }
            if (i < raw.size() && raw[i] == ']') break;
            error = "bad totp.json trailing";
            return false;
        }
    }
    g.import_done = true;
    return save(error);
}

bool mark_import_done(std::string& error) {
    if (!g.unlocked) {
        error = "Vault is locked";
        return false;
    }
    g.import_done = true;
    return save(error);
}

bool list_notes(std::vector<Note>& out, std::string& error) {
    out.clear();
    if (!g.unlocked) {
        error = "Vault is locked";
        return false;
    }
    out = g.notes;
    std::sort(out.begin(), out.end(), [](const Note& a, const Note& b) { return a.title < b.title; });
    return true;
}

bool read_note(const std::string& id, std::string& body, std::string& error) {
    body.clear();
    if (!g.unlocked) {
        error = "Vault is locked";
        return false;
    }
    for (const auto& n : g.notes) {
        if (n.id == id) {
            body = n.body;
            return true;
        }
    }
    error = "Open failed";
    return false;
}

bool save_note(std::string& id, const std::string& body, std::string& error) {
    if (!g.unlocked) {
        error = "Vault is locked";
        return false;
    }
    const std::string title = note_title_from_body(body);
    if (id.empty()) {
        Note n;
        n.id = new_note_id();
        n.title = title;
        n.body = body;
        id = n.id;
        g.notes.push_back(std::move(n));
    } else {
        bool found = false;
        for (auto& n : g.notes) {
            if (n.id == id) {
                n.title = title;
                n.body = body;
                found = true;
                break;
            }
        }
        if (!found) {
            Note n;
            n.id = id;
            n.title = title;
            n.body = body;
            g.notes.push_back(std::move(n));
        }
    }
    return save(error);
}

bool delete_note(const std::string& id, std::string& error) {
    if (!g.unlocked) {
        error = "Vault is locked";
        return false;
    }
    const auto it = std::remove_if(g.notes.begin(), g.notes.end(),
                                   [&](const Note& n) { return n.id == id; });
    if (it == g.notes.end()) {
        error = "Delete failed";
        return false;
    }
    g.notes.erase(it, g.notes.end());
    return save(error);
}

bool append_passwords(const std::vector<std::string>& passwords, std::string& error) {
    if (!g.unlocked) {
        error = "Vault is locked";
        return false;
    }
    for (const auto& p : passwords) {
        if (!p.empty()) g.passwords.push_back(p);
    }
    return save(error);
}

bool load_totp(std::vector<tools::totp::Account>& accounts, std::string& error) {
    accounts.clear();
    if (!g.unlocked) {
        error = "Vault is locked";
        return false;
    }
    accounts = g.totp;
    return true;
}

bool save_totp(const std::vector<tools::totp::Account>& accounts, std::string& error) {
    if (!g.unlocked) {
        error = "Vault is locked";
        return false;
    }
    g.totp = accounts;
    return save(error);
}

} // namespace tools::vault

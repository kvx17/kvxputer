#include "db.h"

#include "sqlite3.h"

#include <filesystem>
#include <utility>

namespace tools::db {

// ---- Db ---------------------------------------------------------------------------------------

Db::~Db() { close(); }

Db::Db(Db&& o) noexcept : h_(o.h_) { o.h_ = nullptr; }

Db& Db::operator=(Db&& o) noexcept {
    if (this != &o) {
        close();
        h_ = o.h_;
        o.h_ = nullptr;
    }
    return *this;
}

void Db::close() {
    if (h_) {
        sqlite3_close(h_);
        h_ = nullptr;
    }
}

bool Db::open(const std::string& path, std::string& err) {
    close();
    if (path != ":memory:") {
        std::error_code ec;
        const auto parent = std::filesystem::path(path).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    }
    const int rc = sqlite3_open_v2(path.c_str(), &h_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    if (rc != SQLITE_OK) {
        err = h_ ? sqlite3_errmsg(h_) : "open failed";
        close();
        return false;
    }
    sqlite3_busy_timeout(h_, 3000);
    char* _e = nullptr;
    // WAL + NORMAL: durable enough, fast, avoids long write locks on the SD card.
    sqlite3_exec(h_, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;", nullptr, nullptr, &_e);
    if (_e) sqlite3_free(_e);
    return true;
}

bool Db::exec(const std::string& sql, std::string& err) {
    if (!h_) {
        err = "db not open";
        return false;
    }
    char* e = nullptr;
    if (sqlite3_exec(h_, sql.c_str(), nullptr, nullptr, &e) != SQLITE_OK) {
        err = e ? e : "exec failed";
        if (e) sqlite3_free(e);
        return false;
    }
    return true;
}

Db::Stmt Db::prepare(const std::string& sql, std::string& err) {
    Stmt s;
    if (!h_) {
        err = "db not open";
        return s;
    }
    if (sqlite3_prepare_v2(h_, sql.c_str(), -1, &s.st_, nullptr) != SQLITE_OK) {
        err = sqlite3_errmsg(h_);
        s.st_ = nullptr;
    }
    return s;
}

// ---- Stmt -------------------------------------------------------------------------------------

Db::Stmt::~Stmt() {
    if (st_) sqlite3_finalize(st_);
}

Db::Stmt::Stmt(Stmt&& o) noexcept : st_(o.st_) { o.st_ = nullptr; }

Db::Stmt& Db::Stmt::operator=(Stmt&& o) noexcept {
    if (this != &o) {
        if (st_) sqlite3_finalize(st_);
        st_ = o.st_;
        o.st_ = nullptr;
    }
    return *this;
}

void Db::Stmt::bind(int i, const std::string& v) {
    if (st_) sqlite3_bind_text(st_, i, v.c_str(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
}

void Db::Stmt::bind(int i, std::int64_t v) {
    if (st_) sqlite3_bind_int64(st_, i, v);
}

void Db::Stmt::bind(int i, double v) {
    if (st_) sqlite3_bind_double(st_, i, v);
}

void Db::Stmt::bind_null(int i) {
    if (st_) sqlite3_bind_null(st_, i);
}

bool Db::Stmt::step() { return st_ && sqlite3_step(st_) == SQLITE_ROW; }

void Db::Stmt::reset() {
    if (st_) {
        sqlite3_reset(st_);
        sqlite3_clear_bindings(st_);
    }
}

std::string Db::Stmt::col_text(int i) const {
    if (!st_) return {};
    const unsigned char* p = sqlite3_column_text(st_, i);
    const int n = sqlite3_column_bytes(st_, i);
    return p ? std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(n)) : std::string();
}

std::int64_t Db::Stmt::col_int(int i) const {
    return st_ ? sqlite3_column_int64(st_, i) : 0;
}

double Db::Stmt::col_double(int i) const {
    return st_ ? sqlite3_column_double(st_, i) : 0.0;
}

} // namespace tools::db

#pragma once

#include <cstdint>
#include <string>

struct sqlite3;
struct sqlite3_stmt;

// Thin RAII wrapper over the bundled SQLite amalgamation. Shared storage/search engine
// (captures now; CVE packs and other growing datasets later). Single-connection, used from
// one thread at a time.
namespace tools::db {

class Db {
public:
    Db() = default;
    ~Db();
    Db(const Db&) = delete;
    Db& operator=(const Db&) = delete;
    Db(Db&& o) noexcept;
    Db& operator=(Db&& o) noexcept;

    // Open (create if missing, making parent dirs). Sets sane pragmas. False + err on failure.
    bool open(const std::string& path, std::string& err);
    bool is_open() const { return h_ != nullptr; }
    void close();

    // Run one or more statements with no result rows (schema, pragmas, INSERT without read).
    bool exec(const std::string& sql, std::string& err);

    // Prepared statement: bind 1-based params, step rows, read columns.
    class Stmt {
    public:
        Stmt() = default;
        ~Stmt();
        Stmt(const Stmt&) = delete;
        Stmt& operator=(const Stmt&) = delete;
        Stmt(Stmt&& o) noexcept;
        Stmt& operator=(Stmt&& o) noexcept;

        bool valid() const { return st_ != nullptr; }
        void bind(int i, const std::string& v);
        void bind(int i, std::int64_t v);
        void bind(int i, double v);
        void bind_null(int i);
        bool step();  // true: a row is ready; false: done (or error)
        std::string col_text(int i) const;
        std::int64_t col_int(int i) const;
        double col_double(int i) const;
        void reset();

    private:
        friend class Db;
        sqlite3_stmt* st_{nullptr};
    };

    Stmt prepare(const std::string& sql, std::string& err);

private:
    sqlite3* h_{nullptr};
};

} // namespace tools::db

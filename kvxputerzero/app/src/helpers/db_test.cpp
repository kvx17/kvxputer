// Assert-based self-check for the SQLite wrapper (tools::db). Run by CMake target db_test.
#include "db.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>

int main() {
    tools::db::Db db;
    std::string err;
    assert(db.open(":memory:", err) && err.empty());
    assert(db.exec("CREATE TABLE t(id TEXT PRIMARY KEY, n INTEGER);", err));

    // UPSERT dedup: same id twice collapses to one row with the latest value.
    auto up = db.prepare("INSERT INTO t(id,n) VALUES(?1,?2) "
                         "ON CONFLICT(id) DO UPDATE SET n=excluded.n;",
                         err);
    assert(up.valid());
    auto put = [&](const char* id, std::int64_t n) {
        up.reset();
        up.bind(1, std::string(id));
        up.bind(2, n);
        (void)up.step();  // INSERT returns DONE (no row)
    };
    put("A", 1);
    put("A", 5);  // update
    put("B", 9);

    auto cnt = db.prepare("SELECT COUNT(*) FROM t;", err);
    assert(cnt.valid() && cnt.step() && cnt.col_int(0) == 2 && "dedup failed");

    auto one = db.prepare("SELECT n FROM t WHERE id=?1;", err);
    one.bind(1, std::string("A"));
    assert(one.step() && one.col_int(0) == 5 && "update failed");

    auto txt = db.prepare("SELECT id FROM t ORDER BY id;", err);
    assert(txt.step() && txt.col_text(0) == "A");
    assert(txt.step() && txt.col_text(0) == "B");
    assert(!txt.step() && "expected exactly 2 rows");

    std::printf("db_test ok\n");
    return 0;
}

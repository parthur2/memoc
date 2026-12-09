// test_session_lifecycle.cpp —— SessionLifecycle 单测
#include <cstdio>
#include <filesystem>
#include <string>

#include <sqlite3.h>

#include "storage/product/bridge/agent_api/session_lifecycle.h"
#include "storage/product/bridge/facade/storage.h"

namespace fs = std::filesystem;

static int g_fail = 0;
static int g_total = 0;

struct Checker {
    const char* name = nullptr;
    bool ok = true;
    std::string why;
    void req(bool cond, const std::string& exp, const std::string& act) {
        if (cond) return;
        ok = false;
        if (!why.empty()) why += "; ";
        why += "expected[" + exp + "] actual[" + act + "]";
    }
    void eqI(long long got, long long want, const std::string& what) {
        req(got == want, what + "=" + std::to_string(want), std::to_string(got));
    }
    void report() {
        ++g_total;
        if (ok) std::printf("PASS %s\n", name);
        else { ++g_fail; std::printf("FAIL %s — %s\n", name, why.c_str()); }
        std::fflush(stdout);
    }
};

static std::string projDbPath(long long pid) {
    return agent::storage::Storage::instance().root() + "/1/" + std::to_string(pid) + "/project.db";
}
static long long scalarInt(sqlite3* db, const std::string& sql) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st); return -1;
    }
    long long r = -1;
    if (sqlite3_step(st) == SQLITE_ROW) r = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return r;
}

using agent::storage::Storage;
using agent::storage::product::bridge::SessionLifecycle;

// T1 begin 建会话
static void test_t1_begin_create(SessionLifecycle& slc, long long pid, std::string& err) {
    Checker c{"T1 begin create", true, {}};
    long long rid = slc.begin(pid, "conv_alpha", "Alpha", "/tmp/alpha", &err);
    c.req(rid > 0, "rowid > 0", std::to_string(rid));
    c.report();
}
// T2 begin 复用(同 conv_id)
// cnt 行尾注释「不需要」按 R4 规则上移到函数说明
static void test_t2_begin_idempotent(SessionLifecycle& slc, long long pid, std::string& err) {
        Checker c{"T2 begin idempotent", true, {}};
        long long rid2 = slc.begin(pid, "conv_alpha", "Alpha", "/tmp/alpha", &err);
        long long cnt = scalarInt(nullptr, "");
        (void)cnt;

        long long rid1 = slc.rowidByConv(pid, "conv_alpha", &err);
        c.req(rid1 == rid2, "idempotent rowid",
              "first=" + std::to_string(rid1) + " second=" + std::to_string(rid2));
        c.report();
}
// T3 end 改 status=2
static void test_t3_end_status(SessionLifecycle& slc, long long pid, std::string& err) {
    Checker c{"T3 end→status=2", true, {}};
    long long rid = slc.rowidByConv(pid, "conv_alpha", &err);
    bool ok = slc.end(pid, rid, /*status*/2, &err);
    c.req(ok, "end ok", err);
    // 验证 db
    sqlite3* v = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &v);
    long long st_v = scalarInt(v,
        "SELECT status FROM conversationlist WHERE conversationId='conv_alpha'");
    sqlite3_close(v);
    c.eqI(st_v, 2, "status");
    c.report();
}
// T4 rowidByConv 错误路径
static void test_t4_rowid_miss(SessionLifecycle& slc, long long pid, std::string& err) {
    Checker c{"T4 rowidByConv miss", true, {}};
    long long rid = slc.rowidByConv(pid, "conv_missing", &err);
    c.eqI(rid, 0, "missing rowid");
    c.report();
}
int main() {

    fs::path tmp = fs::temp_directory_path() / "memoc_session_lifecycle_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    std::string root = tmp.string();
    Storage& st = Storage::instance();
    std::string e;
    if (!st.open(root, &e)) { std::printf("FAIL open: %s\n", e.c_str()); return 1; }
    std::string err;
    long long pid = st.projects().ensureProject(1, "/tmp/slc", "slc", &err);
    fs::create_directories(root + "/1/" + std::to_string(pid));

    // 建 conversationlist schema(其他表用不到,但 createSession 走 sqlite3 需表存在)
    sqlite3* pdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &pdb);
    const char* ddl =
        "CREATE TABLE IF NOT EXISTS conversationlist ("
        " conv_id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL,"
        " conversationId TEXT NOT NULL UNIQUE, title TEXT NOT NULL DEFAULT '',"
        " config TEXT NOT NULL DEFAULT '{}', createtime INTEGER NOT NULL,"
        " lastupdate INTEGER NOT NULL, parent_id INTEGER NOT NULL DEFAULT 0,"
        " is_delete INTEGER NOT NULL DEFAULT 0,"
        " status INTEGER NOT NULL DEFAULT 0);";
    char* errm = nullptr;
    sqlite3_exec(pdb, ddl, nullptr, nullptr, &errm);
    sqlite3_close(pdb);

    SessionLifecycle slc;

    test_t1_begin_create(slc, pid, err);
    test_t2_begin_idempotent(slc, pid, err);
    test_t3_end_status(slc, pid, err);
    test_t4_rowid_miss(slc, pid, err);

    st.close();
    std::printf("== session_lifecycle: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}

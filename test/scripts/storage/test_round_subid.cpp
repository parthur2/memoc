// test_round_subid.cpp —— RoundModel::ensure subid/messageId 参数回归
// Bug 2 修复验证:ensure 接受 subid + messageId 参数,落库到 roundlist.subid/messageId 列
// 回归口径:主会话 subid=0 不变(向后兼容);子 agent subid>0 / messageId>0 写入正确
#include <cstdio>
#include <filesystem>
#include <string>

#include <sqlite3.h>

#include "storage/model/entity/round.h"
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

// 取某 conv 下某 subid 的 row(只取最新一条)
static bool fetchSubidMsg(sqlite3* db, long long conv, int subid,
                          long long* out_subid, long long* out_msg) {
    sqlite3_stmt* st = nullptr;
    std::string sql = "SELECT subid, msg_id FROM roundlist WHERE conv_id=?1 "
                      "AND subid=?2 ORDER BY round_id DESC LIMIT 1";
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st); return false;
    }
    sqlite3_bind_int64(st, 1, conv);
    sqlite3_bind_int(st, 2, subid);
    bool got = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        *out_subid = sqlite3_column_int64(st, 0);
        *out_msg = sqlite3_column_int64(st, 1);
        got = true;
    }
    sqlite3_finalize(st);
    return got;
}

using agent::storage::Storage;
using agent::storage::product::RoundStore;

static Storage& st = Storage::instance();
static long long pid = 0;
static std::string err;

// 用例 1:ensure(cid=200, round_no=0, subid=0, msg=0) → subid=0, messageId=0
static void test_t1_main_session(RoundStore& rd) {
    Checker c{"T1 main-session subid=0 msg=0", true, {}};
    long long rid = rd.ensure(pid, /*cid=*/200, /*round_no=*/0,
                              /*subid=*/0, /*messageId=*/0,
                              "m", "sys", "u", &err);
    c.req(rid > 0, "rid>0", std::to_string(rid));
    sqlite3* v = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &v);
    long long got_sub = -1, got_msg = -1;
    c.req(fetchSubidMsg(v, 200, 0, &got_sub, &got_msg), "row present", "missing");
    c.eqI(got_sub, 0, "subid");
    c.eqI(got_msg, 0, "messageId");
    sqlite3_close(v);
    c.report();
}
// 用例 2:ensure(cid=200, round_no=0, subid=0, msg=42) → messageId=42
static void test_t2_main_session_msg42(RoundStore& rd) {
    Checker c{"T2 main-session subid=0 msg=42", true, {}};
    long long rid = rd.ensure(pid, /*cid=*/200, /*round_no=*/0,
                              /*subid=*/0, /*messageId=*/42,
                              "m", "sys", "u", &err);
    c.req(rid > 0, "rid>0", std::to_string(rid));
    sqlite3* v = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &v);
    long long got_sub = -1, got_msg = -1;
    c.req(fetchSubidMsg(v, 200, 0, &got_sub, &got_msg), "row present", "missing");
    c.eqI(got_sub, 0, "subid");
    c.eqI(got_msg, 42, "messageId");
    sqlite3_close(v);
    c.report();
}
// 用例 3:ensure(cid=300, round_no=1, subid=5, msg=99) → subid=5(子 agent)
static void test_t3_sub_agent(RoundStore& rd) {
    Checker c{"T3 sub-agent subid=5 msg=99", true, {}};
    long long rid = rd.ensure(pid, /*cid=*/300, /*round_no=*/1,
                              /*subid=*/5, /*messageId=*/99,
                              "m", "sys", "u", &err);
    c.req(rid > 0, "rid>0", std::to_string(rid));
    sqlite3* v = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &v);
    long long got_sub = -1, got_msg = -1;
    c.req(fetchSubidMsg(v, 300, 5, &got_sub, &got_msg), "row present", "missing");
    c.eqI(got_sub, 5, "subid");
    c.eqI(got_msg, 99, "messageId");
    sqlite3_close(v);
    c.report();
}
// 用例 4:多次 ensure count == roundlist COUNT(*)
static void test_t4_multi_ensure_count(RoundStore& rd) {
    Checker c{"T4 multi-ensure count match", true, {}};
    // 再插 4 行:conv=400 subid=0/1/2/3
    for (int s = 0; s < 4; ++s) {
        rd.ensure(pid, /*cid=*/400, /*round_no=*/s,
                  /*subid=*/s, /*messageId=*/1000 + s,
                  "m", "sys", "u", &err);
    }
    sqlite3* v = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &v);
    long long cnt = scalarInt(v, "SELECT COUNT(*) FROM roundlist");
    // 前面已写 3 行(conv=200 两次 + conv=300 一次)+ 4 行(conv=400 subid=0..3)
    c.eqI(cnt, 7, "total rows");
    sqlite3_close(v);
    c.report();
}
int main() {
    fs::path tmp = fs::temp_directory_path() / "memoc_round_subid_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    std::string root = tmp.string();

    Storage& st = Storage::instance();
    std::string e;
    if (!st.open(root, &e)) { std::printf("FAIL open: %s\n", e.c_str()); return 1; }
    pid = st.projects().ensureProject(1, "/tmp/subid-test", "p", &err);
    if (pid <= 0) { std::printf("FAIL ensureProject: %s\n", err.c_str()); return 1; }
    fs::create_directories(root + "/1/" + std::to_string(pid));
    // 建 project.db schema(同 test_round_persister.cpp)
    sqlite3* pdb = nullptr;
    sqlite3_open((root + "/1/" + std::to_string(pid) + "/project.db").c_str(), &pdb);
    const char* ddl =
        "CREATE TABLE IF NOT EXISTS roundlist ("
        " round_id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL,"
        " conv_id INTEGER NOT NULL, subid INTEGER NOT NULL DEFAULT 0,"
        " msg_id INTEGER NOT NULL DEFAULT 0,"
        " round_no INTEGER NOT NULL DEFAULT 0,"
        " model_id TEXT NOT NULL DEFAULT '',"
        " systemmsg TEXT NOT NULL DEFAULT '', usermsg TEXT NOT NULL DEFAULT '',"
        " think TEXT NOT NULL DEFAULT '', content TEXT NOT NULL DEFAULT '',"
        " toolcalls TEXT NOT NULL DEFAULT '', section TEXT NOT NULL DEFAULT '',"
        " createtime INTEGER NOT NULL, lastupdate INTEGER NOT NULL,"
        " usage_tokens INTEGER NOT NULL DEFAULT 0, performtk REAL NOT NULL DEFAULT 0);";
    char* errm = nullptr;
    sqlite3_exec(pdb, ddl, nullptr, nullptr, &errm);
    sqlite3_close(pdb);

    auto& rd = st.rounds(pid);
    test_t1_main_session(rd);
    test_t2_main_session_msg42(rd);
    test_t3_sub_agent(rd);
    test_t4_multi_ensure_count(rd);

    st.close();
    std::printf("== test_round_subid: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}

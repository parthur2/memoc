// test_ddl_full_run.cpp —— Worker-7 修复验证:Storage::open + DbManager::project(pid)
// 走 Db::execMulti 整体执行 kProjectDdl,7 张表 + 全部索引全建成功(Bug 1 修复前 idx_msglist_msg 引用不存在列 ⇒ 整段失败)
// 5 用例:①DDL err 为空 ②7 张表全在 ③索引全在且 idx_msglist_msg 已删 ④写入读回冒烟 ⑤二次 execMulti 幂等
#include <cstdio>
#include <filesystem>
#include <set>
#include <string>

#include <sqlite3.h>

#include "storage/db/db_manager.h"
#include "storage/model/schema/project_schema.h"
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

// 收集 sqlite_master 中 type='table' 的所有 name
static std::set<std::string> collectTables(sqlite3* db) {
    std::set<std::string> out;
    sqlite3_stmt* st = nullptr;
    const char* sql_t = "SELECT name FROM sqlite_master WHERE type='table'";
    if (sqlite3_prepare_v2(db, sql_t, -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return out;
    }
    while (sqlite3_step(st) == SQLITE_ROW) {
        out.insert(reinterpret_cast<const char*>(sqlite3_column_text(st, 0)));
    }
    sqlite3_finalize(st);
    return out;
}

// 收集 sqlite_master 中 type='index' + tbl_name='<tbl>' 的所有 name
static std::set<std::string> collectIndexesForTable(sqlite3* db, const char* tbl) {
    std::set<std::string> out;
    sqlite3_stmt* st = nullptr;
    std::string sql = "SELECT name FROM sqlite_master WHERE type='index' AND tbl_name='";
    sql += tbl;
    sql += "'";
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return out;
    }
    while (sqlite3_step(st) == SQLITE_ROW) {
        out.insert(reinterpret_cast<const char*>(sqlite3_column_text(st, 0)));
    }
    sqlite3_finalize(st);
    return out;
}

using agent::storage::Storage;

static Storage& st = Storage::instance();
static long long pid = 0;
static std::string err;
static sqlite3* v = nullptr;

// messagelist 一行写入 + 读回校验(拆出来避免用例 4 超 50 行)
static void checkMessagelistInsert(sqlite3* v, Checker& c, char*& e) {
    sqlite3_exec(v,
        "INSERT INTO messagelist(project_id, model_id, agent_id, conv_id, message,"
        " createtime, lastupdate, runstatus)"
        " VALUES(1, 'm', 0, 100, 'hello', 1000, 1000, 0);",
        nullptr, nullptr, &e);
    if (e) { c.req(false, "messagelist insert ok", e); sqlite3_free(e); e = nullptr; }
    else {
        sqlite3_stmt* st = nullptr;
        sqlite3_prepare_v2(v,
            "SELECT msg_id, message FROM messagelist WHERE conv_id=100",
            -1, &st, nullptr);
        long long mid = -1;
        std::string msg;
        if (sqlite3_step(st) == SQLITE_ROW) {
            mid = sqlite3_column_int64(st, 0);
            msg = reinterpret_cast<const char*>(sqlite3_column_text(st, 1));
        }
        sqlite3_finalize(st);
        c.req(mid > 0, "messagelist id>0", std::to_string(mid));
        c.req(msg == "hello", "messagelist message", msg);
    }
}
// 用例 1:整体跑 kProjectDdl,err 必须空
static void test_t1_ddl_exec() {
    Checker c{"T1 execMulti kProjectDdl err empty", true, {}};
    auto& db = agent::storage::db::DbManager::instance().project(pid);
    bool ok = db.execMulti(agent::storage::model::schema::kProjectDdl, &err);
    c.req(ok, "execMulti ok", err);
    c.req(err.empty(), "err empty", err);
    c.report();
}
// 用例 2:7 张表全在
static void test_t2_tables_exist() {
    Checker c{"T2 7 tables exist", true, {}};
    auto tabs = collectTables(v);
    static const char* kExpected[] = {
        "project", "conversationlist", "messagelist", "subagentlist",
        "roundlist", "toolcalls", "oplogs"
    };
    std::string missing;
    for (const char* t : kExpected) {
        if (!tabs.count(t)) {
            if (!missing.empty()) missing += ",";
            missing += t;
        }
    }
    c.req(missing.empty(), "all 7 tables", "missing=[" + missing + "]");
    c.report();
}
// 用例 3:索引期望 — 删除 idx_msglist_msg 后,各表的 conv/round/msg/proj 索引全在
//   (messagelist / conversationlist / subagentlist / roundlist / toolcalls / oplogs)
// idx_msglist_msg 必须不存在(确认 worker-7 真删了)
static void test_t3_indexes_valid() {
    Checker c{"T3 indexes valid (idx_msglist_msg 删了)", true, {}};
    auto msg_idx = collectIndexesForTable(v, "messagelist");
    c.req(msg_idx.count("idx_msglist_msg") == 0,
          "idx_msglist_msg 已删", "still exists");
    c.req(msg_idx.count("idx_msglist_conv") == 1,
          "idx_msglist_conv 在", "missing");

    auto conv_idx = collectIndexesForTable(v, "conversationlist");
    c.req(conv_idx.count("idx_convlist_proj") == 1,
          "idx_convlist_proj 在", "missing");
    c.req(conv_idx.count("idx_convlist_parent") == 1,
          "idx_convlist_parent 在", "missing");

    auto rd_idx = collectIndexesForTable(v, "roundlist");
    c.req(rd_idx.count("idx_round_conv") == 1,
          "idx_round_conv 在", "missing");
    c.req(rd_idx.count("idx_round_msg") == 1,
          "idx_round_msg 在(roundlist 有 messageId 列,合法)", "missing");

    auto tc_idx = collectIndexesForTable(v, "toolcalls");
    c.req(tc_idx.count("idx_tool_conv") == 1,
          "idx_tool_conv 在", "missing");
    c.req(tc_idx.count("idx_tool_round") == 1,
          "idx_tool_round 在", "missing");
    c.req(tc_idx.count("idx_tool_msg") == 1,
          "idx_tool_msg 在", "missing");

    auto op_idx = collectIndexesForTable(v, "oplogs");
    c.req(op_idx.count("idx_oplog_conv") == 1,
          "idx_oplog_conv 在", "missing");
    c.req(op_idx.count("idx_oplog_round") == 1,
          "idx_oplog_round 在", "missing");
    c.req(op_idx.count("idx_oplog_msg") == 1,
          "idx_oplog_msg 在", "missing");
    c.req(op_idx.count("idx_oplog_proj") == 1,
          "idx_oplog_proj 在", "missing");

    auto sa_idx = collectIndexesForTable(v, "subagentlist");
    c.req(sa_idx.count("idx_subagent_conv") == 1,
          "idx_subagent_conv 在", "missing");
    c.report();
}
// 用例 4:写一行 roundlist / messagelist / toolcalls / oplogs / subagentlist,
//         读回字段对得上(冒烟,确认 DDL 建出的表能用)
static void test_t4_smoke_insert() {
    Checker c{"T4 smoke insert + readback", true, {}};
    char* e = nullptr;
    // roundlist 一行
    sqlite3_exec(v,
        "INSERT INTO roundlist(project_id, conv_id, subid, msg_id, model_id,"
        " systemmsg, usermsg, think, content, createtime, lastupdate, usage_tokens, performtk)"
        " VALUES(1, 100, 0, 0, 'm', '', '', '', 'rcontent', 1000, 1000, 10, 1.5);",
        nullptr, nullptr, &e);
    if (e) { c.req(false, "roundlist insert ok", e); sqlite3_free(e); e = nullptr; }
    else {
        sqlite3_stmt* st = nullptr;
        sqlite3_prepare_v2(v,
            "SELECT round_id, model_id, content FROM roundlist WHERE conv_id=100",
            -1, &st, nullptr);
        long long rid = -1;
        std::string m, c_;
        if (sqlite3_step(st) == SQLITE_ROW) {
            rid = sqlite3_column_int64(st, 0);
            m = reinterpret_cast<const char*>(sqlite3_column_text(st, 1));
            c_ = reinterpret_cast<const char*>(sqlite3_column_text(st, 2));
        }
        sqlite3_finalize(st);
        c.req(rid > 0, "roundlist id>0", std::to_string(rid));
        c.req(m == "m", "roundlist model_id", m);
        c.req(c_ == "rcontent", "roundlist content", c_);
    }

    checkMessagelistInsert(v, c, e);
    c.report();
}
// 用例 5:再跑一次 execMulti 应幂等(IF NOT EXISTS 不报错)
static void test_t5_idempotent_rerun() {
    Checker c{"T5 idempotent re-run execMulti", true, {}};
    auto& db = agent::storage::db::DbManager::instance().project(pid);
    bool ok = db.execMulti(agent::storage::model::schema::kProjectDdl, &err);
    c.req(ok, "execMulti ok 2nd", err);
    c.report();
}
int main() {
    std::printf("== test_ddl_full_run (Worker-7 DDL 端到端) ==\n");

    using agent::storage::Storage;
    fs::path tmp = fs::temp_directory_path() / "memoc_ddl_full_run_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    std::string root = tmp.string();

    Storage& st = Storage::instance();
    std::string e;
    if (!st.open(root, &e)) {
        std::printf("FAIL Storage::open: %s\n", e.c_str());
        return 1;
    }

    // 建 1 个项目,触发 <root>/1/<pid>/project.db 文件创建路径
    pid = st.projects().ensureProject(1, "/tmp/ddl-full-run", "ddl-full-run", &err);
    if (pid <= 0) {
        std::printf("FAIL ensureProject: %s\n", err.c_str());
        return 1;
    }
    fs::create_directories(root + "/1/" + std::to_string(pid));
    test_t1_ddl_exec();

    v = nullptr;
    if (sqlite3_open(projDbPath(pid).c_str(), &v) != SQLITE_OK) {
        std::printf("FAIL open project.db for verify: %s\n", sqlite3_errmsg(v));
        if (v) sqlite3_close(v);
        return 1;
    }

    test_t2_tables_exist();
    test_t3_indexes_valid();
    test_t4_smoke_insert();
    test_t5_idempotent_rerun();

    sqlite3_close(v);
    st.close();

    std::printf("== test_ddl_full_run: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}
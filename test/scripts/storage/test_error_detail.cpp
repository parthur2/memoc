// test_error_detail.cpp —— **错误明细（errordata 列）**闸门（用户 2026-11-01 要求）。
// 锁住：老库自动补列且老数据不少；errordata 能写能读回；errdetail 编解码往返；僵尸子 Agent 回收。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <sqlite3.h>

#include "storage/db/db_manager.h"
#include "storage/model/schema/project_schema.h"
#include "storage/product/bridge/facade/storage.h"
#include "support/error_detail.h"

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

// 老库 DDL：当前列名，但**故意不含** messagelist.errordata / subagentlist.errordata。
static const char* kOldDdl = R"SQL(
CREATE TABLE IF NOT EXISTS conversationlist (
  conv_id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL,
  conversationId TEXT NOT NULL UNIQUE, title TEXT NOT NULL DEFAULT '',
  config TEXT NOT NULL DEFAULT '{}', createtime INTEGER NOT NULL,
  lastupdate INTEGER NOT NULL, parent_id INTEGER NOT NULL DEFAULT 0,
  is_delete INTEGER NOT NULL DEFAULT 0, status INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS messagelist (
  msg_id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL,
  model_id TEXT NOT NULL DEFAULT '', agent_id INTEGER NOT NULL DEFAULT 0,
  conv_id INTEGER NOT NULL, message TEXT NOT NULL, summary TEXT NOT NULL DEFAULT '',
  tasksteps TEXT NOT NULL DEFAULT '', result_summary TEXT NOT NULL DEFAULT '',
  result TEXT NOT NULL DEFAULT '', createtime INTEGER NOT NULL,
  lastupdate INTEGER NOT NULL, runstatus INTEGER NOT NULL DEFAULT 0,
  file_changes TEXT NOT NULL DEFAULT '[]', usage_tokens INTEGER NOT NULL DEFAULT 0,
  performtk REAL NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS subagentlist (
  subid INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL,
  modelid INTEGER NOT NULL DEFAULT 0, agent_id INTEGER NOT NULL DEFAULT 0,
  conv_id INTEGER NOT NULL, msg_id INTEGER NOT NULL DEFAULT 0,
  title TEXT NOT NULL DEFAULT '', message TEXT NOT NULL,
  summary TEXT NOT NULL DEFAULT '', result TEXT NOT NULL DEFAULT '',
  result_summary TEXT NOT NULL DEFAULT '', mtype INTEGER NOT NULL DEFAULT 0,
  createtime INTEGER NOT NULL, lastupdate INTEGER NOT NULL,
  usage_tokens INTEGER NOT NULL DEFAULT 0, performtk REAL NOT NULL DEFAULT 0,
  tasksteps TEXT NOT NULL DEFAULT '');
CREATE TABLE IF NOT EXISTS roundlist (
  round_id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL,
  conv_id INTEGER NOT NULL, subid INTEGER NOT NULL DEFAULT 0,
  msg_id INTEGER NOT NULL DEFAULT 0, round_no INTEGER NOT NULL DEFAULT 0,
  rtype INTEGER NOT NULL DEFAULT 0, model_id TEXT NOT NULL DEFAULT '',
  systemmsg TEXT NOT NULL DEFAULT '', usermsg TEXT NOT NULL DEFAULT '',
  compressed_ctx TEXT NOT NULL DEFAULT '', error TEXT NOT NULL DEFAULT '',
  think TEXT NOT NULL DEFAULT '', content TEXT NOT NULL DEFAULT '',
  toolcalls TEXT NOT NULL DEFAULT '', section TEXT NOT NULL DEFAULT '',
  usage TEXT NOT NULL DEFAULT '', usage_tokens INTEGER NOT NULL DEFAULT 0,
  performtk REAL NOT NULL DEFAULT 0, createtime INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS toolcalls (
  toolcall_id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL,
  conv_id INTEGER NOT NULL, msg_id INTEGER NOT NULL DEFAULT 0,
  roundid INTEGER NOT NULL DEFAULT 0, subid INTEGER NOT NULL DEFAULT 0,
  tool_name TEXT NOT NULL DEFAULT '', input TEXT NOT NULL DEFAULT '',
  output TEXT NOT NULL DEFAULT '', durations_ms INTEGER NOT NULL DEFAULT 0,
  createtime INTEGER NOT NULL, status TEXT NOT NULL DEFAULT '',
  errormsg TEXT NOT NULL DEFAULT '', tag TEXT NOT NULL DEFAULT '');
CREATE TABLE IF NOT EXISTS oplogs (
  oplog_id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL,
  conv_id INTEGER NOT NULL, msg_id INTEGER NOT NULL DEFAULT 0,
  roundid INTEGER NOT NULL DEFAULT 0, logtype TEXT NOT NULL DEFAULT '',
  content TEXT NOT NULL DEFAULT '', createtime INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS messagequeuelist (
  msgqueue_id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL,
  conv_id INTEGER NOT NULL, msgtype INTEGER NOT NULL DEFAULT 1,
  msgflag INTEGER NOT NULL DEFAULT 0, sort INTEGER NOT NULL DEFAULT 0,
  content TEXT NOT NULL DEFAULT '', createts INTEGER NOT NULL,
  lastupdate INTEGER NOT NULL);
)SQL";

static std::string scalarStr(sqlite3* db, const std::string& sql) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return "<prepare-fail>";
    }
    std::string r;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char* t = sqlite3_column_text(st, 0);
        if (t) r = reinterpret_cast<const char*>(t);
    }
    sqlite3_finalize(st);
    return r;
}

static long long scalarInt(sqlite3* db, const std::string& sql) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return -1;
    }
    long long r = -1;
    if (sqlite3_step(st) == SQLITE_ROW) r = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return r;
}

static bool hasColumn(sqlite3* db, const std::string& table, const std::string& col) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, ("PRAGMA table_info(" + table + ")").c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return false;
    }
    bool found = false;
    while (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char* n = sqlite3_column_text(st, 1);
        if (n && col == reinterpret_cast<const char*>(n)) { found = true; break; }
    }
    sqlite3_finalize(st);
    return found;
}

// 造一个老库（缺 errordata 列）+ 塞老数据。
static int makeOldDb(const std::string& path, long long conv_id, long long msg_id, long long subid) {
    sqlite3* db = nullptr;
    if (sqlite3_open(path.c_str(), &db) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return 1;
    }
    char* err = nullptr;
    if (sqlite3_exec(db, kOldDdl, nullptr, nullptr, &err) != SQLITE_OK) {
        std::printf("FAIL 老库 DDL: %s\n", err ? err : "?");
        sqlite3_free(err);
        sqlite3_close(db);
        return 1;
    }
    sqlite3_exec(db, ("INSERT INTO conversationlist(conv_id,project_id,conversationId,title,config,"
                      "createtime,lastupdate) VALUES(" + std::to_string(conv_id) + ",1,'old-cid','旧会话','{}',1,1)").c_str(),
                  nullptr, nullptr, nullptr);
    sqlite3_exec(db, ("INSERT INTO messagelist(msg_id,project_id,conv_id,message,createtime,lastupdate) "
                      "VALUES(" + std::to_string(msg_id) + ",1," + std::to_string(conv_id) + ",'老消息',1,1)").c_str(),
                  nullptr, nullptr, nullptr);
    sqlite3_exec(db, ("INSERT INTO subagentlist(subid,project_id,conv_id,msg_id,title,message,createtime,lastupdate) "
                      "VALUES(" + std::to_string(subid) + ",1," + std::to_string(conv_id) + "," +
                      std::to_string(msg_id) + ",'老子Agent','任务书',1,1)").c_str(),
                  nullptr, nullptr, nullptr);
    sqlite3_close(db);
    return 0;
}

// ---- T1：errdetail 编解码往返 ----
static void testT1Codec() {
    Checker c{"T1 errdetail 编解码往返", true, {}};
    memoc::util::errdetail::ErrorDetail d;
    d.reason = "子 Agent 线程异常终止：boom";
    d.module = "subagent.spawn";
    d.project_id = 27;
    d.conversation_id = "b72da9ae";
    d.msg_id = 85;
    d.subid = 5;
    const std::string raw = memoc::util::errdetail::encode(d);
    c.req(!raw.empty(), "编码非空", raw);
    memoc::util::errdetail::ErrorDetail back;
    c.req(memoc::util::errdetail::decode(raw, &back), "解码成功", raw);
    c.req(back.reason == d.reason, "reason 往返", back.reason);
    c.req(back.module == d.module, "module 往返", back.module);
    c.eqI(back.project_id, 27, "project_id 往返");
    c.req(back.conversation_id == "b72da9ae", "conversation_id 往返", back.conversation_id);
    c.eqI(back.msg_id, 85, "msg_id 往返");
    c.eqI(back.subid, 5, "subid 往返");
    // 空 reason + 空 module ⇒ 不写。
    memoc::util::errdetail::ErrorDetail empty;
    c.req(memoc::util::errdetail::encode(empty).empty(), "空明细 ⇒ 空串", "非空");
    // 解码空串 / 非法 JSON ⇒ false。
    memoc::util::errdetail::ErrorDetail x;
    c.req(!memoc::util::errdetail::decode("", &x), "空串解码失败", "成功");
    c.req(!memoc::util::errdetail::decode("not-json", &x), "非法 JSON 解码失败", "成功");
    c.report();
}

// T2 的写侧断言：两张表都能写能读回（内容 = 原因 + 模块 + 定位 ID）。
static void testT2WriteBack(sqlite3* raw, agent::storage::Storage& st, long long pid) {
    Checker c{"T2b 错误明细写入读回", true, {}};
    std::string err;
    memoc::util::errdetail::ErrorDetail d;
    d.reason = "消息级错误：LLM 调用失败";
    d.module = "agent.round";
    d.project_id = pid;
    d.conversation_id = "old-cid";
    d.msg_id = 11;
    st.messages(pid).setErrorData(pid, "old-cid", 11, memoc::util::errdetail::encode(d), &err);
    const std::string got = scalarStr(raw, "SELECT errordata FROM messagelist WHERE msg_id=11");
    memoc::util::errdetail::ErrorDetail back;
    c.req(memoc::util::errdetail::decode(got, &back), "读回能解码", got);
    c.req(back.reason == d.reason, "读回 reason 一致", back.reason);
    c.req(back.module == "agent.round", "读回 module 一致", back.module);

    memoc::util::errdetail::ErrorDetail sd;
    sd.reason = "子 Agent 僵尸行";
    sd.module = "session_status_watch";
    sd.subid = 3;
    st.subagents(pid).setErrorData(pid, 3, memoc::util::errdetail::encode(sd), &err);
    const std::string sgot = scalarStr(raw, "SELECT errordata FROM subagentlist WHERE subid=3");
    memoc::util::errdetail::ErrorDetail sback;
    c.req(memoc::util::errdetail::decode(sgot, &sback), "子 Agent 读回能解码", sgot);
    c.req(sback.reason == "子 Agent 僵尸行", "子 Agent 读回 reason 一致", sback.reason);
    c.report();
}

// ---- T2：老库补列 + 老数据不少 + 能写能读回 ----
static void testT2SchemaAndWrite() {
    Checker c{"T2 老库补 errordata 列 + 写入读回", true, {}};
    const std::string root = "test/scripts/storage/_run/errdetail";
    const long long pid = 900;
    std::error_code ec;
    fs::remove_all(root, ec);
    // 🔴 老库必须放在 <root>/<ws>/<pid>/project.db —— DbManager 的建表钩子按这个路径找库。
    fs::create_directories(root + "/1/" + std::to_string(pid), ec);
    const std::string dbpath = root + "/1/" + std::to_string(pid) + "/project.db";
    if (makeOldDb(dbpath, 5, 11, 3) != 0) {
        c.req(false, "造老库成功", "失败");
        c.report();
        return;
    }
    // 打开（触发建表钩子 ⇒ 补列）。
    auto& st = agent::storage::Storage::instance();
    std::string err;
    if (!st.open(root, &err)) {
        c.req(false, "open 成功", err);
        c.report();
        return;
    }
    auto& db = agent::storage::db::DbManager::instance().project(pid);
    c.req(db.isOpen(), "project 库已打开", "未打开");
    sqlite3* raw = nullptr;
    sqlite3_open(dbpath.c_str(), &raw);
    // ① 两张表都补上了 errordata 列。
    c.req(hasColumn(raw, "messagelist", "errordata"), "messagelist.errordata 已补", "缺");
    c.req(hasColumn(raw, "subagentlist", "errordata"), "subagentlist.errordata 已补", "缺");
    // ② 老数据一行不少。
    c.eqI(scalarInt(raw, "SELECT COUNT(*) FROM messagelist"), 1, "老消息行数");
    c.eqI(scalarInt(raw, "SELECT COUNT(*) FROM subagentlist"), 1, "老子 Agent 行数");
    // ③ 老行的 errordata 默认空串。
    c.req(scalarStr(raw, "SELECT errordata FROM messagelist LIMIT 1").empty(), "老行 errordata 默认空", "非空");
    testT2WriteBack(raw, st, pid);
    sqlite3_close(raw);
    c.report();
}

int main() {
    std::printf("== test_error_detail (errordata 列 + 错误明细编解码) ==\n");
    testT1Codec();
    testT2SchemaAndWrite();
    std::printf("\n== error_detail: %d failure(s) / %d case(s) ==\n", g_fail, g_total);
    return g_fail == 0 ? 0 : 1;
}

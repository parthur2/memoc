// test_subagent_schema.cpp —— project.db 老库补列闸门（toolcalls.subid + subagentlist 各列）
// 需求：子 Agent 调度往 toolcalls 落 subid、往 subagentlist 落 runstatus/errormsg/file_changes/
//       msg_id/launch_kind（派生方式）/resumed_from（重开血缘）；老库缺列必须补齐且老数据一行不少。
#include <cstdio>
#include <cmath>
#include <filesystem>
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

// 老库 DDL：**当前列名**（不含本次新增的四类列）—— 模拟「已跑过列名统一迁移、但还没加子 Agent 列」的库。
static const char* kOldDdl = R"SQL(
CREATE TABLE IF NOT EXISTS conversationlist (
  conv_id        INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id     INTEGER NOT NULL,
  conversationId TEXT    NOT NULL UNIQUE,
  title          TEXT    NOT NULL DEFAULT '',
  config         TEXT    NOT NULL DEFAULT '{}',
  createtime     INTEGER NOT NULL,
  lastupdate     INTEGER NOT NULL,
  parent_id      INTEGER NOT NULL DEFAULT 0,
  is_delete      INTEGER NOT NULL DEFAULT 0,
  status         INTEGER NOT NULL DEFAULT 0 CHECK(status IN (0,1,2))
);
CREATE TABLE IF NOT EXISTS messagelist (
  msg_id         INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id     INTEGER NOT NULL,
  model_id       TEXT    NOT NULL DEFAULT '',
  agent_id       INTEGER NOT NULL DEFAULT 0,
  conv_id        INTEGER NOT NULL,
  message        TEXT    NOT NULL,
  summary        TEXT    NOT NULL DEFAULT '',
  tasksteps      TEXT    NOT NULL DEFAULT '',
  result_summary TEXT    NOT NULL DEFAULT '',
  result         TEXT    NOT NULL DEFAULT '',
  createtime     INTEGER NOT NULL,
  lastupdate     INTEGER NOT NULL,
  runstatus      INTEGER NOT NULL DEFAULT 0 CHECK(runstatus IN (0,1,2)),
  file_changes   TEXT    NOT NULL DEFAULT '[]',
  usage_tokens   INTEGER NOT NULL DEFAULT 0,
  performtk      REAL    NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS roundlist (
  round_id       INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id     INTEGER NOT NULL,
  conv_id        INTEGER NOT NULL,
  subid          INTEGER NOT NULL DEFAULT 0,
  msg_id         INTEGER NOT NULL DEFAULT 0,
  round_no       INTEGER NOT NULL DEFAULT 0,
  rtype          INTEGER NOT NULL DEFAULT 0,
  model_id       TEXT    NOT NULL DEFAULT '',
  systemmsg      TEXT    NOT NULL DEFAULT '',
  usermsg        TEXT    NOT NULL DEFAULT '',
  insert_msg     TEXT    NOT NULL DEFAULT '',
  compressed_ctx TEXT    NOT NULL DEFAULT '',
  error          TEXT    NOT NULL DEFAULT '',
  think          TEXT    NOT NULL DEFAULT '',
  content        TEXT    NOT NULL DEFAULT '',
  toolcalls      TEXT    NOT NULL DEFAULT '',
  section        TEXT    NOT NULL DEFAULT '',
  usage          TEXT    NOT NULL DEFAULT '',
  createtime     INTEGER NOT NULL,
  lastupdate     INTEGER NOT NULL,
  usage_tokens   INTEGER NOT NULL DEFAULT 0,
  performtk      REAL    NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS toolcalls (
  toolcall_id   INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id    INTEGER NOT NULL,
  conv_id       INTEGER NOT NULL,
  msg_id        INTEGER NOT NULL DEFAULT 0,
  roundid       INTEGER NOT NULL DEFAULT 0,
  tool_name     TEXT    NOT NULL DEFAULT '',
  input         TEXT    NOT NULL DEFAULT '',
  output        TEXT    NOT NULL DEFAULT '',
  createtime    INTEGER NOT NULL,
  durations_ms  INTEGER NOT NULL DEFAULT 0,
  status        TEXT    NOT NULL DEFAULT 'done' CHECK(status IN ('done','error')),
  errormsg      TEXT    NOT NULL DEFAULT ''
);
CREATE TABLE IF NOT EXISTS oplogs (
  oplog_id      INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id    INTEGER NOT NULL,
  conv_id       INTEGER NOT NULL,
  msg_id        INTEGER NOT NULL DEFAULT 0,
  roundid       INTEGER NOT NULL DEFAULT 0,
  logtype       TEXT    NOT NULL DEFAULT 'info',
  content       TEXT    NOT NULL DEFAULT '',
  createtime    INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS subagentlist (
  subid          INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id     INTEGER NOT NULL,
  modelid        INTEGER NOT NULL DEFAULT 0,
  agent_id       INTEGER NOT NULL DEFAULT 0,
  conv_id        INTEGER NOT NULL,
  title          TEXT    NOT NULL DEFAULT '',
  message        TEXT    NOT NULL,
  summary        TEXT    NOT NULL DEFAULT '',
  result         TEXT    NOT NULL DEFAULT '',
  result_summary TEXT    NOT NULL DEFAULT '',
  mtype          INTEGER NOT NULL DEFAULT 0,
  createtime     INTEGER NOT NULL,
  lastupdate     INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS messagequeuelist (
  msgqueue_id   INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id    INTEGER NOT NULL,
  conv_id       INTEGER NOT NULL,
  mid           INTEGER NOT NULL DEFAULT 0,
  msgtype       INTEGER NOT NULL DEFAULT 1,
  msgflag       INTEGER NOT NULL DEFAULT 0,
  message       TEXT    NOT NULL DEFAULT '',
  createts      INTEGER NOT NULL,
  lastupdate    INTEGER NOT NULL,
  sort          INTEGER NOT NULL DEFAULT 0
);
)SQL";

// 在老库里塞数据（会话/消息/轮次/工具/日志/子 Agent/队列 各 1 行）。
static void seedOldDb(sqlite3* db) {
    sqlite3_exec(db,
        "INSERT INTO conversationlist(conv_id,project_id,conversationId,title,config,"
        " createtime,lastupdate,parent_id,is_delete,status)"
        " VALUES(1,1,'cid-old','老会话','{}',1000,1000,0,0,0);"
        "INSERT INTO messagelist(msg_id,project_id,model_id,agent_id,conv_id,message,"
        " createtime,lastupdate) VALUES(1,1,'m',0,1,'老消息',1000,1000);"
        "INSERT INTO roundlist(round_id,project_id,conv_id,subid,msg_id,round_no,rtype,"
        " createtime,lastupdate) VALUES(1,1,1,0,1,1,0,1000,1000);"
        "INSERT INTO toolcalls(toolcall_id,project_id,conv_id,msg_id,roundid,createtime)"
        " VALUES(1,1,1,1,1,1000);"
        "INSERT INTO oplogs(oplog_id,project_id,conv_id,msg_id,roundid,createtime)"
        " VALUES(1,1,1,1,1,1000);"
        "INSERT INTO subagentlist(subid,project_id,modelid,agent_id,conv_id,title,message,"
        " createtime,lastupdate) VALUES(1,1,0,0,1,'老子Agent','老任务书',1000,1000);"
        "INSERT INTO messagequeuelist(msgqueue_id,project_id,conv_id,mid,msgtype,msgflag,"
        " message,createts,lastupdate,sort) VALUES(1,1,1,0,1,0,'老队列',1000,1000,0);",
        nullptr, nullptr, nullptr);
}

// 查某列是否存在（PRAGMA table_info）。
static bool hasColumn(sqlite3* db, const char* table, const char* col) {
    const std::string sql = std::string("PRAGMA table_info(") + table + ")";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return false;
    }
    bool found = false;
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char* name = reinterpret_cast<const char*>(sqlite3_column_text(st, 1));
        if (name && std::string(name) == col) { found = true; break; }
    }
    sqlite3_finalize(st);
    return found;
}

// 取某表的行数。
static long long countRows(sqlite3* db, const char* table) {
    const std::string sql = std::string("SELECT COUNT(*) FROM ") + table;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return -1;
    }
    long long n = -1;
    if (sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return n;
}

// 取某表某列某行的整数值（没有该行/列 ⇒ 返回 -1）。
static long long scalarInt(sqlite3* db, const std::string& sql) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return -1;
    }
    long long n = -1;
    if (sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return n;
}

// 造一个缺新列的老库；返回库文件路径（失败返回空串）。
static std::string buildOldDb(const std::string& root) {
    const std::string pdir = root + "/1/1";
    fs::create_directories(fs::path(pdir));
    const std::string dbPath = pdir + "/project.db";
    sqlite3* raw = nullptr;
    if (sqlite3_open(dbPath.c_str(), &raw) != SQLITE_OK) {
        std::printf("FAIL 建老库\n");
        if (raw) sqlite3_close(raw);
        return std::string();
    }
    sqlite3_exec(raw, kOldDdl, nullptr, nullptr, nullptr);
    seedOldDb(raw);
    sqlite3_close(raw);
    std::printf("step: 老库已建（缺 toolcalls.subid 与 subagentlist 四列）\n");
    std::fflush(stdout);
    return dbPath;
}

// 打开 Storage 并触发 project 库迁移；成功返回 true。
static bool openAndMigrate(const std::string& root) {
    std::string err;
    auto& st = agent::storage::Storage::instance();
    if (!st.open(root, &err)) {
        std::printf("FAIL Storage::open — %s\n", err.c_str());
        return false;
    }
    auto& db = agent::storage::db::DbManager::instance().project(1);
    if (!db.isOpen()) {
        std::printf("FAIL 打开 project 库\n");
        return false;
    }
    std::printf("step: Storage::open ok（project 库已补列）\n");
    std::fflush(stdout);
    return true;
}

// T1：新列都已补上（toolcalls.subid + toolcalls.tag + subagentlist 四列）。
static void test_t1_new_columns(sqlite3* db, Checker& c) {
    c.req(hasColumn(db, "toolcalls", "subid"), "toolcalls.subid 存在", "缺");
    c.req(hasColumn(db, "toolcalls", "tag"), "toolcalls.tag 存在", "缺");
    c.req(hasColumn(db, "subagentlist", "runstatus"), "subagentlist.runstatus 存在", "缺");
    c.req(hasColumn(db, "subagentlist", "errormsg"), "subagentlist.errormsg 存在", "缺");
    c.req(hasColumn(db, "subagentlist", "file_changes"), "subagentlist.file_changes 存在", "缺");
    c.req(hasColumn(db, "subagentlist", "msg_id"), "subagentlist.msg_id 存在", "缺");
    c.req(hasColumn(db, "subagentlist", "usage_tokens"), "subagentlist.usage_tokens 存在", "缺");
    c.req(hasColumn(db, "subagentlist", "performtk"), "subagentlist.performtk 存在", "缺");
    c.req(hasColumn(db, "subagentlist", "tasksteps"), "subagentlist.tasksteps 存在", "缺");
    c.req(hasColumn(db, "subagentlist", "launch_kind"), "subagentlist.launch_kind 存在", "缺");
    c.req(hasColumn(db, "subagentlist", "resumed_from"), "subagentlist.resumed_from 存在", "缺");
}

// T2：老数据一行不少（补列不能丢数据）。
static void test_t2_old_rows_kept(sqlite3* db, Checker& c) {
    const char* tables[] = {"conversationlist", "messagelist", "roundlist", "toolcalls",
                            "oplogs", "subagentlist", "messagequeuelist"};
    for (const char* t : tables) {
        const long long n = countRows(db, t);
        c.req(n == 1, std::string(t) + " 保留 1 行", std::to_string(n));
    }
}

// T3：新列的默认值正确（老行 subid=0 / runstatus=0 / errormsg 空 / file_changes 空 / msg_id=0）。
static void test_t3_default_values(sqlite3* db, Checker& c) {
    const long long subid = scalarInt(db, "SELECT subid FROM toolcalls WHERE toolcall_id=1");
    c.req(subid == 0, "老工具行的 subid=0（主会话）", std::to_string(subid));
    const long long tg = scalarInt(db, "SELECT length(tag) FROM toolcalls WHERE toolcall_id=1");
    c.req(tg == 0, "老工具行的 tag 为空串（历史行不编标签）", std::to_string(tg));
    const long long rs = scalarInt(db, "SELECT runstatus FROM subagentlist WHERE subid=1");
    c.req(rs == 0, "老子 Agent 行的 runstatus=0（已创建）", std::to_string(rs));
    const long long em = scalarInt(db, "SELECT length(errormsg) FROM subagentlist WHERE subid=1");
    c.req(em == 0, "老子 Agent 行的 errormsg 为空", std::to_string(em));
    const long long fc = scalarInt(db, "SELECT length(file_changes) FROM subagentlist WHERE subid=1");
    c.req(fc == 0, "老子 Agent 行的 file_changes 为空", std::to_string(fc));
    const long long mi = scalarInt(db, "SELECT msg_id FROM subagentlist WHERE subid=1");
    c.req(mi == 0, "老子 Agent 行的 msg_id=0（未归属到消息）", std::to_string(mi));
    const long long ut = scalarInt(db, "SELECT usage_tokens FROM subagentlist WHERE subid=1");
    c.req(ut == 0, "老子 Agent 行的 usage_tokens=0（没有用量）", std::to_string(ut));
    const long long pt = scalarInt(db, "SELECT length(tasksteps) FROM subagentlist WHERE subid=1");
    c.req(pt == 0, "老子 Agent 行的 tasksteps 为空", std::to_string(pt));
    const long long lk = scalarInt(db, "SELECT launch_kind FROM subagentlist WHERE subid=1");
    c.req(lk == 0, "老子 Agent 行的 launch_kind=0（未知 ⇒ 读侧反推）", std::to_string(lk));
    const long long rf = scalarInt(db, "SELECT resumed_from FROM subagentlist WHERE subid=1");
    c.req(rf == 0, "老子 Agent 行的 resumed_from=0（不是重开出来的）", std::to_string(rf));
}

// T4：runstatus 的 CHECK 约束生效（0..4 之外写不进去）。
static void test_t4_runstatus_check(sqlite3* db, Checker& c) {
    char* e = nullptr;
    sqlite3_exec(db, "INSERT INTO subagentlist(project_id,conv_id,title,message,createtime,"
                     "lastupdate,runstatus) VALUES(1,1,'t','m',1,1,9);",
                 nullptr, nullptr, &e);
    const bool rejected = (e != nullptr);
    if (e) sqlite3_free(e);
    c.req(rejected, "runstatus=9 被 CHECK 拒绝", "写进去了");
    const long long n = countRows(db, "subagentlist");
    c.req(n == 1, "非法行没落库（仍 1 行）", std::to_string(n));
}

// T5：写入链路 —— 建一条**带 msg_id** 的子 Agent 行，读回 msg_id 一致（真的落库了，不是只补了列）。
static void test_t5_msgid_persist(Checker& c) {
    std::string err;
    auto& st = agent::storage::Storage::instance();
    const long long sub = st.subagents(1).create(1, 1, 77, 3, 9, 2, 0, "带归属的子Agent", "任务书", &err);
    c.req(sub > 0, "带 msg_id 的子 Agent 行建成功", err);
    agent::storage::model::entity::SubAgentRow row;
    c.req(st.subagents(1).get(1, sub, &row, &err), "读回该子 Agent 行", err);
    c.req(row.msg_id == 77, "读回的 msg_id = 77", std::to_string(row.msg_id));
    c.req(row.title == "带归属的子Agent", "读回的标题一致", row.title);
    auto byMsg = st.subagents(1).listByMsg(1, 1, 77, &err);
    c.req(byMsg.size() == 1, "listByMsg(77) 只回这 1 条", std::to_string(byMsg.size()));
    auto all = st.subagents(1).listBy(1, 1, &err);
    c.req(all.size() == 2, "listBy 回全部 2 条（老的 + 新的）", std::to_string(all.size()));
}

// T6：消息级用量汇总（主会话各轮 + 该消息派生的子 Agent；失败子 Agent 的 token 单独记账）。
static void test_t6_message_usage(sqlite3* db, Checker& c) {
    std::string err;
    auto& st = agent::storage::Storage::instance();
    const long long msg = st.messages(1).append(1, 1, "cid-old", 1, "user", "汇总用消息", "", "m", &err);
    c.req(msg > 0, "消息行建成功", err);
    st.rounds(1).ensure(1, 1, 10, 0, msg, "m", "sys", "ctx1", &err);
    st.rounds(1).updateLLM(1, 1, 0, 10, "sys", "ctx1", 1000, 20.0, &err);
    st.rounds(1).ensure(1, 1, 11, 0, msg, "m", "sys", "ctx2", &err);
    st.rounds(1).updateLLM(1, 1, 0, 11, "sys", "ctx2", 2000, 40.0, &err);
    const long long sub = st.subagents(1).create(1, 1, msg, 3, 9, 2, 0, "汇总用子Agent", "任务书", &err);
    st.subagents(1).setUsage(1, sub, 3000, 60.0, "<section tp=tasksteps></section>", &err);
    const long long bad = st.subagents(1).create(1, 1, msg, 3, 9, 1, 0, "失败的子Agent", "任务书", &err);
    st.subagents(1).setUsage(1, bad, 500, 10.0, "", &err);
    st.subagents(1).setState(1, bad, 3, "失败", &err);
    agent::storage::model::entity::MessageUsage u;
    c.req(st.messages(1).recalcUsage(1, 1, msg, &u, &err), "recalcUsage 成功", err);
    c.req(u.main_tokens == 3000, "主会话 token = 3000", std::to_string(u.main_tokens));
    c.req(u.sub_tokens == 3500, "子 Agent token = 3500", std::to_string(u.sub_tokens));
    c.req(u.total_tokens == 6500, "消息总 token = 6500", std::to_string(u.total_tokens));
    c.req(u.failed_tokens == 500, "失败子 Agent 烧掉 500", std::to_string(u.failed_tokens));
    c.req(std::abs(u.performtk - 32.5) < 0.01, "平均速度 = 32.5（20/40/60/10）", std::to_string(u.performtk));
    agent::storage::model::entity::MessageRow row;
    c.req(st.messages(1).get(1, msg, &row, &err), "读回消息行", err);
    const long long stored = scalarInt(db, "SELECT usage_tokens FROM messagelist WHERE msg_id=" +
                                             std::to_string(msg));
    c.req(stored == 6500, "messagelist.usage_tokens 落库 = 6500", std::to_string(stored));
    agent::storage::model::entity::SubAgentRow srow;
    c.req(st.subagents(1).get(1, sub, &srow, &err), "读回子 Agent 行", err);
    c.req(srow.usage_tokens == 3000, "subagentlist.usage_tokens 落库 = 3000", std::to_string(srow.usage_tokens));
    c.req(std::abs(srow.performtk - 60.0) < 0.01, "subagentlist.performtk 落库 = 60", std::to_string(srow.performtk));
}

// T7：派生方式与重开血缘落库 + 反查（resumed_from 反查走索引 subagentlist(conv_id, resumed_from)）。
static void test_t7_launch_and_resume(Checker& c) {
    std::string err;
    auto& st = agent::storage::Storage::instance();
    const long long base = st.subagents(1).create(1, 1, 88, 3, 9, 2, 0, "原始并行子Agent", "任务书", &err);
    c.req(base > 0, "原始并行子 Agent 行建成功", err);
    const long long reopened = st.subagents(1).create(1, 1, 88, 3, 9, 2, base, "重开的子Agent", "任务书", &err);
    c.req(reopened > 0, "重开出来的子 Agent 行建成功", err);
    agent::storage::model::entity::SubAgentRow row;
    c.req(st.subagents(1).get(1, reopened, &row, &err), "读回重开行", err);
    c.req(row.launch_kind == 2, "读回的 launch_kind=2（并行）", std::to_string(row.launch_kind));
    c.req(row.resumed_from == base, "读回的 resumed_from=原始行 subid", std::to_string(row.resumed_from));
    auto kids = st.subagents(1).listResumedFrom(1, 1, base, &err);
    c.req(kids.size() == 1, "listResumedFrom 反查到 1 行", std::to_string(kids.size()));
    c.req(!kids.empty() && kids[0].subid == reopened, "反查到的就是重开行",
          kids.empty() ? "空" : std::to_string(kids[0].subid));
    c.req(st.subagents(1).setResumedFrom(1, reopened, 0, &err), "setResumedFrom 写成功", err);
    c.req(st.subagents(1).get(1, reopened, &row, &err), "改完再读回重开行", err);
    c.req(row.resumed_from == 0, "setResumedFrom 后 resumed_from=0", std::to_string(row.resumed_from));
}

int main() {
    std::printf("== test_subagent_schema（project.db 老库补列）==\n");
    fs::path tmp = fs::temp_directory_path() / "memoc_subagent_schema_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const std::string root = tmp.string();

    const std::string dbPath = buildOldDb(root);
    if (dbPath.empty()) return 1;
    if (!openAndMigrate(root)) return 1;

    sqlite3* v = nullptr;
    sqlite3_open(dbPath.c_str(), &v);
    { Checker c{"T1 新列已补齐", true, {}}; test_t1_new_columns(v, c); c.report(); }
    { Checker c{"T2 老数据一行不少", true, {}}; test_t2_old_rows_kept(v, c); c.report(); }
    { Checker c{"T3 新列默认值正确", true, {}}; test_t3_default_values(v, c); c.report(); }
    { Checker c{"T4 runstatus CHECK 生效", true, {}}; test_t4_runstatus_check(v, c); c.report(); }
    { Checker c{"T5 msg_id 正常落库", true, {}}; test_t5_msgid_persist(c); c.report(); }
    { Checker c{"T6 消息级用量汇总（主 + 子 Agent）", true, {}}; test_t6_message_usage(v, c); c.report(); }
    { Checker c{"T7 派生方式与重开血缘落库", true, {}}; test_t7_launch_and_resume(c); c.report(); }
    sqlite3_close(v);

    std::printf("---- 通过 %d / 失败 %d ----\n", g_total - g_fail, g_fail);
    return g_fail == 0 ? 0 : 1;
}

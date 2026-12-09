// test_schema_rename_migration.cpp —— 「老库列名统一」的迁移闸门
// 需求：project.db 全库列名统一成「表名_字段名」风格，且**老库数据必须完整保留**。
// 🔴 守的是最容易翻车处：若用「删列+加列」迁移，老行的新列全是默认值 ⇒ 历史数据全废。
#include <cstdio>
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

// 老库的 DDL（**旧列名**：id / convId / messageId）—— 用**完整的老 schema**（含 is_delete 等列），
// 因为真实的老库就是这套结构；本测试只关心「改名不改数据」。
static const char* kOldDdl = R"SQL(
CREATE TABLE IF NOT EXISTS conversationlist (
  id             INTEGER PRIMARY KEY AUTOINCREMENT,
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
  id             INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id     INTEGER NOT NULL,
  model_id       TEXT    NOT NULL DEFAULT '',
  agent_id       INTEGER NOT NULL DEFAULT 0,
  convId         INTEGER NOT NULL,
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
  id           INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id   INTEGER NOT NULL,
  convId       INTEGER NOT NULL,
  subid        INTEGER NOT NULL DEFAULT 0,
  messageId    INTEGER NOT NULL DEFAULT 0,
  round_no     INTEGER NOT NULL DEFAULT 0,
  rtype        INTEGER NOT NULL DEFAULT 0,
  model_id     TEXT    NOT NULL DEFAULT '',
  systemmsg    TEXT    NOT NULL DEFAULT '',
  usermsg      TEXT    NOT NULL DEFAULT '',
  insert_msg   TEXT    NOT NULL DEFAULT '',
  compressed_ctx TEXT  NOT NULL DEFAULT '',
  error         TEXT    NOT NULL DEFAULT '',
  think        TEXT    NOT NULL DEFAULT '',
  content      TEXT    NOT NULL DEFAULT '',
  toolcalls    TEXT    NOT NULL DEFAULT '',
  section      TEXT    NOT NULL DEFAULT '',
  usage        TEXT    NOT NULL DEFAULT '',
  createtime   INTEGER NOT NULL,
  lastupdate   INTEGER NOT NULL,
  usage_tokens INTEGER NOT NULL DEFAULT 0,
  performtk    REAL    NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS toolcalls (
  id           INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id   INTEGER NOT NULL,
  convId       INTEGER NOT NULL,
  messageId    INTEGER NOT NULL DEFAULT 0,
  roundid      INTEGER NOT NULL DEFAULT 0,
  tool_name    TEXT    NOT NULL DEFAULT '',
  input        TEXT    NOT NULL DEFAULT '',
  output       TEXT    NOT NULL DEFAULT '',
  createtime   INTEGER NOT NULL,
  durations_ms INTEGER NOT NULL DEFAULT 0,
  status       TEXT    NOT NULL DEFAULT 'done' CHECK(status IN ('done','error')),
  errormsg     TEXT    NOT NULL DEFAULT ''
);
CREATE TABLE IF NOT EXISTS oplogs (
  id           INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id   INTEGER NOT NULL,
  convId       INTEGER NOT NULL,
  messageId    INTEGER NOT NULL DEFAULT 0,
  roundid      INTEGER NOT NULL DEFAULT 0,
  logtype      TEXT    NOT NULL DEFAULT 'info',
  content      TEXT    NOT NULL DEFAULT '',
  createtime   INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS messagequeuelist (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id  INTEGER NOT NULL,
  convId      INTEGER NOT NULL,
  mid         INTEGER NOT NULL DEFAULT 0,
  msgtype     INTEGER NOT NULL DEFAULT 1,
  msgflag     INTEGER NOT NULL DEFAULT 0,
  message     TEXT    NOT NULL DEFAULT '',
  createts    INTEGER NOT NULL,
  lastupdate  INTEGER NOT NULL,
  sort        INTEGER NOT NULL DEFAULT 0
);
)SQL";

// 在老库里塞数据（会话 1 条 + 消息 1 条 + 轮次 1 条 + 工具 1 条 + 日志 1 条 + 队列 1 条）。
static void seedOldDb(sqlite3* db) {
    char* e = nullptr;
    sqlite3_exec(db,
        "INSERT INTO conversationlist(id,project_id,conversationId,title,config,"
        " createtime,lastupdate,parent_id,is_delete,status)"
        " VALUES(1,1,'cid-old','老会话','{}',1000,1000,0,0,0);"
        "INSERT INTO messagelist(id,project_id,model_id,agent_id,convId,message,"
        " createtime,lastupdate) VALUES(1,1,'m',0,1,'老消息',1000,1000);"
        "INSERT INTO roundlist(id,project_id,convId,subid,messageId,round_no,rtype,"
        " createtime,lastupdate) VALUES(1,1,1,0,1,1,0,1000,1000);"
        "INSERT INTO toolcalls(id,project_id,convId,messageId,roundid,createtime)"
        " VALUES(1,1,1,1,1,1000);"
        "INSERT INTO oplogs(id,project_id,convId,messageId,roundid,createtime)"
        " VALUES(1,1,1,1,1,1000);"
        "INSERT INTO messagequeuelist(id,project_id,convId,mid,msgtype,msgflag,message,"
        " createts,lastupdate,sort) VALUES(1,1,1,0,1,0,'老队列',1000,1000,0);",
        nullptr, nullptr, &e);
    if (e) {
        std::printf("FAIL seed — %s\n", e);
        std::fflush(stdout);
        sqlite3_free(e);
    }
}

// 查某列是否存在（PRAGMA table_info）。
static bool hasColumn(sqlite3* db, const char* table, const char* col) {
    std::string sql = std::string("PRAGMA table_info(") + table + ")";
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
    std::string sql = std::string("SELECT COUNT(*) FROM ") + table;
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

// 用例 1：老库打开后列名全部改成新口径（且旧列名不再存在）。
static void test_t1_columns_renamed(sqlite3* db, Checker& c) {
    struct Item { const char* table; const char* old_col; const char* new_col; };
    const Item items[] = {
        {"conversationlist", "id", "conv_id"},
        {"messagelist", "id", "msg_id"},
        {"messagelist", "convId", "conv_id"},
        {"roundlist", "id", "round_id"},
        {"roundlist", "convId", "conv_id"},
        {"roundlist", "messageId", "msg_id"},
        {"toolcalls", "id", "toolcall_id"},
        {"toolcalls", "convId", "conv_id"},
        {"toolcalls", "messageId", "msg_id"},
        {"oplogs", "id", "oplog_id"},
        {"oplogs", "convId", "conv_id"},
        {"oplogs", "messageId", "msg_id"},
        {"messagequeuelist", "id", "msgqueue_id"},
        {"messagequeuelist", "convId", "conv_id"},
    };
    for (const auto& it : items) {
        c.req(hasColumn(db, it.table, it.new_col),
              std::string(it.table) + "." + it.new_col + " 存在", "缺");
        c.req(!hasColumn(db, it.table, it.old_col),
              std::string(it.table) + "." + it.old_col + " 已消失", "还在");
    }
}

// 用例 2：老数据一行不少（迁移不能丢数据）。
static void test_t2_data_preserved(sqlite3* db, Checker& c) {
    const char* tables[] = {"conversationlist", "messagelist", "roundlist",
                            "toolcalls", "oplogs", "messagequeuelist"};
    for (const char* t : tables) {
        const long long n = countRows(db, t);
        c.req(n == 1, std::string(t) + " 保留 1 行", std::to_string(n));
    }
}

// 用例 3：老数据的**内容**没变（不是只保住了行数）。
static void test_t3_content_preserved(sqlite3* db, Checker& c) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT message FROM messagelist WHERE msg_id=1", -1, &st, nullptr)
        != SQLITE_OK) {
        c.req(false, "查 messagelist", "prepare 失败");
        if (st) sqlite3_finalize(st);
        return;
    }
    std::string msg;
    if (sqlite3_step(st) == SQLITE_ROW) {
        msg = reinterpret_cast<const char*>(sqlite3_column_text(st, 0));
    }
    sqlite3_finalize(st);
    c.req(msg == "老消息", "messagelist.message 内容不变", msg);
}

// 用例 4：迁移后能继续写入（自增主键仍工作）。
static void test_t4_insert_after_migration(sqlite3* db, Checker& c) {
    sqlite3_exec(db,
        "INSERT INTO conversationlist(conv_id,project_id,conversationId,title,config,"
        " createtime,lastupdate,parent_id,is_delete,status)"
        " VALUES(2,1,'cid-new','新会话','{}',2000,2000,0,0,0);",
        nullptr, nullptr, nullptr);
    const long long n = countRows(db, "conversationlist");
    c.req(n == 2, "新会话写入后共 2 行", std::to_string(n));
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT title FROM conversationlist WHERE conv_id=2", -1, &st, nullptr)
        != SQLITE_OK) {
        c.req(false, "查新会话", "prepare 失败");
        if (st) sqlite3_finalize(st);
        return;
    }
    std::string title;
    if (sqlite3_step(st) == SQLITE_ROW) {
        title = reinterpret_cast<const char*>(sqlite3_column_text(st, 0));
    }
    sqlite3_finalize(st);
    c.req(title == "新会话", "新会话内容正确", title);
}

// 造一个**旧列名**的老库并塞入数据；返回库文件路径（失败返回空串）。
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
    sqlite3_stmt* st = nullptr;
    long long n = -1;
    if (sqlite3_prepare_v2(raw, "SELECT COUNT(*) FROM conversationlist", -1, &st, nullptr)
        == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
        n = sqlite3_column_int64(st, 0);
    }
    if (st) sqlite3_finalize(st);
    sqlite3_close(raw);
    std::printf("step: 老库已建（conversationlist 行数=%lld）\n", n);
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
    std::printf("step: Storage::open ok\n");
    std::fflush(stdout);
    try {
        auto& db = agent::storage::db::DbManager::instance().project(1);
        std::printf("step: project(1) ok, isOpen=%d\n", db.isOpen() ? 1 : 0);
        std::fflush(stdout);
        if (!db.isOpen()) {
            std::printf("FAIL 打开 project 库\n");
            return false;
        }
    } catch (const std::exception& e) {
        std::printf("FAIL DbManager::project 抛异常: %s\n", e.what());
        std::fflush(stdout);
        return false;
    }
    return true;
}

int main() {
    std::printf("== test_schema_rename_migration（老库列名迁移）==\n");
    std::fflush(stdout);
    fs::path tmp = fs::temp_directory_path() / "memoc_schema_rename_migration_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const std::string root = tmp.string();
    std::printf("step: root=%s\n", root.c_str());
    std::fflush(stdout);

    // 先造老库（列名是旧的），再让 Storage 打开 ⇒ 触发迁移。
    const std::string dbPath = buildOldDb(root);
    if (dbPath.empty()) return 1;
    if (!openAndMigrate(root)) return 1;

    sqlite3* v = nullptr;
    sqlite3_open(dbPath.c_str(), &v);

    {
        Checker c{"T1 列名已统一成新口径", true, {}};
        test_t1_columns_renamed(v, c);
        c.report();
    }
    {
        Checker c{"T2 老数据一行不少", true, {}};
        test_t2_data_preserved(v, c);
        c.report();
    }
    {
        Checker c{"T3 老数据内容不变", true, {}};
        test_t3_content_preserved(v, c);
        c.report();
    }
    {
        Checker c{"T4 迁移后能继续写入", true, {}};
        test_t4_insert_after_migration(v, c);
        c.report();
    }
    sqlite3_close(v);

    std::printf("---- 通过 %d / 失败 %d ----\n", g_total - g_fail, g_fail);
    return g_fail == 0 ? 0 : 1;
}

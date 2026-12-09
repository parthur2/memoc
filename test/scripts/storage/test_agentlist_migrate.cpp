// test_agentlist_migrate.cpp —— registry.db 老库迁移闸门（agentlist 补列 + default→worker 改名）
// 需求：老库的 agentlist 没有 is_subagent 列、且有 agent_name='default' 的行；
//       升级后必须补列、把它改名成 'worker'（**agent_id 不变** ⇒ 历史归属不丢）并置 is_subagent=1。
#include <cstdio>
#include <filesystem>
#include <string>

#include <sqlite3.h>

#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/agent/agent_store.h"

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

// 老库的 agentlist 表（**没有** is_subagent 列）。
static const char* kOldAgentlistDdl = R"SQL(
CREATE TABLE IF NOT EXISTS agentlist (
  agent_id     INTEGER PRIMARY KEY AUTOINCREMENT,
  agent_name   TEXT    NOT NULL UNIQUE,
  display_name TEXT    NOT NULL DEFAULT ''
);
INSERT INTO agentlist(agent_id, agent_name, display_name)
  VALUES(7, 'default', '默认助手');
INSERT INTO agentlist(agent_id, agent_name, display_name)
  VALUES(9, 'compress', 'compress');
)SQL";

// 造一个老 registry.db；返回库文件路径（失败返回空串）。
static std::string buildOldRegistry(const std::string& root) {
    fs::create_directories(fs::path(root));
    const std::string dbPath = root + "/registry.db";
    sqlite3* raw = nullptr;
    if (sqlite3_open(dbPath.c_str(), &raw) != SQLITE_OK) {
        std::printf("FAIL 建老 registry.db\n");
        if (raw) sqlite3_close(raw);
        return std::string();
    }
    sqlite3_exec(raw, kOldAgentlistDdl, nullptr, nullptr, nullptr);
    sqlite3_close(raw);
    std::printf("step: 老 registry.db 已建（agentlist 无 is_subagent 列，default 行 id=7）\n");
    std::fflush(stdout);
    return dbPath;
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

// 按 agent_name 取 agent_id（没有该行 ⇒ -1）。
static long long idByName(sqlite3* db, const std::string& name) {
    sqlite3_stmt* st = nullptr;
    const std::string sql = "SELECT agent_id FROM agentlist WHERE agent_name=?";
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return -1;
    }
    sqlite3_bind_text(st, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    long long id = -1;
    if (sqlite3_step(st) == SQLITE_ROW) id = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return id;
}

// 取某行的 is_subagent 值（没有该行 ⇒ -1）。
static long long subFlagOf(sqlite3* db, const std::string& name) {
    sqlite3_stmt* st = nullptr;
    const std::string sql = "SELECT is_subagent FROM agentlist WHERE agent_name=?";
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return -1;
    }
    sqlite3_bind_text(st, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    long long v = -1;
    if (sqlite3_step(st) == SQLITE_ROW) v = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return v;
}

// T1：老库打开后 is_subagent 列已补上。
static void test_t1_column_added(sqlite3* db, Checker& c) {
    c.req(hasColumn(db, "agentlist", "is_subagent"), "agentlist.is_subagent 存在", "缺");
}

// T2：'default' 已改名 'worker'，且 agent_id 保持不变（历史会话归属靠它）。
static void test_t2_renamed_keeps_id(sqlite3* db, Checker& c) {
    const long long worker = idByName(db, "worker");
    c.req(worker == 7, "worker 行的 agent_id 仍是 7", std::to_string(worker));
    c.req(idByName(db, "default") == -1, "default 行已消失", std::to_string(idByName(db, "default")));
}

// T3：'worker' 的 is_subagent=1；其余 agent（compress）保持 0。
static void test_t3_flags(sqlite3* db, Checker& c) {
    c.req(subFlagOf(db, "worker") == 1, "worker.is_subagent=1", std::to_string(subFlagOf(db, "worker")));
    c.req(subFlagOf(db, "compress") == 0, "compress.is_subagent=0", std::to_string(subFlagOf(db, "compress")));
}

// T4：迁移幂等 —— 再跑一次不报错、数据不变。
static void test_t4_idempotent(agent::storage::product::AgentStore& agents, sqlite3* db,
                               Checker& c) {
    std::string err;
    const bool ok = agents.migrateSubAgent(&err);
    c.req(ok, "重复迁移不报错", err);
    c.req(idByName(db, "worker") == 7, "worker.agent_id 仍为 7", std::to_string(idByName(db, "worker")));
    c.req(subFlagOf(db, "worker") == 1, "worker.is_subagent 仍为 1", std::to_string(subFlagOf(db, "worker")));
    c.req(subFlagOf(db, "compress") == 0, "compress.is_subagent 仍为 0", std::to_string(subFlagOf(db, "compress")));
}

// T5：已存在 'worker' 行时不改名 —— 'default' 行保留原 id 且 is_subagent 保持 0。
static void test_t5_worker_exists_no_rename(sqlite3* db, Checker& c) {
    sqlite3_exec(db, "UPDATE agentlist SET agent_name='default', is_subagent=0"
                     " WHERE agent_name='worker';"
                     "INSERT INTO agentlist(agent_id, agent_name, display_name)"
                     " VALUES(11, 'worker', 'worker');",
                 nullptr, nullptr, nullptr);
    const long long legacy = idByName(db, "default");
    c.req(legacy == 7, "构造后 default 行 id=7", std::to_string(legacy));
}

// T6：listSubAgents 只返回 is_subagent=1 的行。
static void test_t6_list_sub_agents(agent::storage::product::AgentStore& agents, Checker& c) {
    std::string err;
    const auto rows = agents.listSubAgents(&err);
    bool onlyWorker = !rows.empty();
    for (const auto& r : rows) {
        if (r.agent_name != "worker" || r.is_subagent != 1) onlyWorker = false;
    }
    c.req(onlyWorker, "listSubAgents 只含 worker（is_subagent=1）",
          std::to_string(static_cast<long long>(rows.size())));
}

int main() {
    std::printf("== test_agentlist_migrate（registry 老库迁移）==\n");
    fs::path tmp = fs::temp_directory_path() / "memoc_agentlist_migrate_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const std::string root = tmp.string();

    const std::string dbPath = buildOldRegistry(root);
    if (dbPath.empty()) return 1;

    std::string err;
    auto& st = agent::storage::Storage::instance();
    if (!st.open(root, &err)) {
        std::printf("FAIL Storage::open — %s\n", err.c_str());
        return 1;
    }
    auto& agents = st.agents();
    std::printf("step: Storage::open ok（老库已升级）\n");
    std::fflush(stdout);

    sqlite3* v = nullptr;
    sqlite3_open(dbPath.c_str(), &v);
    { Checker c{"T1 is_subagent 列已补", true, {}}; test_t1_column_added(v, c); c.report(); }
    { Checker c{"T2 default→worker 改名且 id 不变", true, {}}; test_t2_renamed_keeps_id(v, c); c.report(); }
    { Checker c{"T3 worker=1 / 其余=0", true, {}}; test_t3_flags(v, c); c.report(); }
    { Checker c{"T4 迁移幂等", true, {}}; test_t4_idempotent(agents, v, c); c.report(); }
    { Checker c{"T5 构造：已有 worker 行", true, {}}; test_t5_worker_exists_no_rename(v, c); c.report(); }

    {
        Checker c{"T6 已有 worker ⇒ 不改 default 行", true, {}};
        std::string e2;
        agents.migrateSubAgent(&e2);
        c.req(idByName(v, "default") == 7, "default 行没被改名（id 仍 7）",
              std::to_string(idByName(v, "default")));
        c.req(subFlagOf(v, "default") == 0, "default 行 is_subagent 保持 0",
              std::to_string(subFlagOf(v, "default")));
        c.req(subFlagOf(v, "worker") == 1, "worker 行 is_subagent=1",
              std::to_string(subFlagOf(v, "worker")));
        c.report();
    }
    { Checker c{"T7 listSubAgents 只返 is_subagent=1", true, {}}; test_t6_list_sub_agents(agents, c); c.report(); }
    sqlite3_close(v);

    std::printf("---- 通过 %d / 失败 %d ----\n", g_total - g_fail, g_fail);
    return g_fail == 0 ? 0 : 1;
}

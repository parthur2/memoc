// test_round_persister_with_subid.cpp —— RoundPersister subid/messageId overload 单测
// 覆盖:Worker-6 接入 RoundStore::ensure(subid, messageId) 后透传正确,
//       不再 hardcode 0(子 agent round 独立)。
#include <cstdio>
#include <filesystem>
#include <string>

#include <sqlite3.h>

#include "infra/entity/context.h"
#include "infra/entity/round.h"

#include "storage/product/bridge/agent_api/round_persister.h"
#include "storage/product/bridge/event_sink/storage_event_sink.h"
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

static void mkProjectDbDdl(const std::string& path) {
    sqlite3* pdb = nullptr;
    sqlite3_open(path.c_str(), &pdb);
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
        " usage_tokens INTEGER NOT NULL DEFAULT 0, performtk REAL NOT NULL DEFAULT 0);"
        "CREATE TABLE IF NOT EXISTS toolcalls ("
        " toolcall_id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL,"
        " conv_id INTEGER NOT NULL, roundid INTEGER NOT NULL DEFAULT 0,"
        " msg_id INTEGER NOT NULL DEFAULT 0,"
        " tool_name TEXT NOT NULL DEFAULT '', input TEXT NOT NULL DEFAULT '',"
        " output TEXT NOT NULL DEFAULT '', createtime INTEGER NOT NULL,"
        " durations_ms INTEGER NOT NULL DEFAULT 0,"
        " status TEXT NOT NULL DEFAULT 'done', errormsg TEXT NOT NULL DEFAULT '');"
        "CREATE TABLE IF NOT EXISTS messagelist ("
        " msg_id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL,"
        " model_id TEXT NOT NULL DEFAULT '', agent_id INTEGER NOT NULL DEFAULT 0,"
        " conv_id INTEGER NOT NULL, message TEXT NOT NULL,"
        " summary TEXT NOT NULL DEFAULT '', tasksteps TEXT NOT NULL DEFAULT '',"
        " result_summary TEXT NOT NULL DEFAULT '', result TEXT NOT NULL DEFAULT '',"
        " createtime INTEGER NOT NULL, lastupdate INTEGER NOT NULL,"
        " runstatus INTEGER NOT NULL DEFAULT 0,"
        " file_changes TEXT NOT NULL DEFAULT '[]',"
        " usage_tokens INTEGER NOT NULL DEFAULT 0, performtk REAL NOT NULL DEFAULT 0);";
    char* errm = nullptr;
    sqlite3_exec(pdb, ddl, nullptr, nullptr, &errm);
    if (errm) { std::printf("DDL err: %s\n", errm); sqlite3_free(errm); }
    sqlite3_close(pdb);
}

using agent::storage::Storage;
using agent::storage::product::bridge::RoundPersister;
using agent::storage::product::bridge::StorageEventSink;

static Storage& st = Storage::instance();
static long long pid = 0;
static std::string err;

// 上下文:同一 convId,subid 不同
// ctx.message_id 行尾注释「初始 ctx.message_id」按 R4 规则上移到函数说明
static agent::infra::AgentContext mkCtx(long long pid) {
    agent::infra::AgentContext ctx;
    ctx.project_id = pid;
    ctx.conversation_id = 700;
    ctx.round_id = 1;
    ctx.message_id = 42;
    ctx.llm.model = "gpt-x";
    return ctx;
}
// 构造 round 快照(gpt-x / assistant)
static agent::infra::Round mkSnap() {
    agent::infra::Round snap;
    snap.round_id = 1;
    snap.model_id = "gpt-x";
    snap.system_msg = "You are X";
    snap.user_msg = "Hi";
    snap.assistant.role = agent::infra::MessageRole::Assistant;
    snap.assistant.content = "hello";
    snap.assistant.thinking = "...";
    return snap;
}
// T1:子 agent round(subid=5,messageId=99)落库
static void test_t1_sub_agent_round(RoundPersister& persister, agent::infra::AgentContext& ctx, agent::infra::Round& snap) {
    Checker c{"T1 sub-agent round subid=5 messageId=99", true, {}};
    bool ok = persister.persistRound(ctx, snap, /*subid*/ 5, /*messageId*/ 99, &err);
    c.req(ok, "persistRound ok", err);
    sqlite3* vdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &vdb);
    long long rows = scalarInt(vdb, "SELECT COUNT(*) FROM roundlist WHERE conv_id=700 AND subid=5");
    c.eqI(rows, 1, "roundlist rows(subid=5)");
    long long mid = scalarInt(vdb, "SELECT msg_id FROM roundlist WHERE conv_id=700 AND subid=5 LIMIT 1");
    c.eqI(mid, 99, "messageId 透传");
    sqlite3_close(vdb);
    c.report();
}
// T2:同一 conv 再落主 round(subid=0,messageId=42 走 ctx.message_id)
static void test_t2_main_session_round(RoundPersister& persister, agent::infra::AgentContext& ctx, agent::infra::Round& snap) {
    Checker c{"T2 main-session round subid=0 messageId=ctx.message_id", true, {}};
    bool ok = persister.persistRound(ctx, snap, /*subid*/ 0, /*messageId*/ 0, &err);
    c.req(ok, "persistRound ok", err);
    sqlite3* vdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &vdb);
    long long rows = scalarInt(vdb, "SELECT COUNT(*) FROM roundlist WHERE conv_id=700 AND subid=0");
    c.eqI(rows, 1, "roundlist rows(subid=0)");
    // messageId=0 表示用 ctx.message_id=42
    long long mid = scalarInt(vdb, "SELECT msg_id FROM roundlist WHERE conv_id=700 AND subid=0 LIMIT 1");
    c.eqI(mid, 42, "messageId 走 ctx 默认值");
    sqlite3_close(vdb);
    c.report();
}
// T3:再落第二个子 agent subid=3(独立行,不与 subid=5 冲突)
static void test_t3_second_sub_agent(RoundPersister& persister, agent::infra::AgentContext& ctx, agent::infra::Round& snap) {
    Checker c{"T3 第二个子 agent subid=3 共存", true, {}};
    bool ok = persister.persistRound(ctx, snap, /*subid*/ 3, /*messageId*/ 77, &err);
    c.req(ok, "persistRound ok", err);
    sqlite3* vdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &vdb);
    long long cnt5 = scalarInt(vdb, "SELECT COUNT(*) FROM roundlist WHERE conv_id=700 AND subid=5");
    c.eqI(cnt5, 1, "subid=5 不变");
    long long cnt3 = scalarInt(vdb, "SELECT COUNT(*) FROM roundlist WHERE conv_id=700 AND subid=3");
    c.eqI(cnt3, 1, "subid=3 新增");
    long long mid3 = scalarInt(vdb, "SELECT msg_id FROM roundlist WHERE conv_id=700 AND subid=3 LIMIT 1");
    c.eqI(mid3, 77, "messageId=77");
    sqlite3_close(vdb);
    c.report();
}
// T4:旧 overload (ctx, snap, &err) 仍兼容(主会话 subid=0)
static void test_t4_legacy_overload(RoundPersister& persister, agent::infra::AgentContext& ctx, agent::infra::Round& snap) {
    Checker c{"T4 旧 API 兼容(subid=0,messageId=ctx 默认)", true, {}};
    agent::infra::AgentContext ctx2 = ctx;
    ctx2.conversation_id = 800;
    bool ok = persister.persistRound(ctx2, snap, &err);
    c.req(ok, "persistRound 旧 API ok", err);
    sqlite3* vdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &vdb);
    long long cnt = scalarInt(vdb, "SELECT COUNT(*) FROM roundlist WHERE conv_id=800 AND subid=0");
    c.eqI(cnt, 1, "subid=0");
    long long mid = scalarInt(vdb, "SELECT msg_id FROM roundlist WHERE conv_id=800 LIMIT 1");
    c.eqI(mid, ctx.message_id, "messageId 走 ctx 默认");
    sqlite3_close(vdb);
    c.report();
}
int main() {

    fs::path tmp = fs::temp_directory_path() / "memoc_persister_subid_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    std::string root = tmp.string();
    Storage& st = Storage::instance();
    std::string e;
    if (!st.open(root, &e)) { std::printf("FAIL open: %s\n", e.c_str()); return 1; }
    pid = st.projects().ensureProject(1, "/tmp/persister_subid", "persister_subid", &err);
    if (pid <= 0) { std::printf("FAIL ensureProject: %s\n", err.c_str()); return 1; }
    fs::create_directories(root + "/1/" + std::to_string(pid));
    mkProjectDbDdl(projDbPath(pid));

    // 加载 yaml
    StorageEventSink::instance().loadFromFile("event_to_store.yaml", &err);

    agent::infra::AgentContext ctx = mkCtx(pid);

    agent::infra::Round snap = mkSnap();

    RoundPersister persister;
    test_t1_sub_agent_round(persister, ctx, snap);
    test_t2_main_session_round(persister, ctx, snap);
    test_t3_second_sub_agent(persister, ctx, snap);
    test_t4_legacy_overload(persister, ctx, snap);

    st.close();
    std::printf("== round_persister_with_subid: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}
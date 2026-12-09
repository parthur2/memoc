// test_round_persister.cpp —— RoundPersister 单测
// 验证 persistRound 一把搞定:RoundEnvelope/Reasoning/Content/Tool*RoundLLM/RoundFinished。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include <sqlite3.h>

#include "infra/entity/context.h"
#include "infra/entity/round.h"

#include "storage/model/schema/project_schema.h"
#include "storage/product/bridge/agent_api/round_persister.h"
#include "storage/product/bridge/event_sink/storage_event_sink.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/paths/paths.h"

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
using agent::storage::product::bridge::RoundPersister;
using agent::storage::product::bridge::StorageEventSink;

static Storage& st = Storage::instance();
static long long pid = 0;
static std::string err;

// 写 project.db schema(同 test_event_sink.cpp)
static void mkProjectDbDdl(const std::string& root, long long pid) {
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
    sqlite3_close(pdb);
}
// 构造 ctx + round
static agent::infra::AgentContext mkCtx(long long pid) {
    agent::infra::AgentContext ctx;
    ctx.project_id = pid;
    ctx.conversation_id = 200;
    ctx.round_id = 3;
    ctx.llm.model = "gpt-4";
    return ctx;
}
// 构造 round 快照(gpt-4 / assistant / 1 个 toolcall)
static void buildSnap(agent::infra::Round& snap) {
    snap.round_id = 3;
    snap.model_id = "gpt-4";
    snap.system_msg = "You are helpful";
    snap.user_msg = "Hello";
    snap.usage_tokens = 100;
    snap.performtk = 1.2;
    snap.assistant.role = agent::infra::MessageRole::Assistant;
    snap.assistant.content = "Hi there!";
    snap.assistant.thinking = "I should greet back.";
    agent::infra::ToolCall tc;
    tc.id = "tc_001";
    tc.name = "file_read";
    tc.arguments_json = "{\"path\":\"/a\"}";
    tc.result = "hello";
    tc.ok = true;
    tc.duration_ms = 50;
    snap.tool_calls.push_back(tc);
}
// T1 roundlist 信封(确保创建成功 + model_id 正确)
static void test_t1_envelope(sqlite3* vdb) {
    Checker c{"T1 roundlist envelope", true, {}};
    long long cnt = scalarInt(vdb, "SELECT COUNT(*) FROM roundlist WHERE conv_id=200");
    c.eqI(cnt, 1, "roundlist rows");
    // model_id 写入验证
    sqlite3_stmt* st = nullptr;
    sqlite3_prepare_v2(vdb,
        "SELECT model_id FROM roundlist WHERE conv_id=200",
        -1, &st, nullptr);
    std::string m;
    if (sqlite3_step(st) == SQLITE_ROW) {
        m = (const char*)sqlite3_column_text(st, 0);
    }
    sqlite3_finalize(st);
    c.req(m == "gpt-4", "model_id=gpt-4", m);
    c.report();
}
// T2 toolcalls 至少 1 行(实际 2:ToolCallReported + ToolResultReported)
static void test_t2_toolcalls(sqlite3* vdb) {
    Checker c{"T2 toolcalls >=1", true, {}};
    long long cnt = scalarInt(vdb, "SELECT COUNT(*) FROM toolcalls WHERE conv_id=200");
    c.req(cnt >= 1, "toolcalls >=1", std::to_string(cnt));
    // 验:至少一行 output="hello"(ToolResultReported 填的)
    long long has_output = scalarInt(vdb,
        "SELECT COUNT(*) FROM toolcalls WHERE conv_id=200 AND output='hello'");
    c.req(has_output >= 1, "at least one output=hello", std::to_string(has_output));
    c.report();
}
// T3 messagelist 1 行(assistant content → result 列)
static void test_t3_messagelist(sqlite3* vdb) {
    Checker c{"T3 messagelist assistant", true, {}};
    long long cnt = scalarInt(vdb, "SELECT COUNT(*) FROM messagelist WHERE conv_id=200");
    c.eqI(cnt, 1, "messagelist rows");
    c.report();
}
int main() {

    fs::path tmp = fs::temp_directory_path() / "memoc_persister_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    std::string root = tmp.string();

    Storage& st = Storage::instance();
    std::string e;
    if (!st.open(root, &e)) { std::printf("FAIL open: %s\n", e.c_str()); return 1; }
    pid = st.projects().ensureProject(1, "/tmp/p", "p", &err);
    if (pid <= 0) { std::printf("FAIL ensureProject: %s\n", err.c_str()); return 1; }
    fs::create_directories(root + "/1/" + std::to_string(pid));

    // 加载 yaml
    StorageEventSink::instance().loadFromFile("event_to_store.yaml", &err);

    mkProjectDbDdl(root, pid);

    agent::infra::AgentContext ctx = mkCtx(pid);

    agent::infra::Round snap;
    buildSnap(snap);

    RoundPersister persister;
    if (!persister.persistRound(ctx, snap, &err)) {
        std::printf("FAIL persistRound: %s\n", err.c_str());
        return 1;
    }

    // 验证 db 内容
    sqlite3* vdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &vdb);
    test_t1_envelope(vdb);
    test_t2_toolcalls(vdb);
    test_t3_messagelist(vdb);

    sqlite3_close(vdb);
    st.close();

    std::printf("== round_persister: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}

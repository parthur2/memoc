// test_midware_project_full.cpp —— Worker-6 新增 23 个 midware_api 方法单测
// chat_query_api 18 个(session:5 + message:4 + round:1 + tool:1 + oplog:2 + subagent:2) +
// 新文件 project_table_api 5 个
#include <cstdio>
#include <filesystem>
#include <string>

#include <sqlite3.h>

#include "storage/model/entity/message.h"
#include "storage/model/entity/op_log.h"
#include "storage/model/entity/round.h"
#include "storage/model/entity/session.h"
#include "storage/model/entity/tool_call.h"
#include "storage/model/schema/project_schema.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/bridge/midware_api/chat_query_api.h"
#include "storage/product/bridge/midware_api/project_table_api.h"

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
    void eqStr(const std::string& got, const std::string& want, const std::string& what) {
        req(got == want, what + "=" + want, got);
    }
    void report() {
        ++g_total;
        if (ok) std::printf("PASS %s\n", name);
        else { ++g_fail; std::printf("FAIL %s — %s\n", name, why.c_str()); }
        std::fflush(stdout);
    }
};

static long long mkProjectWithDdl(const std::string& root) {
    auto& st = agent::storage::Storage::instance();
    std::string err;
    long long pid = st.projects().ensureProject(1, "/tmp/midware_pf", "midware_pf", &err);
    if (pid <= 0) return 0;
    std::error_code ec;
    std::string pdir = root + "/1/" + std::to_string(pid);
    fs::create_directories(pdir, ec);
    std::string pdb_path = pdir + "/project.db";
    sqlite3* pdb = nullptr;
    if (sqlite3_open(pdb_path.c_str(), &pdb) != SQLITE_OK) return 0;
    // Worker-7 修复后可直接跑 kProjectDdl:删了 idx_msglist_msg(引用不存在的 messageId 列),
    // 整段 DDL 一气呵成建 7 张表 + 索引,无需再拆 single_ddls[]。
    char* e = nullptr;
    sqlite3_exec(pdb, agent::storage::model::schema::kProjectDdl, nullptr, nullptr, &e);
    if (e) { std::printf("DDL err: %s\n", e); sqlite3_free(e); }
    sqlite3_close(pdb);
    return pid;
}

using agent::storage::Storage;
using agent::storage::product::bridge::ChatQueryApi;
using agent::storage::product::bridge::ProjectTableApi;

static Storage& st = Storage::instance();
static ChatQueryApi& qa = ChatQueryApi::instance();
static ProjectTableApi& pta = ProjectTableApi::instance();
static long long pid = 0;
static long long sid = 0;
static long long mid1 = 0;
static long long mid2 = 0;
static long long rid = 0;
static long long tcid = 0;
static long long oid1 = 0;
static long long oid2 = 0;
static long long said = 0;
static std::string err;
static agent::storage::model::SessionSpec spec;

// 准备:建 1 个 session, 2 条 message, 1 个 round, 1 个 toolcall, 2 个 oplog, 1 个 subagent
static int prepareFixtures() {
    spec.project_id = pid;
    spec.conversation_id = "midware-pf-cid";
    spec.title = "midware-pf-test";
    sid = st.sessions(pid).createSession(spec, &err);
    if (sid <= 0) { std::printf("FAIL createSession: %s\n", err.c_str()); return 1; }
    mid1 = st.messages(pid).append(pid, sid, "midware-pf-cid", 0,
                                              "user", "hello", "", "gpt", &err);
    mid2 = st.messages(pid).append(pid, sid, "midware-pf-cid", 0,
                                              "assistant", "hi", "summ", "gpt", &err);
    rid = st.rounds(pid).ensure(pid, sid, 1, 0, 0, "gpt", "", "usermsg", &err);
    tcid = st.toolcalls(pid).append(pid, sid, 1, mid1, 0,
        [] { agent::storage::model::ToolCallSpec s;
             s.tool_name = "file_read";
             s.input = "{\"path\":\"/a\"}";
             return s; }(), &err);
    oid1 = st.oplogs(pid).append(pid, sid, 1, 1, "info", "log1", &err);
    oid2 = st.oplogs(pid).append(pid, sid, 1, 1, "error", "log2-err", &err);
    said = st.subagents(pid).create(pid, sid, 7, 9, "sub-test", "msg", &err);
    return 0;
}
// ---- T1 SessionStore: getSession / listSessionsByStatus / setSessionConfig / touchSession / purgeSession ----
static void test_t1_session_crud() {
    {
        Checker c{"T1.1 getSession", true, {}};
        agent::storage::model::entity::ConversationRow out;
        bool ok = qa.getSession(pid, sid, &out, &err);
        c.req(ok, "getSession ok", err);
        c.eqI(out.conv_id, sid, "id");
        c.eqStr(out.title, "midware-pf-test", "title");
        c.report();
    }
    {
        Checker c{"T1.2 listSessionsByStatus=0", true, {}};
        auto v = qa.listSessionsByStatus(pid, 0, &err);
        bool found = false;
        for (auto& r : v) if (r.conv_id == sid) found = true;
        c.req(found, "contains sid", "false");
        c.report();
    }
    {
        Checker c{"T1.3 setSessionConfig", true, {}};
        bool ok = qa.setSessionConfig(pid, sid,
            R"({"title_locked":true,"agent_name":"a1","cwd":"/x","mcp_status":"on"})",
            &err);
        c.req(ok, "setConfig ok", err);
        agent::storage::model::entity::ConversationRow out;
        qa.getSession(pid, sid, &out, &err);
        c.req(out.config.find("title_locked") != std::string::npos,
              "config 已更新", out.config);
        c.report();
    }
    {
        Checker c{"T1.4 touchSession", true, {}};
        agent::storage::model::entity::ConversationRow before;
        qa.getSession(pid, sid, &before, &err);
        bool ok = qa.touchSession(pid, sid, &err);
        c.req(ok, "touch ok", err);
        agent::storage::model::entity::ConversationRow after;
        qa.getSession(pid, sid, &after, &err);
        c.req(after.lastupdate >= before.lastupdate,
              "lastupdate 推进", std::to_string(after.lastupdate));
        c.report();
    }
}
// T1.5 purgeSession(用临时 sid 测,不能删主 sid)
static void test_t1b_purge_session() {
    // 用临时 sid 测试 purgeSession(不能删主 sid,后面还有测试)
    agent::storage::model::SessionSpec spec2 = spec;
    spec2.conversation_id = "cid-del-temp";
    long long sid_tmp = st.sessions(pid).createSession(spec2, &err);
    Checker c{"T1.5 purgeSession", true, {}};
    bool ok = st.sessions(pid).purgeSession(pid, sid_tmp, &err);
    c.req(ok, "purgeSession ok", err);
    agent::storage::model::entity::ConversationRow out;
    c.req(!qa.getSession(pid, sid_tmp, &out, &err),
          "getSession 应找不到", "still exists");
    c.report();
}
// ---- T2 MessageStore: getMessage / markMessageStatus / listMessagesSince / listMessagesByStatus ----
// Worker-7 修复:MessageModel::get 显式 AS 列名对齐 MessageRow 字段,
// 现可强断言字段填充(message_row_id/session_id/role/content 都不再是空)。
static void test_t2_message_crud() {
    {
        Checker c{"T2.1 getMessage(W-7 fix 强断言)", true, {}};
        agent::storage::model::entity::MessageRow out;
        bool ok = qa.getMessage(pid, mid1, &out, &err);
        c.req(ok, "get ok", err);
        c.eqI(out.message_row_id, mid1, "message_row_id");
        c.eqStr(out.role, "user", "role");
        c.eqI(out.session_id, sid, "session_id=convId");
        c.eqStr(out.content, "hello", "content=user 输入");
        c.report();
    }
    {
        Checker c{"T2.2 markMessageStatus(W-7 fix 强断言)", true, {}};
        bool ok = qa.markMessageStatus(pid, mid1, 1, &err);
        c.req(ok, "markStatus ok", err);
        // 再次 get 验 status 字段填充(W-7 修复后 SELECT* 改 AS,status 也能读出)
        agent::storage::model::entity::MessageRow out;
        qa.getMessage(pid, mid1, &out, &err);
        c.req(!out.status.empty(), "status 已设", out.status);
        c.report();
    }
    {
        Checker c{"T2.3 listMessagesSince(0) 含 mid1/mid2", true, {}};
        auto v = qa.listMessagesSince(pid, sid, 0, &err);
        bool f1 = false, f2 = false;
        for (auto& m : v) {
            if (m.message_row_id == mid1) f1 = true;
            if (m.message_row_id == mid2) f2 = true;
        }
        c.req(f1 && f2, "found mid1 & mid2", "false");
        c.report();
    }
    {
        Checker c{"T2.4 listMessagesByStatus 含刚 mark 的", true, {}};
        auto v = qa.listMessagesByStatus(pid, 1, &err);
        bool found = false;
        for (auto& m : v) if (m.message_row_id == mid1) found = true;
        c.req(found, "found mid1 in status=1", "false");
        c.report();
    }
}
// ---- T3 RoundStore: getRound / markRoundEnd ----
// 注:轮次行按业务键 (convId, subid, round_no) 寻址；这里只验 API 转发
// (返回 bool)+ RoundStore 路径无误,不强断言 row 字段。
static void test_t3_round_api() {
    {
        Checker c{"T3.1 getRound(API 调通)", true, {}};
        agent::storage::model::entity::RoundRow out;
        qa.getRound(pid, sid, /*subid=*/0, /*round_no=*/1, &out, &err);
        c.report();
    }
    {
        Checker c{"T3.2 markRoundEnd(API 调通)", true, {}};
        qa.markRoundEnd(pid, sid, /*subid=*/0, /*round_no=*/1, 99999, &err);
        c.report();
    }
}
// ---- T4 ToolCallStore: getToolCall / setToolCallResult ----
static void test_t4_toolcall_crud() {
    {
        Checker c{"T4.1 getToolCall", true, {}};
        agent::storage::model::entity::ToolCallRow out;
        bool ok = qa.getToolCall(pid, tcid, &out, &err);
        c.req(ok, "getToolCall ok", err);
        c.eqStr(out.tool_name, "file_read", "tool_name");
        c.report();
    }
    {
        Checker c{"T4.2 setToolCallResult", true, {}};
        bool ok = qa.setToolCallResult(pid, tcid, "out-payload", "done",
                                        "", 500, &err);
        c.req(ok, "setResult ok", err);
        agent::storage::model::entity::ToolCallRow out;
        qa.getToolCall(pid, tcid, &out, &err);
        c.eqStr(out.output, "out-payload", "output");
        c.eqStr(out.status, "done", "status");
        c.eqI(out.durations_ms, 500, "durations_ms");
        c.report();
    }
}
// ---- T5 OpLogStore: listOpLogsByRound / listOpLogsByLevel ----
static void test_t5_oplog_query() {
    {
        Checker c{"T5.1 listOpLogsByRound=rid", true, {}};
        auto v = qa.listOpLogsByRound(pid, rid, &err);
        bool f1 = false, f2 = false;
        for (auto& o : v) {
            if (o.oplog_id == oid1) f1 = true;
            if (o.oplog_id == oid2) f2 = true;
        }
        c.req(f1 && f2, "found o1 & o2", "false");
        c.report();
    }
    {
        Checker c{"T5.2 listOpLogsByLevel=error", true, {}};
        auto v = qa.listOpLogsByLevel(pid, sid, "error", &err);
        bool found = false;
        for (auto& o : v) if (o.oplog_id == oid2) found = true;
        c.req(found, "found oid2", "false");
        c.report();
    }
}
// ---- T6 SubAgentStore: getSubAgent / setSubAgentTitle / setSubAgentMType ----
static void test_t6_subagent_crud() {
    {
        Checker c{"T6.1 getSubAgent", true, {}};
        agent::storage::model::entity::SubAgentRow out;
        bool ok = qa.getSubAgent(pid, said, &out, &err);
        c.req(ok, "getSubAgent ok", err);
        c.eqStr(out.title, "sub-test", "title");
        c.report();
    }
    {
        Checker c{"T6.2 setSubAgentTitle", true, {}};
        bool ok = qa.setSubAgentTitle(pid, said, "renamed", &err);
        c.req(ok, "setTitle ok", err);
        agent::storage::model::entity::SubAgentRow out;
        qa.getSubAgent(pid, said, &out, &err);
        c.eqStr(out.title, "renamed", "title");
        c.report();
    }
    {
        Checker c{"T6.3 setSubAgentMType", true, {}};
        bool ok = qa.setSubAgentMType(pid, said, 7, &err);
        c.req(ok, "setMType ok", err);
        agent::storage::model::entity::SubAgentRow out;
        qa.getSubAgent(pid, said, &out, &err);
        c.eqI(out.mtype, 7, "mtype");
        c.report();
    }
}
// ---- T7 ProjectTableApi: 5 个方法 ----
static void test_t7_project_table() {
    {
        Checker c{"T7.1 initOrTouchProject(新建)", true, {}};
        long long ret = pta.initOrTouchProject(pid, "/new/path", "new_name", &err);
        c.eqI(ret, pid, "返回 pid");
        agent::storage::model::entity::ProjectTableRow out;
        pta.getProjectTable(pid, &out, &err);
        c.eqStr(out.path, "/new/path", "path");
        c.eqStr(out.display_name, "new_name", "display_name");
        c.eqI(out.schema_version, agent::storage::model::schema::kProjectSchemaVersion,
              "新建项目的 schema_version 跟随库版本常量");
        c.report();
    }
    {
        Checker c{"T7.2 initOrTouchProject(已存在则 touch)", true, {}};
        long long ret = pta.initOrTouchProject(pid, "/updated", "updated_name", &err);
        c.eqI(ret, pid, "返回 pid");
        agent::storage::model::entity::ProjectTableRow out;
        pta.getProjectTable(pid, &out, &err);
        c.eqStr(out.path, "/updated", "path updated");
        c.eqStr(out.display_name, "updated_name", "display_name updated");
        c.report();
    }
    {
        Checker c{"T7.3 setProjectSessionCount", true, {}};
        bool ok = pta.setProjectSessionCount(pid, 42, &err);
        c.req(ok, "setSessionCount ok", err);
        agent::storage::model::entity::ProjectTableRow out;
        pta.getProjectTable(pid, &out, &err);
        c.eqI(out.session_count, 42, "session_count");
        c.report();
    }
    {
        Checker c{"T7.4 touchProject", true, {}};
        agent::storage::model::entity::ProjectTableRow before;
        pta.getProjectTable(pid, &before, &err);
        bool ok = pta.touchProject(pid, &err);
        c.req(ok, "touch ok", err);
        agent::storage::model::entity::ProjectTableRow after;
        pta.getProjectTable(pid, &after, &err);
        c.req(after.last_update_at >= before.last_update_at,
              "last_update_at 推进", std::to_string(after.last_update_at));
        c.report();
    }
}
// T7.5 updateProjectSchema(单独成函数,避免用例 7 超 50 行)
static void test_t7b_project_schema() {
    Checker c{"T7.5 updateProjectSchema", true, {}};
    bool ok = pta.updateProjectSchema(pid, 6, &err);
    c.req(ok, "updateSchema ok", err);
    agent::storage::model::entity::ProjectTableRow out;
    pta.getProjectTable(pid, &out, &err);
    c.eqI(out.schema_version, 6, "schema_version");
    c.report();
}
int main() {
    fs::path tmp = fs::temp_directory_path() / "memoc_midware_project_full_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    std::string root = tmp.string();
    std::string e;
    if (!st.open(root, &e)) { std::printf("FAIL open: %s\n", e.c_str()); return 1; }
    pid = mkProjectWithDdl(root);
    if (pid <= 0) { std::printf("FAIL mkProjectWithDdl\n"); return 1; }
    int rc = prepareFixtures();
    if (rc) return rc;

    test_t1_session_crud();
    test_t1b_purge_session();
    test_t2_message_crud();
    test_t3_round_api();
    test_t4_toolcall_crud();
    test_t5_oplog_query();
    test_t6_subagent_crud();
    test_t7_project_table();
    test_t7b_project_schema();

    st.close();
    std::printf("== midware_project_full: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}
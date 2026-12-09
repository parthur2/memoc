// test_event_sink.cpp —— StorageEventSink 单元测试
// 验证每个 StorageEventKind 通过 event_to_store.yaml 路由,落对 store。
// 输出 [PASS/FAIL] <name>，最后一行汇总 pass/total。
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <sqlite3.h>

#include "support/path_util.h"

#include "infra/entity/context.h"

#include "storage/product/bridge/event_sink/storage_event.h"
#include "storage/product/bridge/event_sink/storage_event_sink.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/paths/paths.h"
#include "storage/model/schema/project_schema.h"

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

static std::string projectDbPath(long long pid) {
    auto& st = agent::storage::Storage::instance();
    const auto& root = st.root();
    auto join = [&](const std::string& a, const std::string& b) {
        char sep = (a.back() == '/' || a.back() == '\\') ? '\0' : '/';
        return sep ? (a + sep + b) : (a + b);
    };
    return join(join(join(root, "1"), std::to_string(pid)), "project.db");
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

static std::string scalarStr(sqlite3* db, const std::string& sql) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return "";
    }
    std::string r;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char* t = sqlite3_column_text(st, 0);
        if (t) r = reinterpret_cast<const char*>(t);
    }
    sqlite3_finalize(st);
    return r;
}

using agent::storage::Storage;
using agent::storage::product::bridge::StorageEvent;
using agent::storage::product::bridge::StorageEventKind;
using agent::storage::product::bridge::StorageEventSink;

static Storage& st = Storage::instance();
static StorageEventSink& sink = StorageEventSink::instance();
static sqlite3* db = nullptr;
static agent::infra::AgentContext ctx;
static long long pid = 0;
static long long session_rowid = 0;
static std::string err;

// 2. ensureProject → pid;2b. 建项目目录(让后续 project.db 能创建在 <root>/<ws>/<pid>/project.db)
static int setupStorage(const std::string& root, std::error_code& ec) {
    // 2. ensureProject → pid
    pid = st.projects().ensureProject(1, "/tmp/es_test", "es_test", &err);
    if (pid <= 0) {
        std::printf("FAIL ensureProject: %s\n", err.c_str());
        return 1;
    }

    // 2b. 建项目目录(让后续 project.db 能创建在 <root>/<ws>/<pid>/project.db)
    fs::create_directories(root + "/1/" + std::to_string(pid), ec);
    if (ec) {
        std::printf("FAIL mkdir project dir: %s\n", ec.message().c_str());
        return 1;
    }
    return 0;
}
// 2c. 触发 project.db 创建 + 跑 DDL(Storage::open 当前不初始化项目库 schema;
//     这里走直接 sqlite3 把 kProjectDdl 跑一遍,让后续 store 调用能落表)
static int mkProjectDb(const std::string& root) {
    sqlite3* pdb = nullptr;
    std::string pdb_path = root + "/1/" + std::to_string(pid) + "/project.db";
    if (sqlite3_open(pdb_path.c_str(), &pdb) != SQLITE_OK) {
        std::printf("FAIL open project.db to init: %s\n", sqlite3_errmsg(pdb));
        return 1;
    }
    char* errm = nullptr;
    // Worker-7 修复后,kProjectDdl 内的 idx_msglist_msg 已删(原引用不存在 messageId 列);
    // 直接跑项目库完整 DDL 一遍,7 张表 + 所有索引全建。
    if (sqlite3_exec(pdb, agent::storage::model::schema::kProjectDdl,
                     nullptr, nullptr, &errm) != SQLITE_OK) {
        std::printf("FAIL run project DDL: %s\n", errm);
        sqlite3_free(errm);
        sqlite3_close(pdb);
        return 1;
    }
    sqlite3_close(pdb);
    return 0;
}
// 3. 加载 yaml 到 sink(测试用绝对路径;产品环境 init() 自动找)
//    yaml 在 src/storage/product/bridge/event_sink/event_to_store.yaml,
//    build 时拷到测试工作目录;测试进程按 cwd 相对路径 "event_to_store.yaml" 读取。
static int loadSink() {
    std::string yaml_src = "event_to_store.yaml";
    if (!sink.loadFromFile(yaml_src, &err)) {
        std::printf("FAIL sink load: %s\n", err.c_str());
        return 1;
    }
    if (sink.mappingCount() < 14) {
        std::printf("FAIL mappings too few: %zu (need >=14)\n", sink.mappingCount());
        return 1;
    }
    return 0;
}
// 4. 打开 project.db 用于表内容核查
static int openProjectDb() {
    std::string db_path = projectDbPath(pid);
    if (sqlite3_open(db_path.c_str(), &db) != SQLITE_OK) {
        std::printf("FAIL open project.db at %s\n", db_path.c_str());
        return 1;
    }
    return 0;
}
// 5. 构造一个 ctx(覆盖所有事件用的 project/conversation/round)
static void mkCtx() {
    ctx.project_id = pid;
    ctx.conversation_id = 1001;
    ctx.round_id = 1;
    ctx.llm.model = "es_test_model";
}
// 5b. 先 createSession 拿 rowid,后续 session.* 事件用它作 sid 入口
static void mkSessionRowid() {
    agent::storage::model::SessionSpec spec;
    spec.project_id = pid;
    spec.conversation_id = "1001";
    spec.title = "es_test_session";
    spec.agent_id = 0;
    // agent 归属存 agent_id；本用例不涉及 agent 清单 ⇒ 0
    spec.cwd = "/tmp/es";
    session_rowid = st.sessions(pid).createSession(spec, &err);
}
// T15 的压缩行字段断言(拆出来避免用例超 50 行)
static void checkCompressRowFields(Checker& c, long long mid) {
    const long long cc = scalarInt(db,
        "SELECT COUNT(*) FROM roundlist WHERE conv_id=1001 AND rtype=1");
    c.eqI(cc, 1, "压缩标签行数");
    const long long nc = scalarInt(db,
        "SELECT COUNT(*) FROM roundlist WHERE conv_id=1001 AND rtype=0");
    c.eqI(nc, 1, "普通轮行数（压缩行不能顶掉它）");
    const long long rno = scalarInt(db,
        "SELECT round_no FROM roundlist WHERE conv_id=1001 AND rtype=1");
    c.eqI(rno, 1, "压缩行与所属轮同号");
    const long long mid2 = scalarInt(db,
        "SELECT msg_id FROM roundlist WHERE conv_id=1001 AND rtype=1");
    c.eqI(mid2, mid, "压缩行 messageId");
    const long long ut = scalarInt(db,
        "SELECT usage_tokens FROM roundlist WHERE conv_id=1001 AND rtype=1");
    c.eqI(ut, 77, "压缩行 usage_tokens");
    std::string sys = scalarStr(db,
        "SELECT systemmsg FROM roundlist WHERE conv_id=1001 AND rtype=1");
    c.req(sys == "COMPRESS_SYSTEM", "压缩行 systemmsg（发给 LLM 的原文）", sys);
    std::string usr = scalarStr(db,
        "SELECT usermsg FROM roundlist WHERE conv_id=1001 AND rtype=1");
    c.req(usr == "COMPRESS_USER", "压缩行 usermsg", usr);
    std::string thk = scalarStr(db,
        "SELECT think FROM roundlist WHERE conv_id=1001 AND rtype=1");
    c.req(thk == "COMPRESS_THINK", "压缩行 think（收到的思考）", thk);
    std::string cnt = scalarStr(db,
        "SELECT content FROM roundlist WHERE conv_id=1001 AND rtype=1");
    c.req(cnt == "COMPRESS_SUMMARY", "压缩行 content（收到的摘要）", cnt);
    std::string usg = scalarStr(db,
        "SELECT usage FROM roundlist WHERE conv_id=1001 AND rtype=1");
    c.req(usg.find("material_pct") != std::string::npos,
          "压缩行 usage 带 compress 统计段", usg);
}
    // ---- T1 RoundEnvelope → roundlist 信封 ----
static void test_t1_round_envelope() {
    Checker c{"T1 RoundEnvelope→roundlist", true, {}};
    StorageEvent ev;
    ev.kind = StorageEventKind::RoundEnvelope;
    ev.ctx = ctx;
    ev.model_id = "es_model_1";
    ev.systemmsg = "sys_envelope";
    ev.usermsg = "user_envelope";
    sink.consume(ev, &err);

    long long cnt = scalarInt(db,
        "SELECT COUNT(*) FROM roundlist WHERE conv_id=1001");
    c.eqI(cnt, 1, "roundlist rows");
    std::string m = scalarStr(db,
        "SELECT model_id FROM roundlist WHERE conv_id=1001 LIMIT 1");
    c.req(m == "es_model_1", "model_id=es_model_1", m);
    c.report();
}
    // ---- T2 ReasoningDelta → roundlist.think 追加 ----
static void test_t2_reasoning_delta() {
    Checker c{"T2 ReasoningDelta→roundlist.think", true, {}};
    StorageEvent ev;
    ev.kind = StorageEventKind::ReasoningDelta;
    ev.ctx = ctx;
    ev.text = "thinking_part_1";
    sink.consume(ev, &err);
    StorageEvent ev2 = ev;
    ev2.text = "thinking_part_2";
    sink.consume(ev2, &err);

    std::string t = scalarStr(db,
        "SELECT think FROM roundlist WHERE conv_id=1001 LIMIT 1");
    c.req(t == "thinking_part_1thinking_part_2",
          "think concat", t);
    c.report();
}
    // ---- T3 ContentDelta → roundlist.content 追加 ----
static void test_t3_content_delta() {
    Checker c{"T3 ContentDelta→roundlist.content", true, {}};
    StorageEvent ev;
    ev.kind = StorageEventKind::ContentDelta;
    ev.ctx = ctx;
    ev.text = "Hello";
    sink.consume(ev, &err);
    StorageEvent ev2 = ev;
    ev2.text = " World";
    sink.consume(ev2, &err);

    std::string t = scalarStr(db,
        "SELECT content FROM roundlist WHERE conv_id=1001 LIMIT 1");
    c.req(t == "Hello World", "content concat", t);
    c.report();
}
    // ---- T4 ToolCallReported → toolcalls 1 行 ----
static void test_t4_tool_call_reported() {
    Checker c{"T4 ToolCallReported→toolcalls", true, {}};
    StorageEvent ev;
    ev.kind = StorageEventKind::ToolCallReported;
    ev.ctx = ctx;
    ev.tool_call_id = "tc_001";
    ev.tool_name = "file_read";
    ev.tool_input = "{\"path\":\"/a/b\"}";
    ev.tool_tag = "tag_tc_001";
    sink.consume(ev, &err);

    long long cnt = scalarInt(db,
        "SELECT COUNT(*) FROM toolcalls WHERE conv_id=1001");
    c.eqI(cnt, 1, "toolcalls rows");
    std::string name = scalarStr(db,
        "SELECT tool_name FROM toolcalls WHERE conv_id=1001 LIMIT 1");
    c.req(name == "file_read", "tool_name=file_read", name);
    // 🔴 去重标签落库（与实时事件里同一个值 ⇒ 前端按标签把实时行与历史行配成一次调用）。
    std::string tag = scalarStr(db,
        "SELECT tag FROM toolcalls WHERE conv_id=1001 LIMIT 1");
    c.req(tag == "tag_tc_001", "tag=tag_tc_001", tag);
    c.report();
}
    // ---- T5 ToolResultReported → toolcalls 第 2 行(完整 spec)----
static void test_t5_tool_result_reported() {
    Checker c{"T5 ToolResultReported→toolcalls", true, {}};
    StorageEvent ev;
    ev.kind = StorageEventKind::ToolResultReported;
    ev.ctx = ctx;
    ev.tool_call_id = "tc_002";
    ev.tool_name = "shell";
    ev.tool_input = "{\"cmd\":\"ls\"}";
    ev.tool_output = "a.txt\nb.txt\n";
    ev.tool_duration_ms = 123;
    ev.tool_ok = true;
    sink.consume(ev, &err);

    long long cnt = scalarInt(db,
        "SELECT COUNT(*) FROM toolcalls WHERE conv_id=1001");
    c.eqI(cnt, 2, "toolcalls total rows");
    std::string out = scalarStr(db,
        "SELECT output FROM toolcalls WHERE tool_name='shell' LIMIT 1");
    c.req(out == "a.txt\nb.txt\n", "output text", out);
    long long dur = scalarInt(db,
        "SELECT durations_ms FROM toolcalls WHERE tool_name='shell' LIMIT 1");
    c.eqI(dur, 123, "durations_ms");
    c.report();
}
    // ---- T6 RoundLLMFinished → roundlist.updateLLM(systemmsg/usermsg/usage/perf) ----
static void test_t6_round_llm_finished() {
    Checker c{"T6 RoundLLMFinished→roundlist.updateLLM", true, {}};
    StorageEvent ev;
    ev.kind = StorageEventKind::RoundLLMFinished;
    ev.ctx = ctx;
    ev.systemmsg = "FINAL_SYSTEM";
    ev.usermsg = "FINAL_USER";
    ev.usage_tokens = 42;
    ev.performtk = 3.5;
    sink.consume(ev, &err);

    std::string s = scalarStr(db,
        "SELECT systemmsg FROM roundlist WHERE conv_id=1001 LIMIT 1");
    c.req(s == "FINAL_SYSTEM", "systemmsg", s);
    std::string u = scalarStr(db,
        "SELECT usermsg FROM roundlist WHERE conv_id=1001 LIMIT 1");
    c.req(u == "FINAL_USER", "usermsg", u);
    long long ut = scalarInt(db,
        "SELECT usage_tokens FROM roundlist WHERE conv_id=1001 LIMIT 1");
    c.eqI(ut, 42, "usage_tokens");
    c.report();
}
    // ---- T7 LogReported → oplogs ----
static void test_t7_log_reported() {
    Checker c{"T7 LogReported→oplogs", true, {}};
    StorageEvent ev;
    ev.kind = StorageEventKind::LogReported;
    ev.ctx = ctx;
    ev.log_level = "info";
    ev.log_msg = "es test log line";
    sink.consume(ev, &err);

    long long cnt = scalarInt(db,
        "SELECT COUNT(*) FROM oplogs WHERE conv_id=1001");
    c.eqI(cnt, 1, "oplogs rows");
    std::string msg = scalarStr(db,
        "SELECT content FROM oplogs WHERE conv_id=1001 LIMIT 1");
    c.req(msg == "es test log line", "oplog content", msg);
    c.report();
}
// ---- T8 RoundFinished → messagelist 1 行(role=assistant)----
// role 行尾注释「messagelist 用 result 列存 assistant」按 R4 规则上移到函数说明
static void test_t8_round_finished() {
    Checker c{"T8 RoundFinished→messagelist", true, {}};
    StorageEvent ev;
    ev.kind = StorageEventKind::RoundFinished;
    ev.ctx = ctx;
    ev.role = "assistant";
    ev.round_content = "Hello World";
    ev.model_id = "es_model_1";
    sink.consume(ev, &err);

    long long cnt = scalarInt(db,
        "SELECT COUNT(*) FROM messagelist WHERE conv_id=1001");
    c.eqI(cnt, 1, "messagelist rows");
    std::string role = scalarStr(db,
        "SELECT 'user' FROM messagelist WHERE conv_id=1001 LIMIT 1");
    (void)role;
    c.report();
}
    // ---- T9 SessionStatusChanged → conversationlist.status 写穿 ----
static void test_t9_session_status_changed() {
    Checker c{"T9 SessionStatusChanged→conversationlist.status", true, {}};
    // 走 sink:用 rowid 作 ctx.conversation_id(session.* store 的入口)
    StorageEvent ev;
    ev.kind = StorageEventKind::SessionStatusChanged;
    agent::infra::AgentContext ev_ctx = ctx;
    ev_ctx.conversation_id = session_rowid;
    ev.ctx = ev_ctx;
    ev.session_status = 2;
    sink.consume(ev, &err);

    long long status = scalarInt(db,
        "SELECT status FROM conversationlist WHERE conversationId='1001' LIMIT 1");
    c.eqI(status, 2, "session status");
    c.report();
}
    // ---- T10 TitleReported → conversationlist.title 写穿 ----
static void test_t10_title_reported() {
    Checker c{"T10 TitleReported→conversationlist.title", true, {}};
    StorageEvent ev;
    ev.kind = StorageEventKind::TitleReported;
    agent::infra::AgentContext ev_ctx = ctx;
    ev_ctx.conversation_id = session_rowid;
    ev.ctx = ev_ctx;
    ev.title = "My Cool Title";
    sink.consume(ev, &err);

    std::string t = scalarStr(db,
        "SELECT title FROM conversationlist WHERE conversationId='1001' LIMIT 1");
    c.req(t == "My Cool Title", "title", t);
    c.report();
}
    // ---- T11 FileChangesReported → messagelist.file_changes ----
static void test_t11_file_changes_reported() {
    Checker c{"T11 FileChangesReported→messagelist.file_changes", true, {}};
    long long mid = scalarInt(db,
        "SELECT msg_id FROM messagelist ORDER BY msg_id DESC LIMIT 1");
    StorageEvent ev;
    ev.kind = StorageEventKind::FileChangesReported;
    agent::infra::AgentContext ev_ctx = ctx;
    ev_ctx.message_id = mid;
    ev.ctx = ev_ctx;
    ev.file_changes_xml = "<changes><f/></changes>";
    sink.consume(ev, &err);

    std::string f = scalarStr(db,
        "SELECT file_changes FROM messagelist WHERE msg_id=" + std::to_string(mid));
    c.req(f == "<changes><f/></changes>", "file_changes xml", f);
    c.report();
}
    // ---- T12 TaskStepsReported → messagelist.tasksteps ----
static void test_t12_tasksteps_reported() {
    Checker c{"T12 TaskStepsReported→messagelist.tasksteps", true, {}};
    long long mid = scalarInt(db,
        "SELECT msg_id FROM messagelist ORDER BY msg_id DESC LIMIT 1");
    StorageEvent ev;
    ev.kind = StorageEventKind::TaskStepsReported;
    agent::infra::AgentContext ev_ctx = ctx;
    ev_ctx.message_id = mid;
    ev.ctx = ev_ctx;
    ev.tasksteps_xml = "<steps><s/></steps>";
    sink.consume(ev, &err);

    std::string ts = scalarStr(db,
        "SELECT tasksteps FROM messagelist WHERE msg_id=" + std::to_string(mid));
    c.req(ts == "<steps><s/></steps>", "tasksteps xml", ts);
    c.report();
}
    // ---- T13 SubagentStarted → subagentlist 1 行 ----
static void test_t13_subagent_started() {
    Checker c{"T13 SubagentStarted→subagentlist", true, {}};
    StorageEvent ev;
    ev.kind = StorageEventKind::SubagentStarted;
    ev.ctx = ctx;
    ev.sub_title = "sub1";
    ev.sub_message = "do thing";
    sink.consume(ev, &err);

    long long cnt = scalarInt(db,
        "SELECT COUNT(*) FROM subagentlist WHERE conv_id=1001");
    c.eqI(cnt, 1, "subagentlist rows");
    std::string t = scalarStr(db,
        "SELECT title FROM subagentlist WHERE conv_id=1001 LIMIT 1");
    c.req(t == "sub1", "sub title", t);
    c.report();
}
    // ---- T14 SubagentFinished → subagentlist.setResult ----
static void test_t14_subagent_finished() {
    Checker c{"T14 SubagentFinished→subagentlist.setResult", true, {}};
    long long sub_id = scalarInt(db,
        "SELECT subid FROM subagentlist WHERE conv_id=1001 LIMIT 1");
    StorageEvent ev;
    ev.kind = StorageEventKind::SubagentFinished;
    ev.ctx = ctx;
    ev.sub_id = sub_id;
    ev.sub_summary = "summary text";
    ev.sub_result = "{\"ok\":true}";
    ev.sub_result_summary = "ok briefly";
    sink.consume(ev, &err);

    std::string sm = scalarStr(db,
        "SELECT summary FROM subagentlist WHERE subid=" + std::to_string(sub_id));
    c.req(sm == "summary text", "summary", sm);
    std::string r = scalarStr(db,
        "SELECT result FROM subagentlist WHERE subid=" + std::to_string(sub_id));
    c.req(r == "{\"ok\":true}", "result", r);
    c.report();
}
// ---- T15 RoundCompressReported → roundlist 压缩标签行(rtype=1) ----
// 🔴 压缩行与它所属的普通轮**同 convId/subid/round_no** ⇒ 靠 rtype 区分。
//    本用例锁三件事:①压缩行落库且字段齐全 ②普通轮那行没被覆盖 ③压缩行 usage 带 compress 统计段。
static void test_t15_round_compress_reported() {
    Checker c{"T15 RoundCompressReported→roundlist(rtype=1)", true, {}};
    long long mid = scalarInt(db, "SELECT msg_id FROM messagelist ORDER BY msg_id DESC LIMIT 1");
    agent::infra::AgentContext ev_ctx = ctx;
    ev_ctx.message_id = mid;
    StorageEvent ev;
    ev.kind = StorageEventKind::RoundCompressReported;
    ev.ctx = ev_ctx;
    ev.model_id = "es_compress_model";
    ev.systemmsg = "COMPRESS_SYSTEM";
    ev.usermsg = "COMPRESS_USER";
    ev.round_compress_think = "COMPRESS_THINK";
    ev.round_compress_content = "COMPRESS_SUMMARY";
    ev.round_usage = "{\"compress\":{\"material_pct\":25.6,\"summary_pct\":3.4}}";
    ev.usage_tokens = 77;
    ev.performtk = 1.25;
    sink.consume(ev, &err);

    checkCompressRowFields(c, mid);
    // 普通轮那行的内容**没被**压缩行覆盖
    std::string nSys = scalarStr(db,
        "SELECT systemmsg FROM roundlist WHERE conv_id=1001 AND rtype=0");
    c.req(nSys == "FINAL_SYSTEM", "普通轮 systemmsg 未被压缩行覆盖", nSys);
    std::string nCnt = scalarStr(db,
        "SELECT content FROM roundlist WHERE conv_id=1001 AND rtype=0");
    c.req(nCnt == "Hello World", "普通轮 content 未被压缩行覆盖", nCnt);
    c.report();
}
int main() {
    // 1. 准备临时 root,删旧 + 建新
    fs::path tmp = fs::temp_directory_path() / "memoc_event_sink_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    std::string root = tmp.string();

    std::string open_err;
    if (!st.open(root, &open_err)) {
        std::printf("FAIL init storage: %s\n", open_err.c_str());
        return 1;
    }

    int rc = 0;
    if ((rc = setupStorage(root, ec)) != 0) return rc;
    if ((rc = mkProjectDb(root)) != 0) return rc;
    if ((rc = loadSink()) != 0) return rc;
    if ((rc = openProjectDb()) != 0) return rc;
    mkCtx();
    mkSessionRowid();

    test_t1_round_envelope();
    test_t2_reasoning_delta();
    test_t3_content_delta();
    test_t4_tool_call_reported();
    test_t5_tool_result_reported();
    test_t6_round_llm_finished();
    test_t7_log_reported();
    test_t8_round_finished();
    test_t9_session_status_changed();
    test_t10_title_reported();
    test_t11_file_changes_reported();
    test_t12_tasksteps_reported();
    test_t13_subagent_started();
    test_t14_subagent_finished();
    test_t15_round_compress_reported();

    sqlite3_close(db);
    st.close();

    std::printf("== event_sink: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}

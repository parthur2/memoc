// test_project_full.cpp —— project 库 6 Store 共 26 个新增 API 的运行时验证
// 覆盖：SessionStore 5 / MessageStore 5 / RoundStore 4 / ToolCallStore 4 / OpLogStore 4 / SubAgentStore 4。
// 各 Store 逐项口径见 test/index.md「storage/」行。
#include <cstdio>
#include <stdexcept>
#include <filesystem>
#include <string>
#include <vector>

#include <sqlite3.h>

#include "support/path_util.h"

#include "storage/model/entity/message.h"
#include "storage/model/entity/op_log.h"
#include "storage/model/entity/round.h"
#include "storage/model/entity/session.h"
#include "storage/model/entity/tool_call.h"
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
    void eqI(long long got, long long want, const std::string& what) {
        req(got == want, what + "=" + std::to_string(want), std::to_string(got));
    }
    void eqStr(const std::string& got, const std::string& want, const std::string& what) {
        req(got == want, what + "=" + want, got);
    }
    void eqSz(size_t got, size_t want, const std::string& what) {
        req(got == want, what + "=" + std::to_string(want), std::to_string(got));
    }
    void report() {
        ++g_total;
        if (ok) std::printf("PASS %s\n", name);
        else { ++g_fail; std::printf("FAIL %s — %s\n", name, why.c_str()); }
        std::fflush(stdout);
    }
};

static fs::path P(const std::string& s) { return memoc::util::utf8Path(s); }

// 测试运行目录：**基于 exe 位置自定位**（向上找到含 test/scripts 的仓库根）。
// 🔴 不能写死绝对路径：git worktree 里跑时会把库建到主仓库目录 ⇒ 与主仓库旧 schema 混用 ⇒ 崩溃。
static std::string runRoot() {
    // 源文件路径（编译期常量）⇒ 自定位到仓库根（__FILE__ 形如 .../test/scripts/storage/x.cpp）。
    std::error_code ec;
    fs::path dir = fs::path(memoc::util::utf8Path(std::string(__FILE__))).parent_path();
    for (int i = 0; i < 8 && !dir.empty(); ++i) {
        if (fs::exists(dir / "test" / "scripts" / "storage")) {
            return (dir / "test" / "scripts" / "storage" / "_run").string();
        }
        dir = dir.parent_path();
    }
    return (fs::temp_directory_path() / "memoc_storage_run").string();
}

static std::string freshRoot(const std::string& tag) {
    const std::string root = runRoot() + "/" + tag;
    std::error_code ec;
    fs::remove_all(P(root), ec);
    fs::create_directories(P(root), ec);
    return root;
}

static bool openSt(const std::string& root) {
    std::string err;
    return agent::storage::Storage::instance().open(root, &err);
}

// 建项目 + project.db + DDL（完整 DDL，所有 7 张表）
static long long mkProjectWithDdl(const std::string& root, const std::string& tag) {
    auto& st = agent::storage::Storage::instance();
    std::string err;
    long long pid = st.projects().ensureProject(1, "/" + tag, tag, &err);
    if (pid <= 0) return 0;
    std::error_code ec;
    std::string pdir = root + "/1/" + std::to_string(pid);
    fs::create_directories(P(pdir), ec);
    std::string pdb_path = pdir + "/project.db";
    sqlite3* pdb = nullptr;
    if (sqlite3_open(pdb_path.c_str(), &pdb) != SQLITE_OK) {
        if (pdb) sqlite3_close(pdb);
        return 0;
    }
    // Worker-7 修复后用项目库的完整 DDL(kProjectDdl)直接 execMulti 一遍建表 + 索引。
    // 不再拆 single_ddls[] 手动建表。
    char* e = nullptr;
    sqlite3_exec(pdb, agent::storage::model::schema::kProjectDdl, nullptr, nullptr, &e);
    if (e) { std::printf("DDL err: %s\n", e); sqlite3_free(e); }
    // 强制 checkpoint
    sqlite3_exec(pdb, "PRAGMA wal_checkpoint(TRUNCATE);", nullptr, nullptr, nullptr);
    sqlite3_close(pdb);
    return pid;
}

// ---------- SessionStore (4 new + touch) ----------
static void test_session_full(long long pid) {
    Checker c{"SE_5_api"};
    auto& se = agent::storage::Storage::instance().sessions(pid);
    using agent::storage::model::entity::ConversationRow;
    using agent::storage::model::SessionSpec;
    std::string err;

    SessionSpec spec;
    spec.project_id = pid;
    spec.conversation_id = "cid-test";
    spec.title = "title-1";
    long long sid1 = se.createSession(spec, &err);
    c.req(sid1 > 0, "createSession sid1", std::to_string(sid1));

    // getSession
    ConversationRow row;
    c.req(se.getSession(pid, sid1, &row, &err), "getSession 存在", err);
    c.eqStr(row.title, "title-1", "getSession.title");

    // listByStatus
    auto rows = se.listByStatus(pid, 0, &err);
    bool found = false;
    for (auto& r : rows) if (r.conv_id == sid1) found = true;
    c.req(found, "listByStatus 包含 sid1", "missing");
    c.eqI((long long)rows.size(), 1, "listByStatus 数量");

    // setConfig
    c.req(se.setConfig(pid, sid1, R"({"title_locked":true,"agent_name":"a1"})", &err),
           "setConfig ok", err);
    c.req(se.getSession(pid, sid1, &row, &err), "getSession after setConfig", err);
    c.req(row.config.find("title_locked") != std::string::npos,
           "config 已更新", row.config);

    // touch (已存在)
    long long prev_lu = row.lastupdate;
    c.req(se.touch(pid, sid1, &err), "touch ok", err);
    c.req(se.getSession(pid, sid1, &row, &err), "getSession after touch", err);
    c.req(row.lastupdate >= prev_lu, "lastupdate 推进",
           std::to_string(prev_lu) + "->" + std::to_string(row.lastupdate));

    // purgeSession（会话行 + 5 张子表行；本会话没有子表行 ⇒ 0 行不算失败）
    c.req(se.purgeSession(pid, sid1, &err), "purgeSession ok", err);
    c.req(!se.getSession(pid, sid1, &row, &err), "getSession 应找不到", "仍存在");

    c.report();
}

// ---------- MessageStore (5) ----------
static void test_message_full(long long pid, long long sid) {
    Checker c{"MS_5_api"};
    auto& ms = agent::storage::Storage::instance().messages(pid);
    using agent::storage::model::entity::MessageRow;
    std::string err;

    long long mid1 = ms.append(pid, sid, "cid-test", 0, "user", "hello user",
                                "", "model-x", &err);
    long long mid2 = ms.append(pid, sid, "cid-test", 0, "assistant", "hi assistant",
                                "summary-1", "model-x", &err);
    c.req(mid1 > 0 && mid2 > 0, "append x2", "e=");

    // get
    MessageRow mr;
    c.req(ms.get(pid, mid1, &mr, &err), "get msg1 ok", err);

    // markStatus
    c.req(ms.markStatus(pid, mid1, 1, &err), "markStatus ok", err);
    c.req(ms.get(pid, mid1, &mr, &err), "get after markStatus", err);

    // listByRunStatus
    auto by_rs = ms.listByRunStatus(pid, 1, &err);
    bool found = false;
    for (auto& r : by_rs) if (r.session_id == sid) found = true;
    c.req(found, "listByRunStatus=1 包含 mid1", "missing");

    // listSince (取个 future 时间戳应取 0 条；取 0 应取所有)
    auto since_all = ms.listSince(pid, sid, 0, &err);
    c.req(since_all.size() >= 2, "listSince(0) >= 2", std::to_string(since_all.size()));

    // deleteByConv → 删该 convId 下所有消息
    c.req(ms.deleteByConv(pid, sid, &err), "deleteByConv ok", err);
    auto after = ms.listSince(pid, sid, 0, &err);
    c.eqSz(after.size(), 0, "deleteByConv 后 0 条");

    c.report();
}

// ---------- RoundStore (4) ----------
static void test_round_full(long long pid, long long sid) {
    Checker c{"RD_4_api"};
    auto& rd = agent::storage::Storage::instance().rounds(pid);
    using agent::storage::model::entity::RoundRow;
    std::string err;

    // RoundModel::ensure(pid, cid, round_no, subid, messageId, model_id, sys, user)
    // round_no / subid / messageId 是三个独立 ID:r=轮次序号,s=子 agent 序号,m=消息 ID。
    // 主会话:subid=0;messageId 可为 0(落库独立测试)。
    long long rid1 = rd.ensure(pid, sid, /*round_no=*/1, /*subid=*/0, /*messageId=*/0,
                               "model-x", "sys", "user msg", &err);
    long long rid2 = rd.ensure(pid, sid, /*round_no=*/2, /*subid=*/0, /*messageId=*/0,
                               "model-x2", "sys2", "u2", &err);
    c.req(rid1 > 0 && rid2 > 0, "ensure rounds", "e=");

    // 🔴 轮次行按**业务键** (convId, subid, round_no) 寻址；round_no = 会话累计轮号，
    //    不是 roundlist.id（那是项目内全局自增 PK，与轮号不是一回事）。
    RoundRow rr;
    c.req(rd.get(pid, sid, /*subid=*/0, /*round_no=*/1, &rr, &err), "get(round_no=1)", err);
    c.eqStr(rr.systemmsg, "sys", "systemmsg");

    // markEnd
    long long end_ts = 1234567890000LL;
    c.req(rd.markEnd(pid, sid, /*subid=*/0, /*round_no=*/1, end_ts, &err), "markEnd ok", err);
    c.req(rd.get(pid, sid, /*subid=*/0, /*round_no=*/1, &rr, &err), "get after markEnd", err);
    c.eqI(rr.lastupdate, end_ts, "lastupdate=end_ts");

    // listByRound (按 sub_id 过滤)
    auto rs = rd.listByRound(pid, sid, 0, 0, &err);
    c.req(rs.size() >= 2, "listByRound(subid=0) >= 2",
           std::to_string(rs.size()));

    // deleteByConv
    c.req(rd.deleteByConv(pid, sid, &err), "deleteByConv ok", err);
    c.req(!rd.get(pid, sid, /*subid=*/0, /*round_no=*/1, &rr, &err), "get after delete 找不到", "仍存在");

    c.report();
}

// ---------- ToolCallStore (4) ----------
static void test_toolcall_full(long long pid, long long sid) {
    Checker c{"TC_4_api"};
    auto& tc = agent::storage::Storage::instance().toolcalls(pid);
    using agent::storage::model::entity::ToolCallRow;
    using agent::storage::model::ToolCallSpec;
    std::string err;

    ToolCallSpec sp1; sp1.tool_name = "bash"; sp1.input = "ls"; sp1.output = "ok";
    long long tid = tc.append(pid, sid, 1, 0, 0, sp1, &err);
    c.req(tid > 0, "append tool", std::to_string(tid));

    // get
    ToolCallRow tr;
    c.req(tc.get(pid, tid, &tr, &err), "get tool", err);
    c.eqStr(tr.tool_name, "bash", "tool_name");

    // setResult (改 output + status + errormsg + durations_ms)
    c.req(tc.setResult(pid, tid, "updated output", "done", "no err", 999, &err),
           "setResult ok", err);
    c.req(tc.get(pid, tid, &tr, &err), "get after setResult", err);
    c.eqStr(tr.output, "updated output", "output");
    c.eqStr(tr.status, "done", "status");
    c.eqI(tr.durations_ms, 999, "durations_ms");

    // listByRound (会话 + subid=0 + roundid=1)
    auto rs = tc.listByRound(pid, sid, 0, 1, &err);
    c.req(rs.size() >= 1, "listByRound size", std::to_string(rs.size()));

    // deleteByConv
    c.req(tc.deleteByConv(pid, sid, &err), "deleteByConv ok", err);
    c.req(!tc.get(pid, tid, &tr, &err), "get after delete 找不到", "仍存在");

    c.report();
}

// ---------- OpLogStore (4) ----------
static void test_oplog_full(long long pid, long long sid) {
    Checker c{"OL_4_api"};
    auto& ol = agent::storage::Storage::instance().oplogs(pid);
    using agent::storage::model::entity::OpLogRow;
    std::string err;

    ol.append(pid, sid, 0, 1, "info", "hello", &err);
    ol.append(pid, sid, 0, 1, "warn", "watch out", &err);
    ol.append(pid, sid, 0, 1, "error", "boom", &err);

    // listBy
    auto rows = ol.listBy(pid, sid, 100, &err);
    c.eqSz(rows.size(), 3, "listBy size");

    // listByLevel
    auto warns = ol.listByLevel(pid, sid, "warn", &err);
    c.eqSz(warns.size(), 1, "listByLevel=warn size");

    // listByRound
    auto round1 = ol.listByRound(pid, 1, &err);
    c.eqSz(round1.size(), 3, "listByRound=1 size");

    // deleteByConv
    c.req(ol.deleteByConv(pid, sid, &err), "deleteByConv ok", err);
    auto after = ol.listBy(pid, sid, 100, &err);
    c.eqSz(after.size(), 0, "deleteByConv 后 0 条");

    c.report();
}

// ---------- SubAgentStore (4) ----------
static void test_subagent_full(long long pid, long long sid) {
    Checker c{"SA_4_api"};
    auto& sa = agent::storage::Storage::instance().subagents(pid);
    using agent::storage::model::entity::SubAgentRow;
    std::string err;

    long long subid = sa.create(pid, sid, "task1", "do it", &err);
    c.req(subid > 0, "create sub", std::to_string(subid));

    SubAgentRow sr;
    c.req(sa.get(pid, subid, &sr, &err), "get sub", err);
    c.eqStr(sr.title, "task1", "title");

    // setTitle
    c.req(sa.setTitle(pid, subid, "renamed", &err), "setTitle ok", err);
    c.req(sa.get(pid, subid, &sr, &err), "get after setTitle", err);
    c.eqStr(sr.title, "renamed", "title after rename");

    // setMType
    c.req(sa.setMType(pid, subid, 7, &err), "setMType ok", err);
    c.req(sa.get(pid, subid, &sr, &err), "get after setMType", err);
    c.eqI(sr.mtype, 7, "mtype");

    // deleteByConv
    c.req(sa.deleteByConv(pid, sid, &err), "deleteByConv ok", err);
    c.req(!sa.get(pid, subid, &sr, &err), "get after delete 找不到", "仍存在");

    c.report();
}

int main() {
    std::printf("=== test_project_full（project 库 6 Store = 26 API）===\n");
    std::fflush(stdout);

    const std::string root = freshRoot("pf6");
    std::printf("step: freshRoot=%s\n", root.c_str()); std::fflush(stdout);
    if (!openSt(root)) { std::printf("FAIL open\n"); return 1; }
    std::printf("step: opened\n"); std::fflush(stdout);

    long long pid = mkProjectWithDdl(root, "pf6");
    std::printf("step: project ready pid=%lld\n", pid); std::fflush(stdout);
    if (pid <= 0) { std::printf("FAIL mkProject\n"); return 1; }

    std::printf("step: before test_session_full\n"); std::fflush(stdout);
    try {
        test_session_full(pid);
    } catch (const std::exception& e) {
        std::printf("EXCEPTION in test_session_full: %s\n", e.what()); std::fflush(stdout);
        return 1;
    } catch (...) {
        std::printf("UNKNOWN EXCEPTION in test_session_full\n"); std::fflush(stdout);
        return 1;
    }
    std::printf("step: after test_session_full\n"); std::fflush(stdout);
    // 后面的测试各自创建 sid，通过 pre-create sid 共享
    std::string pre_err;
    long long sid = agent::storage::Storage::instance().sessions(pid).createSession(
        agent::storage::model::SessionSpec{pid, "cid-pf6-common", "common", 0, "/", 0, "off"},
        &pre_err);
    if (sid <= 0) { std::printf("FAIL pre-create sid (err=%s)\n", pre_err.c_str()); return 1; }
    std::printf("step: pre sid=%lld for shared tests\n", sid); std::fflush(stdout);
    test_message_full(pid, sid);
    test_round_full(pid, sid);
    test_toolcall_full(pid, sid);
    test_oplog_full(pid, sid);
    test_subagent_full(pid, sid);

    agent::storage::Storage::instance().close();
    std::printf("=== 汇总：%d 项，失败 %d ===\n", g_total, g_fail);
    return g_fail;
}

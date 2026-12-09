// test_midware_store.cpp —— midware 存储适配层行为验证（写接口落库 / 读侧同源 / 级联删除 / 队列 / 模型 mid）。
// 被测对象：midware_storage_*（core/registry/provider/config/session/message/log/settings/queue）+ session_config。
// 覆盖 T1..T11：写接口 / 读侧 / session_count / 日志过滤 / 消息分页 / sweep / config 同源 / 级联删 / 队列 / insert_msg / model mid。
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "midware/_util/midware_storage.h"
#include "midware/_util/session_config.h"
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
    void eqStr(const std::string& got, const std::string& want, const std::string& what) {
        req(got == want, what + "=" + want, what + "=" + got);
    }
    void eqI(long long got, long long want, const std::string& what) {
        req(got == want, what + "=" + std::to_string(want), what + "=" + std::to_string(got));
    }
    void report() {
        ++g_total;
        if (ok) std::printf("PASS %s\n", name);
        else { ++g_fail; std::printf("FAIL %s — %s\n", name, why.c_str()); }
        std::fflush(stdout);
    }
};

// registry.projectlist.session_count 直读(验证 syncSessionCount 落库)
long long readSessionCount(long long pid, std::string* err) {
    auto& reg = agent::storage::Storage::instance().db().registry();
    auto rows = reg.query("SELECT session_count FROM projectlist WHERE project_id=?",
                           {agent::storage::db::Param::n(pid)}, err);
    if (err->size() || rows.empty()) return -1;
    if (!rows.front().has("session_count")) return -1;
    return std::atoll(rows.front().get("session_count").c_str());
}

// project 库某会话在指定表里的残留行数（直接读表 —— 最硬的断言，不靠上层接口的过滤）。
long long countRowsByConv(long long pid, const std::string& table, long long conv_id,
                          std::string* err) {
    auto& db = agent::storage::Storage::instance().db();
    auto rows = db.project(pid).query(
        "SELECT COUNT(*) AS cnt FROM " + table + " WHERE conv_id=?",
        {agent::storage::db::Param::n(conv_id)}, err);
    if (!err->empty() || rows.empty()) return -1;
    return std::atoll(rows.front().get("cnt").c_str());
}

// conversationlist 里的会话行是否还在
long long countConvRow(long long pid, long long sid, std::string* err) {
    auto& db = agent::storage::Storage::instance().db();
    auto rows = db.project(pid).query(
        "SELECT COUNT(*) AS cnt FROM conversationlist WHERE conv_id=?",
        {agent::storage::db::Param::n(sid)}, err);
    if (!err->empty() || rows.empty()) return -1;
    return std::atoll(rows.front().get("cnt").c_str());
}

// T1 5 个写接口返回 true(不再静默降级)
static void testT1(midware::Store& st, long long pid, const std::string& sid, std::string& err) {
    Checker c{"T1 five writers return true", true, {}};
    c.req(st.setSessionState(pid, sid, "active", &err), "setSessionState ok", err);
    c.req(st.setSessionMcpStatus(pid, sid, "ready", &err), "setSessionMcpStatus ok", err);
    c.req(st.setSessionComposer(pid, sid, "{\"draft\":\"hi\"}", &err),
          "setSessionComposer ok", err);
    c.req(st.setSessionModelId(pid, sid, 42, &err), "setSessionModelId ok", err);
    c.req(st.sessionEditState(pid, sid, 1, &err), "sessionEditState ok", err);
    c.report();
}

// T2 读侧取回(读写同源)
static void testT2(midware::Store& st, long long pid, const std::string& sid, midware::SessionSpec& spec, std::string& err) {
    Checker c{"T2 config readback", true, {}};
    midware::SessionRow row;
    c.req(st.getSession(pid, sid, &row, &err), "getSession ok", err);
    c.eqStr(row.state, "active", "state");
    c.eqStr(row.mcp_status, "ready", "mcp_status");
    c.eqI(row.window_id, 7, "window_id(创建时的值未被覆盖)");
    c.eqI(row.agent_id, spec.agent_id, "agent_id");
    c.eqStr(row.cwd, spec.cwd, "cwd");
    auto cfg = midware::SessionConfig::parse(row.config);
    c.eqI(cfg.getInt("model_id"), 42, "model_id");
    c.eqI(cfg.getInt("edit_state"), 1, "edit_state");
    c.req(cfg.has("composer"), "composer 键存在", row.config);
    c.report();
}

// T2b 空草稿 = **删键**（不是写一个空串）。
// 🔴 写侧写空串 ⇒ 读侧把「键存在但值是空串」当非法 JSON ⇒ 每次打开会话都刷一条 warn。
static void testT2b(midware::Store& st, long long pid, const std::string& sid, std::string& err) {
    Checker c{"T2b 空草稿删键（不写空串）", true, {}};
    c.req(st.setSessionComposer(pid, sid, "", &err), "写空草稿 ok", err);
    midware::SessionRow row;
    c.req(st.getSession(pid, sid, &row, &err), "getSession ok", err);
    auto cfg = midware::SessionConfig::parse(row.config);
    c.req(!cfg.has("composer"), "composer 键已删除", row.config);
    // 其它键不能被连带清掉。
    c.eqI(cfg.getInt("model_id"), 42, "model_id 仍在");
    c.eqStr(cfg.getStr("state"), "active", "state 仍在");
    // 写回非空草稿 ⇒ 键又出现（读写同源）。
    c.req(st.setSessionComposer(pid, sid, "{\"text\":\"hi\"}", &err), "写非空草稿 ok", err);
    c.req(st.getSession(pid, sid, &row, &err), "getSession ok", err);
    auto cfg2 = midware::SessionConfig::parse(row.config);
    c.req(cfg2.has("composer"), "composer 键回来了", row.config);
    c.report();
}

// T3 syncSessionCount(nullptr) 自动统计
static void testT3(midware::Store& st, long long pid, midware::SessionSpec& spec, std::string& err) {
    Checker c{"T3 syncSessionCount auto count", true, {}};
    st.createSession([&] {
        midware::SessionSpec s2 = spec;
        s2.conversation_id = "conv-mw-0002";
        return s2;
    }(), &err);
    c.req(st.syncSessionCount(pid, nullptr, &err), "syncSessionCount ok", err);
    c.eqI(readSessionCount(pid, &err), 2, "projectlist.session_count");
    c.report();
}

// T4 listSessionLogs:types 过滤 + LIMIT
static void testT4(midware::Store& st, long long pid, const std::string& cid, std::string& err) {
    Checker c{"T4 listSessionLogs types + limit", true, {}};
    st.appendOpLog(pid, cid, 1, 1, "info", "oplog-line", &err);
    midware::ToolCallSpec tc;
    tc.tool_name = "file_read";
    tc.input = "{}";
    tc.output = "tool-output";
    tc.status = "done";
    st.appendToolCall(pid, cid, 1, tc, &err);
    const long long rid = st.ensureRoundLLM(pid, cid, 1, "m", "sys", "usr", &err);
    c.req(rid > 0, "ensureRoundLLM ok", err);
    // 🔴 appendSessionLog 的 round 参数是**会话累计轮号**（不是 roundlist.id）。
    st.appendSessionLog(pid, cid, /*round_no=*/1, "content", "assistant-text", 0, &err);

    auto all = st.listSessionLogs(pid, cid, {}, 100, &err);
    c.eqI((long long)all.size(), 3, "全部日志条数");
    auto only_tool = st.listSessionLogs(pid, cid, {"tool"}, 100, &err);
    c.eqI((long long)only_tool.size(), 1, "types=[tool] 条数");
    if (!only_tool.empty()) c.eqStr(only_tool[0].log_type, "tool", "log_type");
    auto capped = st.listSessionLogs(pid, cid, {}, 1, &err);
    c.eqI((long long)capped.size(), 1, "LIMIT 1 条数");
    c.req(!capped.empty() && capped[0].log_type == "content",
          "LIMIT 取最近一条=content", capped.empty() ? "" : capped[0].log_type);
    c.report();
}

// T5 消息按会话行号过滤 + 翻页
static void testT5(midware::Store& st, long long pid, long long rowid, const std::string& sid, const std::string& cid, std::string& err) {
    Checker c{"T5 listMessages filter + paging", true, {}};
    for (int i = 0; i < 5; ++i) {
        st.appendMessage(pid, rowid, cid, i + 1, i % 2 == 0 ? "user" : "assistant",
                         "msg-" + std::to_string(i), "sum", "m", &err, nullptr);
    }
    auto msgs = st.listMessages(pid, sid, 0, true, &err);
    c.eqI((long long)msgs.size(), 5, "本会话消息数");
    // 首页 = 最近 2 条(升序返回)
    bool more = false;
    auto page = st.listMessagesPage(pid, sid, 0, 2, true, &more, &err);
    c.eqI((long long)page.size(), 2, "首页条数");
    c.eqI(page.size() > 1 ? page[1].message_row_id : -1, 5, "首页最后一条 id");
    c.req(more, "首页还有更早的行", "has_more=false");
    // 往前翻一页(before_id = 首页最早那条)
    bool more2 = false;
    auto older = st.listMessagesPage(pid, sid, page.front().message_row_id, 2, true, &more2, &err);
    c.eqI((long long)older.size(), 2, "更早页条数");
    c.eqI(older.size() > 1 ? older[1].message_row_id : -1, 3, "更早页最后一条 id");
    c.req(more2, "更早页还有更早的行", "has_more=false");
    // 翻到最老
    bool more3 = false;
    auto oldest = st.listMessagesPage(pid, sid, older.front().message_row_id, 2, true, &more3, &err);
    c.eqI((long long)oldest.size(), 1, "最老页条数");
    c.req(!more3, "没有更早的行", "has_more=true");
    c.report();
}

// T6 sweep 统计口径
static void testT6(midware::Store& st, std::string& err) {
    Checker c{"T6 sweep report counts", true, {}};
    midware::RetentionConfig cfg;
    cfg.keep_days = 0;
    cfg.include_empty = true;
    auto rep = st.sweep(cfg, &err);
    c.req(rep.error.empty(), "sweep 无错误", rep.error);
    c.req(rep.projects_visited >= 1, "projects_visited>=1",
          std::to_string(rep.projects_visited));
    c.report();
}

// T7 SessionConfig 读写同源
static void testT7(std::string& err) {
    Checker c{"T7 SessionConfig parse/serialize", true, {}};
    auto bad = midware::SessionConfig::parse("{not json");
    c.eqStr(bad.toJson(), "{}", "非法 JSON → 空对象");
    auto c2 = midware::SessionConfig::parse("{\"a\":1,\"keep\":\"x\"}");
    c2.setStr("b", "y");
    c2.setInt("n", 7);
    c2.setBool("z", true);
    auto out = midware::SessionConfig::parse(c2.toJson());
    c.eqI(out.getInt("a"), 1, "保留未知键 a");
    c.eqStr(out.getStr("keep"), "x", "保留未知键 keep");
    c.eqStr(out.getStr("b"), "y", "setStr");
    c.eqI(out.getInt("n"), 7, "setInt");
    c.req(out.getBool("z"), "setBool", "false");
    c.report();
}

// T8 会话级联真删：会话行 + messagelist/roundlist/toolcalls/oplogs/subagentlist 一起删
static void testT8(midware::Store& st, long long pid, midware::SessionSpec& spec, std::string& err) {
    Checker c{"T8 purgeSession cascade", true, {}};
    // 陪跑会话（不该被误删）
    midware::SessionSpec keep_spec = spec;
    keep_spec.conversation_id = "conv-mw-keep";
    const long long keep_rowid = st.createSession(keep_spec, &err);
    st.appendMessage(pid, keep_rowid, keep_spec.conversation_id, 1, "user",
                     "keep-msg", "sum", "m", &err, nullptr);

    // 目标会话：先把 5 张子表都落上行
    midware::SessionSpec tgt_spec = spec;
    tgt_spec.conversation_id = "conv-mw-purge";
    const long long tgt_rowid = st.createSession(tgt_spec, &err);
    const std::string tgt_cid = tgt_spec.conversation_id;
    st.appendMessage(pid, tgt_rowid, tgt_cid, 1, "user", "purge-msg", "sum", "m", &err, nullptr);
    st.ensureRoundLLM(pid, tgt_cid, 1, "m", "sys", "usr", &err);
    // 🔴 appendSessionLog 的 round 参数是**会话累计轮号**（不是 roundlist.id）。
    st.appendSessionLog(pid, tgt_cid, /*round_no=*/1, "content", "assistant-text", 0, &err);
    st.appendOpLog(pid, tgt_cid, 1, 1, "info", "oplog-line", &err);
    midware::ToolCallSpec tc;
    tc.tool_name = "file_read";
    tc.input = "{}";
    tc.output = "tool-output";
    tc.status = "done";
    st.appendToolCall(pid, tgt_cid, 1, tc, &err);
    agent::storage::Storage::instance().subagents(pid).create(pid, tgt_rowid, "sub", "m", &err);
    // 落库前提：5 张子表都有行（否则「删干净了」是空断言）
    for (const char* t : {"messagelist", "roundlist", "toolcalls", "oplogs", "subagentlist"})
        c.req(countRowsByConv(pid, t, tgt_rowid, &err) > 0,
              std::string(t) + " 落库前提",
              std::to_string(countRowsByConv(pid, t, tgt_rowid, &err)) + " err=" + err);

    // 删
    c.req(st.purgeSession(pid, std::to_string(tgt_rowid), &err), "purgeSession ok", err);
    // 6 张表都不该再有该会话的行
    c.eqI(countConvRow(pid, tgt_rowid, &err), 0, "conversationlist 残留行数");
    for (const char* t : {"messagelist", "roundlist", "toolcalls", "oplogs", "subagentlist"})
        c.eqI(countRowsByConv(pid, t, tgt_rowid, &err), 0,
              std::string(t) + " 残留行数");
    // 别的会话不受影响
    c.eqI(countConvRow(pid, keep_rowid, &err), 1, "陪跑会话行应保留");
    c.eqI(countRowsByConv(pid, "messagelist", keep_rowid, &err), 1, "陪跑会话消息应保留");
    // 幂等：再删一次不报错（0 行不算失败）
    c.req(st.purgeSession(pid, std::to_string(tgt_rowid), &err), "重复 purge 不报错", err);
    c.report();
}

// T9 队列(Store 层)：入队追加队尾不插队 / 编辑不改 sort / 标记 / 删 / 会话隔离
static void testT9(midware::Store& st, long long pid, long long rowid, midware::SessionSpec& spec, std::string& err) {
    Checker c{"T9 queue store semantics", true, {}};
    const long long q1 = st.addQueueItem(pid, rowid, 11, 1, "队列一", &err);
    const long long q2 = st.addQueueItem(pid, rowid, 22, 1, "队列二", &err);
    c.req(q1 > 0 && q2 > 0, "两次入队成功", err);
    auto rows = st.listQueueItems(pid, rowid, &err);
    c.eqI((long long)rows.size(), 2, "队列条数");
    if (rows.size() == 2) {
        c.eqI(rows[0].id, q1, "队首=先入队那条(不插队)");
        c.eqStr(rows[0].message, "队列一", "队首文本");
        c.eqI(rows[0].mid, 11, "队首 mid");
        c.eqI(rows[0].msgtype, 1, "msgtype 默认 1");
        c.eqI(rows[0].msgflag, 0, "msgflag 默认 0");
        c.eqI(rows[0].sort, 1, "队首 sort");
        c.eqI(rows[1].id, q2, "第二条 id");
        c.eqI(rows[1].sort, 2, "第二条 sort");
    }
    auto dbrows = agent::storage::Storage::instance().db().project(pid).query(
        "SELECT COUNT(*) AS cnt FROM messagequeuelist WHERE conv_id=?",
        {agent::storage::db::Param::n(rowid)}, &err);
    c.eqI(dbrows.empty() ? -1 : std::atoll(dbrows.front().get("cnt").c_str()),
          2, "messagequeuelist 表行数");
    c.req(st.updateQueueItem(pid, rowid, q1, "队列一改", &err), "updateQueueItem ok", err);
    rows = st.listQueueItems(pid, rowid, &err);
    c.eqStr(rows.empty() ? "" : rows.front().message, "队列一改", "编辑后文本");
    c.eqI(rows.empty() ? -1 : rows.front().sort, 1, "编辑不改 sort");
    c.req(st.setQueueFlag(pid, rowid, q2, 1, &err), "setQueueFlag ok", err);
    rows = st.listQueueItems(pid, rowid, &err);
    c.eqI(rows.size() > 1 ? rows[1].msgflag : -1, 1, "第二条 msgflag=1");
    midware::SessionSpec other = spec;
    other.conversation_id = "conv-mw-qother";
    const long long other_rowid = st.createSession(other, &err);
    c.eqI((long long)st.listQueueItems(pid, other_rowid, &err).size(), 0,
          "别的会话看不到本会话队列");
    c.req(st.removeQueueItems(pid, rowid, {q1, q2}, &err), "removeQueueItems ok", err);
    c.eqI((long long)st.listQueueItems(pid, rowid, &err).size(), 0, "删干净");
    err.clear();
    c.req(!st.removeQueueItem(pid, rowid, q1, &err), "删不存在的行应失败", err);
    c.report();
}

// T10 插入信息落 roundlist.insert_msg：一个提问拆多执行轮时只写第一行
static void testT10(midware::Store& st, long long pid, long long rowid, const std::string& cid, std::string& err) {
    Checker c{"T10 setRoundInsertMsg", true, {}};
    long long msg_id = 0;
    st.appendMessage(pid, rowid, cid, 1, "user", "提问", "sum", "m", &err, &msg_id);
    auto& rounds = agent::storage::Storage::instance().rounds(pid);
    rounds.ensure(pid, rowid, 1, 0, msg_id, "m", "sys", "usr", &err);
    rounds.ensure(pid, rowid, 2, 0, msg_id, "m", "sys", "usr", &err);
    c.req(st.setRoundInsertMsg(pid, rowid, msg_id, "补充信息", &err),
          "setRoundInsertMsg ok", err);
    auto rows = agent::storage::Storage::instance().db().project(pid).query(
        "SELECT round_no, insert_msg FROM roundlist"
        " WHERE conv_id=? AND msg_id=? ORDER BY round_no",
        {agent::storage::db::Param::n(rowid), agent::storage::db::Param::n(msg_id)}, &err);
    c.eqI((long long)rows.size(), 2, "本轮两行");
    if (rows.size() == 2) {
        c.eqStr(rows[0].get("insert_msg"), "补充信息", "第一行落 insert_msg");
        c.eqStr(rows[1].get("insert_msg"), "", "第二行不重复落");
    }
    c.report();
}

// T11 会话模型 mid 落库口径：config JSON 里 model_id 的值是数字（不是字符串）
static void testT11(midware::Store& st, long long pid, const std::string& sid, std::string& err) {
    Checker c{"T11 session model mid", true, {}};
    c.req(st.setSessionModelId(pid, sid, 7, &err), "setSessionModelId ok", err);
    midware::SessionRow row;
    c.req(st.getSession(pid, sid, &row, &err), "getSession ok", err);
    const size_t k = row.config.find("\"model_id\"");
    c.req(k != std::string::npos, "config 含 model_id 键", row.config);
    if (k != std::string::npos) {
        size_t p = row.config.find(':', k);
        while (p != std::string::npos && p + 1 < row.config.size()
               && std::isspace(static_cast<unsigned char>(row.config[p + 1]))) p++;
        const bool is_num = p != std::string::npos && p + 1 < row.config.size()
                            && row.config[p + 1] != '"';
        c.req(is_num, "model_id 的值是 JSON 数字", row.config.substr(k, 48));
    }
    auto cfg = midware::SessionConfig::parse(row.config);
    c.eqI(cfg.getInt("model_id"), 7, "model_id 读回");
    c.report();
}

// T12 端点落库口径：同路径二次保存是 UPSERT（不撞 UNIQUE）+ 每供应商只有一条默认端点
static void testT12(midware::Store& st, std::string& err) {
    Checker c{"T12 端点 UPSERT + 唯一默认端点", true, {}};
    midware::ProviderRow pr;
    pr.name = "mw_prov_ep";
    pr.display_name = "MW Provider EP";
    pr.api_type = "openai";
    pr.base_url = "http://127.0.0.1:8787/v1";
    pr.api_key = "sk-mw";
    const long long pid = st.saveProvider(&pr, &err);
    c.req(pid > 0, "saveProvider ok", err);
    midware::EndpointRow er;
    er.provider_id = pid;
    er.path = "/v1/chat/completions";
    er.label = "Chat";
    er.api_type = "openai";
    er.is_default = 1;
    er.status = 1;
    const long long eid1 = st.saveEndpoint(&er, &err);
    c.req(eid1 > 0, "首次保存端点 ok", err);
    er.label = "Chat Completions";
    const long long eid2 = st.saveEndpoint(&er, &err);
    c.req(eid2 > 0, "同路径二次保存 ok（UPSERT，不是 UNIQUE 冲突）", err);
    c.eqI(eid2, eid1, "端点行 id 不变");
    int defaults = 0;
    for (const auto& e : st.listEndpoints(pid)) if (e.is_default == 1) ++defaults;
    c.eqI(defaults, 1, "同供应商默认端点数量");
    c.eqStr(midware::defaultChatEndpointPath(pid, "http://127.0.0.1:8787/v1"), "/chat/completions",
            "默认端点路径（版本段去重后）");
    c.report();
}

// T13 会话行号口径：取回的 session_id 必须是 conversationlist 的真实行号（conv_id），不能是 0。
// 🔴 2026-10-29 回归：列名统一把 conversationlist.id 改成 conv_id，midware 适配层漏改这一处
//    ⇒ 取回 0 ⇒ 上层判「会话不存在」⇒ 同 cid 在未指定项目库(pid=0)重建一行、消息全落错库。
static void testT13(midware::Store& st, long long pid, long long rowid, const std::string& cid, std::string& err) {
    Checker c{"T13 会话行号取回真实行号", true, {}};
    midware::SessionRow row;
    c.req(st.findSessionByConversation(pid, cid, &row, &err), "findSessionByConversation ok", err);
    c.eqI(row.session_id, rowid, "findSessionByConversation 取回的 session_id");
    c.eqStr(row.conversation_id, cid, "conversation_id");
    auto rows = st.listSessions(pid, &err);
    bool found = false;
    for (const auto& s : rows) {
        if (s.conversation_id != cid) continue;
        found = true;
        c.eqI(s.session_id, rowid, "listSessions 取回的 session_id");
    }
    c.req(found, "listSessions 能列出该会话", "会话未出现在 listSessions 里");
    midware::SessionRow one;
    c.req(st.getSession(pid, std::to_string(rowid), &one, &err), "getSession ok", err);
    c.eqI(one.session_id, rowid, "getSession 取回的 session_id");
    c.report();
}

// T14 项目显示名：display_name 传空 ⇒ 自动取路径末段名（目录名）。
// 🔴 前端各入口不一定传名（Composer 项目下拉就是空串）⇒ 存空串会让项目列表显示成空行。
static void testT14(midware::Store& st, const std::string& root, std::string& err) {
    Checker c{"T14 display_name 空 ⇒ 取目录名", true, {}};
    const std::string dir = root + "/named_proj";
    const long long pid = st.ensureProject(1, dir, "", &err);
    c.req(pid > 0, "ensureProject(空名) ok", err);
    midware::ProjectRow pr;
    c.req(st.getProject(pid, &pr, &err), "getProject ok", err);
    c.eqStr(pr.display_name, "named_proj", "自动取的显示名");
    auto& reg = agent::storage::Storage::instance().db().registry();
    std::string e;
    reg.execute("UPDATE projectlist SET display_name='' WHERE project_id=?",
                {agent::storage::db::Param::n(pid)}, &e);
    const long long pid2 = st.ensureProject(1, dir, "", &err);
    c.eqI(pid2, pid, "同名路径复用同一行");
    midware::ProjectRow pr2;
    c.req(st.getProject(pid2, &pr2, &err), "getProject(2) ok", err);
    c.eqStr(pr2.display_name, "named_proj", "空名的既有行被补上目录名");
    c.report();
}

static int runSuite();

int main() {
    using midware::Store;
    try {
        return runSuite();
    } catch (const std::exception& ex) {
        std::printf("FAIL exception: %s\n", ex.what());
        std::fflush(stdout);
        return 99;
    } catch (...) {
        std::printf("FAIL unknown exception\n");
        std::fflush(stdout);
        return 99;
    }
}
static void runAllTests(midware::Store& st, long long pid, long long rowid, const std::string& sid, const std::string& cid, midware::SessionSpec& spec, const std::string& root, std::string& err) {
    testT1(st, pid, sid, err);
    testT2(st, pid, sid, spec, err);
    testT2b(st, pid, sid, err);
    testT3(st, pid, spec, err);
    testT4(st, pid, cid, err);
    testT5(st, pid, rowid, sid, cid, err);
    testT6(st, err);
    testT7(err);
    testT8(st, pid, spec, err);
    testT9(st, pid, rowid, spec, err);
    testT10(st, pid, rowid, cid, err);
    testT11(st, pid, sid, err);
    testT12(st, err);
    testT13(st, pid, rowid, cid, err);
    testT14(st, root, err);
}

// 登记一行 Agent 清单（测试环境没有部署目录 ⇒ 手工造一行 "default"）。
// 返回 agent_id（<=0 = 失败）。
static long long ensureDefaultAgent(std::string* err) {
    return agent::storage::Storage::instance().agents().ensureAgent("default", "default", err);
}

static int runSuite() {
    using midware::Store;

    fs::path tmp = fs::temp_directory_path() / "memoc_midware_store_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const std::string root = tmp.string();

    Store& st = Store::instance();
    std::string err;
    if (!st.open(root, &err)) {
        std::printf("FAIL store open: %s\n", err.c_str());
        return 1;
    }

    const long long pid = st.ensureProject(1, (root + "/proj").c_str(), "proj", &err);
    if (pid <= 0) {
        std::printf("FAIL ensureProject: %s\n", err.c_str());
        return 1;
    }
    // Agent 清单：测试环境没有部署目录（<exeDir>/.memoc/agent）⇒ 这里手工登记一行 "default"。
    std::string aerr;
    if (ensureDefaultAgent(&aerr) <= 0) {
        std::printf("FAIL ensureAgent: %s\n", aerr.c_str());
        return 1;
    }

    midware::SessionSpec spec;
    spec.project_id = pid;
    spec.conversation_id = "conv-mw-0001";
    spec.title = "";
    // 🔴 agent 归属存 **agent_id**（registry.db.agentlist 的自增 id）。
    spec.agent_id = agent::storage::Storage::instance().agents().agentIdByName("default");
    spec.cwd = (root + "/proj").c_str();
    spec.window_id = 7;
    spec.mcp_status = "off";
    const long long rowid = st.createSession(spec, &err);
    if (rowid <= 0) {
        std::printf("FAIL createSession: %s\n", err.c_str());
        return 1;
    }
    const std::string sid = std::to_string(rowid);
    const std::string cid = spec.conversation_id;

    runAllTests(st, pid, rowid, sid, cid, spec, root, err);

    st.close();
    std::printf("== midware_store: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}
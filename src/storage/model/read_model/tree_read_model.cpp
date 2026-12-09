// model/read_model/tree_read_model.cpp —— 会话树读模型实现
#include "read_model/tree_read_model.h"

#include "storage/db/db_types.h"

#include <cstdlib>

namespace agent::storage::model {

using agent::storage::db::Param;
using agent::storage::db::rowInt;
using agent::storage::db::rowInt64;
using agent::storage::db::rowStr;
namespace {

// 一行 messagelist → 消息行（会话树与单条消息详情共用同一份字段口径）。
SessionTreeMessage messageFromRow(const agent::storage::db::RawRow& r) {
    SessionTreeMessage m;
    m.message_id = rowInt64(r, "msg_id");
    m.model_id = rowStr(r, "model_id");
    m.message = rowStr(r, "message");
    m.summary = rowStr(r, "summary");
    m.tasksteps = rowStr(r, "tasksteps");
    m.result_summary = rowStr(r, "result_summary");
    m.result = rowStr(r, "result");
    m.file_changes = rowStr(r, "file_changes");
    m.createtime = rowInt64(r, "createtime");
    m.lastupdate = rowInt64(r, "lastupdate");
    m.runstatus = rowInt(r, "runstatus", 0);
    m.usage_tokens = rowInt64(r, "usage_tokens");
    m.performtk = std::atof(rowStr(r, "performtk", "0").c_str());
    m.sub_tokens = rowInt64(r, "sub_tokens");
    m.failed_tokens = rowInt64(r, "failed_tokens");
    return m;
}

// 一行 roundlist → 轮次行（conv_round 由 SQL 的 CASE 算好，见下方两处查询）。
SessionTreeRound roundFromRow(const agent::storage::db::RawRow& r) {
    SessionTreeRound d;
    d.message_id = rowInt64(r, "msg_id");
    d.round_id = rowInt64(r, "conv_round");
    d.sub_id = rowInt64(r, "subid");
    d.rtype = rowInt64(r, "rtype");
    d.ts_ms = rowInt64(r, "createtime");
    d.model_id = rowStr(r, "model_id");
    d.systemmsg = rowStr(r, "systemmsg");
    d.usermsg = rowStr(r, "usermsg");
    d.compressed_ctx = rowStr(r, "compressed_ctx");
    d.error = rowStr(r, "error");
    d.think = rowStr(r, "think");
    d.content = rowStr(r, "content");
    d.toolcalls = rowStr(r, "toolcalls");
    d.section = rowStr(r, "section");
    d.usage = rowStr(r, "usage");
    d.usage_tokens = rowInt64(r, "usage_tokens");
    d.performtk = std::atof(rowStr(r, "performtk", "0").c_str());
    return d;
}

// 轮次查询的**有效轮号**表达式（round_no>0 取之；老行回落会话内同 subid 的行序）。
// 🔴 两处查询（整会话 / 单条消息）必须用同一段 ⇒ 轮号口径不会分叉。
constexpr char kConvRoundCase[] =
    "CASE WHEN r.round_no > 0 THEN r.round_no ELSE"
    " (SELECT COUNT(*) FROM roundlist x"
    "   WHERE x.conv_id=r.conv_id AND x.subid=r.subid AND x.round_id<=r.round_id AND x.rtype=0) END AS conv_round";

// 读 messagelist：该会话的消息行（消息 = 一次提问 / 一次运行）。
bool loadMessages(agent::storage::db::Db& db, const std::string& conv_id,
                    SessionTree* out, std::string* err) {
    std::string e;
    auto rows = db.query(
        "SELECT m.msg_id, m.model_id, m.message, m.summary, m.tasksteps, m.result_summary, m.result,"
        "       m.file_changes, m.createtime, m.lastupdate, m.runstatus, m.usage_tokens, m.performtk,"
        "       COALESCE((SELECT SUM(s.usage_tokens) FROM subagentlist s"
        "                  WHERE s.conv_id=m.conv_id AND s.msg_id=m.msg_id),0) AS sub_tokens,"
        "       COALESCE((SELECT SUM(s.usage_tokens) FROM subagentlist s"
        "                  WHERE s.conv_id=m.conv_id AND s.msg_id=m.msg_id AND s.runstatus IN (3,4)),0) AS failed_tokens"
        "  FROM messagelist m JOIN conversationlist c ON c.conv_id=m.conv_id"
        " WHERE c.conversationId=? ORDER BY m.msg_id ASC", {Param::t(conv_id)}, &e);
    if (!e.empty()) { if (err) *err = e; return false; }
    out->messages.reserve(rows.size());
    for (auto& r : rows) out->messages.push_back(messageFromRow(r));
    return true;
}

// 读**一条** messagelist 行（按 msg_id 精确定位；没有这行 ⇒ false）。
bool loadMessageRow(agent::storage::db::Db& db, const std::string& conv_id, long long message_id,
                    SessionTreeMessage* out, std::string* err) {
    std::string e;
    auto rows = db.query(
        "SELECT m.msg_id, m.model_id, m.message, m.summary, m.tasksteps, m.result_summary, m.result,"
        "       m.file_changes, m.createtime, m.lastupdate, m.runstatus, m.usage_tokens, m.performtk,"
        "       COALESCE((SELECT SUM(s.usage_tokens) FROM subagentlist s"
        "                  WHERE s.conv_id=m.conv_id AND s.msg_id=m.msg_id),0) AS sub_tokens,"
        "       COALESCE((SELECT SUM(s.usage_tokens) FROM subagentlist s"
        "                  WHERE s.conv_id=m.conv_id AND s.msg_id=m.msg_id AND s.runstatus IN (3,4)),0) AS failed_tokens"
        "  FROM messagelist m JOIN conversationlist c ON c.conv_id=m.conv_id"
        " WHERE c.conversationId=? AND m.msg_id=?", {Param::t(conv_id), Param::n(message_id)}, &e);
    if (!e.empty()) { if (err) *err = e; return false; }
    if (rows.empty()) return false;
    *out = messageFromRow(rows[0]);
    return true;
}

// 🔴 轮次查询**带压缩标签行**（rtype=1）：日志页树要在它所属的轮次前画一条压缩分隔行。
//    压缩行与普通轮同 convId/subid/round_no ⇒ 两行的 conv_round 相同（都是 N）， //    前端靠 rtype 区分（rtype=1 的行不进轮次列表，改渲染成压缩标签）。
//    行序子查询只数普通轮（rtype=0）⇒ 压缩行不占会话内轮序号；只取**主会话**（subid=0）⇒ 子 Agent 的轮次不进主会话的树。
bool loadRounds(agent::storage::db::Db& db, const std::string& conv_id,
                 SessionTree* out, std::string* err) {
    std::string e;
    auto rows = db.query(
        "SELECT r.round_id, r.msg_id, r.subid, r.rtype, r.model_id, r.systemmsg, r.usermsg, r.compressed_ctx,"
        "       r.error, r.think, r.content, r.toolcalls, r.section, r.usage, r.createtime,"
        "       r.usage_tokens, r.performtk," + std::string(kConvRoundCase) +
        "  FROM roundlist r JOIN conversationlist c ON c.conv_id=r.conv_id"
        " WHERE c.conversationId=? AND r.subid=0 ORDER BY r.round_id ASC", {Param::t(conv_id)}, &e);
    if (!e.empty()) { if (err) *err = e; return false; }
    out->rounds.reserve(rows.size());
    for (auto& r : rows) out->rounds.push_back(roundFromRow(r));
    return true;
}

// 读 toolcalls：该会话各轮的工具调用行（工具卡片的头与入参 / 失败原因）。
// 🔴 只取主会话（subid=0）：子 Agent 的工具调用行不进主会话视图（主/子同轮号会撞车）。
bool loadTools(agent::storage::db::Db& db, const std::string& conv_id,
               SessionTree* out, std::string* err) {
    std::string e;
    auto rows = db.query(
        "SELECT t.toolcall_id, t.msg_id, t.roundid, t.tool_name, t.input, t.output, t.durations_ms,"
        "       t.status, t.errormsg, t.createtime"
        "  FROM toolcalls t JOIN conversationlist c ON c.conv_id=t.conv_id"
        " WHERE c.conversationId=? AND t.subid=0 ORDER BY t.toolcall_id ASC", {Param::t(conv_id)}, &e);
    if (!e.empty()) { if (err) *err = e; return false; }
    out->tools.reserve(rows.size());
    for (auto& r : rows) {
        SessionTreeTool t;
        t.message_id = rowInt64(r, "msg_id");
        t.round_id = rowInt64(r, "roundid");
        t.ts_ms = rowInt64(r, "createtime");
        t.durations_ms = rowInt64(r, "durations_ms");
        t.tool_name = rowStr(r, "tool_name");
        t.input = rowStr(r, "input");
        t.output = rowStr(r, "output");
        t.errormsg = rowStr(r, "errormsg");
        t.status = rowStr(r, "status");
        out->tools.push_back(std::move(t));
    }
    return true;
}

// 读 oplogs：该会话的运行事件行（前端按 messageId / roundId 归位）。
bool loadEvents(agent::storage::db::Db& db, const std::string& conv_id,
               SessionTree* out, std::string* err) {
    std::string e;
    auto rows = db.query(
        "SELECT o.oplog_id, o.msg_id, o.roundid, o.logtype, o.content, o.createtime"
        "  FROM oplogs o JOIN conversationlist c ON c.conv_id=o.conv_id"
        " WHERE c.conversationId=? ORDER BY o.oplog_id ASC", {Param::t(conv_id)}, &e);
    if (!e.empty()) { if (err) *err = e; return false; }
    out->events.reserve(rows.size());
    for (auto& r : rows) {
        SessionTreeEvent v;
        v.message_id = rowInt64(r, "msg_id");
        v.round_id = rowInt64(r, "roundid");
        v.ts_ms = rowInt64(r, "createtime");
        v.logtype = rowStr(r, "logtype");
        v.content = rowStr(r, "content");
        out->events.push_back(std::move(v));
    }
    return true;
}

}  // namespace

bool TreeReadModel::listSessionTree(long long pid, const std::string& conv_id,
                                    SessionTree* out, std::string* err) {
    if (!out) return true;
    out->messages.clear();
    out->rounds.clear();
    out->tools.clear();
    out->events.clear();
    auto& db = projectDb_(pid);
    if (!loadMessages(db, conv_id, out, err)) return false;
    if (!loadRounds(db, conv_id, out, err)) return false;
    if (!loadTools(db, conv_id, out, err)) return false;
    if (!loadEvents(db, conv_id, out, err)) return false;
    return true;
}

bool TreeReadModel::listMessage(long long pid, const std::string& conv_id, long long message_id,
                                SessionTreeMessage* out, std::string* err) {
    if (!out) return true;
    if (message_id <= 0) {
        if (err) *err = "listMessage: message_id 非法";
        return false;
    }
    auto& db = projectDb_(pid);
    if (!loadMessageRow(db, conv_id, message_id, out, err)) {
        if (err && err->empty()) *err = "listMessage: 该消息在本会话下不存在";
        return false;
    }
    return true;
}

}  // namespace agent::storage::model

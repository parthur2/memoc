// model/read_model/log_read_model.cpp —— 会话日志统一流（跨表读模型实现）
#include "read_model/log_read_model.h"

#include "storage/db/db_types.h"

#include <algorithm>

namespace agent::storage::model {

using agent::storage::db::Param;
using agent::storage::db::rowInt64;
using agent::storage::db::rowStr;

namespace {

// 日志统一流:oplogs + toolcalls + roundlist(think/content) src/seq 组成全序,排序稳定且可逆(SQL 取最近 max 行后回正升序)。
// 🔴 oplogs 分支的 status 由 logtype 派生：oplogs.logtype ∈ info|warn|error（落库侧写的就是级别）⇒ 告警页能直接按 status 分类；硬编码 'ok' 会让告警页永远空。
// 🔴 roundlist 分支带 rtype=0（只取普通轮）：压缩标签行的 think/content 是内部压缩的思考与摘要，不是助手正文；roundlist 与 toolcalls 分支都带 subid=0（只取主会话）：子 Agent 的轮次与工具调用行不进主会话日志流。
std::string buildSessionLogSql(const std::string& conv_id,
                             const std::vector<std::string>& types, int max,
                             std::vector<Param>* params) {
    const std::string sql =
        "SELECT log_type, content, ts_ms, round_no, status, tool_name, tool_input, tool_ms,"
        "       file_changes, errormsg, toolcall_id, tag FROM ("
        " SELECT 1 AS src, o.oplog_id AS seq, o.logtype AS log_type, o.content AS content,"
        "        o.createtime AS ts_ms, o.roundid AS round_no,"
        "        CASE o.logtype WHEN 'error' THEN 'error' WHEN 'warn' THEN 'loop'"
        "                      ELSE 'ok' END AS status,"
        "        '' AS tool_name, '' AS tool_input, 0 AS tool_ms, '' AS file_changes,"
        "        '' AS errormsg, 0 AS toolcall_id, '' AS tag"
        "   FROM oplogs o JOIN conversationlist c ON c.conv_id=o.conv_id WHERE c.conversationId=?"
        " UNION ALL"
        " SELECT 2, t.toolcall_id, 'tool', t.output, t.createtime, t.roundid, t.status,"
        "        t.tool_name, t.input, t.durations_ms, COALESCE(m.file_changes,''), t.errormsg,"
        "        t.toolcall_id, t.tag"
        "   FROM toolcalls t JOIN conversationlist c ON c.conv_id=t.conv_id"
        "   LEFT JOIN messagelist m ON m.msg_id=t.msg_id"
        "  WHERE c.conversationId=? AND t.subid=0"
        " UNION ALL"
        " SELECT 3, r.round_id, 'think', r.think, r.createtime, r.round_no, 'ok', '', '', 0, '', '', 0, ''"
        "   FROM roundlist r JOIN conversationlist c ON c.conv_id=r.conv_id"
        "  WHERE c.conversationId=? AND r.think!='' AND r.rtype=0 AND r.subid=0"
        " UNION ALL"
        " SELECT 4, r.round_id, 'content', r.content, r.createtime, r.round_no, 'ok', '', '', 0, '', '', 0, ''"
        "   FROM roundlist r JOIN conversationlist c ON c.conv_id=r.conv_id"
        "  WHERE c.conversationId=? AND r.content!='' AND r.rtype=0 AND r.subid=0)";
    *params = {Param::t(conv_id), Param::t(conv_id),
                Param::t(conv_id), Param::t(conv_id)};
    std::string full = sql;
    if (!types.empty()) {
        full += " WHERE log_type IN (";
        for (size_t i = 0; i < types.size(); ++i) {
            if (i) full += ",";
            full += "?";
            params->push_back(Param::t(types[i]));
        }
        full += ")";
    }
    full += " ORDER BY ts_ms DESC, src DESC, seq DESC";
    if (max > 0) {
        full += " LIMIT ?";
        params->push_back(Param::n((long long)max));
    }
    return full;
}

// 工具行额外带 tool_name / input / durations_ms / errormsg（历史工具卡片的头与入参、 以及**失败原因** —— 失败的工具常常 output 为空但 errormsg 有话） 以及本轮 file_changes（± 行数的真值）—— file_changes 挂在 messagelist 行上， 用 toolcalls.messageId 关联；messageId=0 时 LEFT JOIN 给空串（不编数）。
// 🔴 roundlist 分支取 r.round_no（会话累计轮号 = ctx.round_id = toolcalls.roundid = uipc 事件 r）—— 早前写死 0 ⇒ 日志页的轮次导航把每轮正文都归到 r0， 与 oplogs/toolcalls 行的轮号对不上。
std::vector<SessionLogRow> mapSessionLogRows(
        const std::vector<agent::storage::db::RawRow>& rows,
        long long pid, const std::string& conv_id) {
    std::vector<SessionLogRow> out;
    out.reserve(rows.size());
    for (auto& r : rows) {
        SessionLogRow l;
        l.conversation_id = conv_id;
        l.project_id = pid;
        l.round_id = rowInt64(r, "round_no");
        l.ts_ms = rowInt64(r, "ts_ms");
        l.log_type = rowStr(r, "log_type");
        l.content = rowStr(r, "content");
        l.status = rowStr(r, "status");
        l.tool_name = rowStr(r, "tool_name");
        l.tool_input = rowStr(r, "tool_input");
        l.tool_ms = rowInt64(r, "tool_ms");
        l.file_changes = rowStr(r, "file_changes");
        l.errormsg = rowStr(r, "errormsg");
        l.toolcall_id = rowInt64(r, "toolcall_id");
        l.tag = rowStr(r, "tag");
        out.push_back(std::move(l));
    }
    std::reverse(out.begin(), out.end());
    return out;
}

}  // namespace

std::vector<SessionLogRow> LogReadModel::listSessionLogs(
        long long pid, const std::string& conv_id,
        const std::vector<std::string>& types, int max, std::string* err) {
    std::vector<SessionLogRow> out;
    auto& db = projectDb_(pid);
    std::string e;
    std::vector<Param> params;
    std::string full = buildSessionLogSql(conv_id, types, max, &params);
    auto rows = db.query(full, params, &e);
    if (!e.empty()) { if (err) *err = e; return out; }
    return mapSessionLogRows(rows, pid, conv_id);
}

}  // namespace agent::storage::model

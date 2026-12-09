// midware/_util/midware_storage_log.cpp —— midware 存储适配层:会话日志 / 工具调用 / 操作日志 + 清扫
// 承载 sessionlog/toolcall/oplog 落库,以及超期会话 sweep 与已删会话 purge 的直查直删。
#include "midware/_util/midware_storage_impl.h"

namespace midware {

bool Store::appendSessionLog(long long pid, const std::string& cid, int round_no,
                             const std::string& log_type, const std::string& content,
                             long long message_id, std::string* err) {
    auto& db = agent::storage::Storage::instance().db();
    std::string e;
    if (log_type == "think" || log_type == "content") {
        // 走 roundlist.think / .content；按**业务键**定位行（会话行号 + 轮号 + 行类型）。
        // 🔴 round_no 是会话累计轮号，**不是** roundlist.id —— 老实现拿轮号当行号用，
        //    第 2 个会话起就会把内容写到别的会话的行上。
        // 🔴 rtype=0：只写**普通轮**。压缩标签行与普通轮同轮号 ⇒ 不带 rtype 会把
        //    助手正文/思考追加进压缩行（把「发给 LLM 的原文」冲掉）。
        const char* col = log_type == "think" ? "think" : "content";
        int rc = db.project(pid).execute(
            std::string("UPDATE roundlist SET ") + col + "=" + col + "||?, lastupdate=? "
            "  WHERE conv_id=(SELECT conv_id FROM conversationlist WHERE conversationId=?)"
            "    AND round_no=? AND rtype=0",
            {Param::t(content), Param::n(nowMs()), Param::t(cid), Param::n((long long)round_no)}, &e);
        if (rc < 0) { if (err) *err = e; return false; }
        return true;
    }
    // 其他类型走 oplogs
    int rc = db.project(pid).execute(
        "INSERT INTO oplogs(project_id, conv_id, msg_id, roundid, logtype, content, createtime) "
        "VALUES (?, (SELECT conv_id FROM conversationlist WHERE conversationId=?), ?, ?, ?, ?, ?)",
        {Param::n(pid), Param::t(cid), Param::n(message_id), Param::n((long long)round_no),
         Param::t(log_type), Param::t(content), Param::n(nowMs())}, &e);
    if (rc < 0) { if (err) *err = e; return false; }
    return true;
}

// ---- 工具调用 ----
long long Store::appendToolCall(long long pid, const std::string& cid, int round_no,
                                const ToolCallSpec& spec, std::string* err) {
    auto& db = agent::storage::Storage::instance().db();
    std::string e;
    int rc = db.project(pid).execute(
        "INSERT INTO toolcalls(project_id, conv_id, msg_id, roundid, tool_name, input, output, "
        "                     durations_ms, status, errormsg, createtime) "
        "VALUES (?, (SELECT conv_id FROM conversationlist WHERE conversationId=?), ?, ?, ?, ?, ?, ?, ?, ?, ?)",
        {Param::n(pid), Param::t(cid), Param::n(spec.message_id), Param::n((long long)round_no),
         Param::t(spec.tool_name), Param::t(spec.input), Param::t(spec.output),
         Param::n(spec.durations_ms), Param::t(spec.status), Param::t(spec.errormsg),
         Param::n(nowMs())}, &e);
    if (rc < 0) { if (err) *err = e; return -1; }
    return (long long)rc;
}

// ---- 操作日志 ----
long long Store::appendOpLog(long long pid, const std::string& cid, long long message_id, int round,
                             const std::string& logtype, const std::string& content,
                             std::string* err) {
    const long long conv_id = resolveConvRowId(pid, cid, err);
    if (conv_id <= 0) return -1;
    return agent::storage::Storage::instance().oplogs(pid).append(
        pid, conv_id, message_id, round, logtype, content, err);
}
bool Store::trimOpLogs(long long pid, long long keep, long long* deleted, std::string* err) {
    long long n = agent::storage::Storage::instance().oplogs(pid).trim(pid, (int)keep, err);
    if (deleted) *deleted = n;
    return n >= 0;
}

// ---- 收尾:sweep / purge ----
SweepReport Store::sweep(const RetentionConfig& cfg, std::string* err) {
    SweepReport rep;
    // 保留期清扫:扫所有 project,删掉 is_delete=1 且超过 keep_days 的会话,再清级联孤儿行
    auto& reg = agent::storage::Storage::instance().db().registry();
    std::string e;
    auto projs = reg.query("SELECT project_id FROM projectlist", P0(), &e);
    if (!e.empty()) { if (err) *err = e; rep.error = e; return rep; }
    const long long threshold = nowMs() - (long long)cfg.keep_days * 86400LL * 1000LL;
    for (auto& pr : projs) {
        const long long pid = getRowInt64(pr, "project_id");
        if (pid == 0) continue;
        ++rep.projects_visited;
        try {
            auto& db = agent::storage::Storage::instance().db();
            std::string e2;
            // include_empty=false → 只清"无消息"的软删会话
            std::string sql = "DELETE FROM conversationlist WHERE is_delete=1 AND lastupdate<?";
            if (!cfg.include_empty) {
                sql += " AND msg_id NOT IN (SELECT conv_id FROM messagelist)";
            }
            int n = db.project(pid).execute(sql, P1(threshold), &e2);
            if (n < 0) continue;
            rep.sessions_deleted += n;
            // 清级联:会话行已消失的孤儿行
            rep.messages_deleted += db.project(pid).execute(
                "DELETE FROM messagelist WHERE conv_id NOT IN (SELECT conv_id FROM conversationlist)",
                P0(), &e2);
            rep.rounds_deleted += db.project(pid).execute(
                "DELETE FROM roundlist WHERE conv_id NOT IN (SELECT conv_id FROM conversationlist)",
                P0(), &e2);
            rep.toolcalls_deleted += db.project(pid).execute(
                "DELETE FROM toolcalls WHERE conv_id NOT IN (SELECT conv_id FROM conversationlist)",
                P0(), &e2);
            rep.oplogs_deleted += db.project(pid).execute(
                "DELETE FROM oplogs WHERE conv_id NOT IN (SELECT conv_id FROM conversationlist)",
                P0(), &e2);
        } catch (...) {}
    }
    return rep;
}
bool Store::purgeDeletedSessions(const RetentionConfig& cfg, PurgeStat* out, std::string* err) {
    auto rep = sweep(cfg, err);
    if (out) {
        out->sessions = rep.sessions_deleted;
        out->messages = rep.messages_deleted;
        out->rounds = rep.rounds_deleted;
        out->toolcalls = rep.toolcalls_deleted;
        out->oplogs = rep.oplogs_deleted;
    }
    return rep.error.empty();
}

}  // namespace midware

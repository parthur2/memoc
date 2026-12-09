// midware/_util/midware_storage_session.cpp —— midware 存储适配层:会话(project 库)
// 承载会话增删改查与扩展元数据(state/mcp_status/composer/model_id/edit_state)写入 config JSON。
#include "midware/_util/midware_storage_impl.h"

namespace midware {

// 会话行的「主会话轮数」子查询(UI 的轮数列用)。
// 🔴 只数 subid=0 的普通轮：子 Agent 的轮次不占主会话轮号(文档 A11/L18)。
//    口径与 RoundModel::countMainByConv 一致(同一张 roundlist、同一组条件)。
const std::string kMainRoundCountSql =
    "(SELECT COUNT(*) FROM roundlist r WHERE r.conv_id=conversationlist.conv_id "
    " AND r.subid=0 AND r.rtype=0) AS round_count";

// ---- 会话 ----
long long Store::createSession(const SessionSpec& spec, std::string* err) {
    agent::storage::model::SessionSpec s;
    s.project_id = spec.project_id; s.conversation_id = spec.conversation_id;
    s.title = spec.title; s.agent_id = spec.agent_id; s.cwd = spec.cwd;
    s.window_id = spec.window_id; s.mcp_status = spec.mcp_status;
    return agent::storage::Storage::instance().sessions(spec.project_id).createSession(s, err);
}
bool Store::renameSession(long long pid, const std::string& sid, const std::string& title,
                          std::string* err) {
    // 用户手改标题 → 同时置 config.title_locked=1(之后自动标题不再覆盖)。
    // title_locked 的读写同源走 patchSessionConfig(见 midware/_util/session_config.h)。
    const bool ok = agent::storage::Storage::instance().sessions(pid).renameSession(
        pid, std::atoll(sid.c_str()), title, err);
    if (!ok) return false;
    std::string e;
    if (!patchSessionConfig(pid, sid,
                            [&](SessionConfig& c) { c.setBool("title_locked", true); }, &e)) {
        // title 已改成功;锁标记写失败只提示,不回滚标题
        if (err) *err = "renameSession: title 已写, title_locked 写失败: " + e;
    }
    return true;
}
bool Store::purgeSession(long long pid, const std::string& sid, std::string* err) {
    return agent::storage::Storage::instance().sessions(pid).purgeSession(
        pid, std::atoll(sid.c_str()), err);
}
bool Store::getSession(long long pid, const std::string& sid, SessionRow* out, std::string* err) {
    // sid = conversationlist.id(行号);走 raw SQL 直查 + config JSON 翻译
    auto& db = agent::storage::Storage::instance().db();
    std::string e;
    auto rows = db.project(pid).query(
        "SELECT conv_id, project_id, conversationId, title, config, createtime, lastupdate, "
        "       parent_id, is_delete, status, " + kMainRoundCountSql +
        "  FROM conversationlist WHERE conv_id=? LIMIT 1",
        P1(std::atoll(sid.c_str())), &e);
    if (!e.empty()) { if (err) *err = e; return false; }
    if (rows.empty()) return false;
    if (out) fillSessionRow(rows.front(), out);
    return true;
}
bool Store::findSessionByConversation(long long pid, const std::string& cid,
                                      SessionRow* out, std::string* err) {
    // 按业务 conversation_id 查(唯一入口)
    auto& db = agent::storage::Storage::instance().db();
    std::string e;
    auto rows = db.project(pid).query(
        "SELECT conv_id, project_id, conversationId, title, config, createtime, lastupdate, "
        "       parent_id, is_delete, status, " + kMainRoundCountSql +
        "  FROM conversationlist WHERE conversationId=? LIMIT 1",
        P1s(cid), &e);
    if (!e.empty()) { if (err) *err = e; return false; }
    if (rows.empty()) return false;
    if (out) fillSessionRow(rows.front(), out);
    return true;
}
std::vector<SessionRow> Store::listSessions(long long pid, std::string* err, bool include_deleted) {
    std::vector<SessionRow> out;
    auto& db = agent::storage::Storage::instance().db();
    std::string e;
    // include_deleted=true：连 is_delete=1 的历史软删会话一起列（清空类操作要连它们的子表一起清）。
    const std::string sql = include_deleted
        ? "SELECT conv_id, project_id, conversationId, title, config, createtime, lastupdate, "
          "       parent_id, is_delete, status, " + kMainRoundCountSql +
          "  FROM conversationlist ORDER BY lastupdate DESC"
        : "SELECT conv_id, project_id, conversationId, title, config, createtime, lastupdate, "
          "       parent_id, is_delete, status, " + kMainRoundCountSql +
          "  FROM conversationlist WHERE is_delete=0 ORDER BY lastupdate DESC";
    auto rows = db.project(pid).query(sql, P0(), &e);
    if (!e.empty()) { if (err) *err = e; return out; }
    for (auto& r : rows) {
        SessionRow s;
        fillSessionRow(r, &s);
        out.push_back(std::move(s));
    }
    return out;
}

bool Store::setSessionState(long long pid, const std::string& sid, const std::string& state,
                            std::string* err) {
    return patchSessionConfig(pid, sid,
                              [&](SessionConfig& c) { c.setStr("state", state); }, err);
}
bool Store::setSessionMcpStatus(long long pid, const std::string& sid, const std::string& mcp,
                                 std::string* err) {
    return patchSessionConfig(pid, sid,
                              [&](SessionConfig& c) { c.setStr("mcp_status", mcp); }, err);
}
bool Store::setSessionComposer(long long pid, const std::string& sid, const std::string& composer,
                               std::string* err) {
    // 空草稿 = **删键**（不是写一个空串）：读侧把「键不存在」当空草稿，
    // 写侧若写 "" ⇒ 键存在但值是空串 ⇒ 读侧按非法 JSON 处理 ⇒ 每次打开会话都刷 warn。
    return patchSessionConfig(pid, sid,
                              [&](SessionConfig& c) {
                                  if (composer.empty()) c.remove("composer");
                                  else c.setJsonOrStr("composer", composer);
                              }, err);
}
bool Store::setSessionModelId(long long pid, const std::string& sid, long long model_id,
                              std::string* err) {
    return patchSessionConfig(pid, sid,
                              [&](SessionConfig& c) { c.setInt("model_id", model_id); }, err);
}
bool Store::sessionEditState(long long pid, const std::string& sid, int state, std::string* err) {
    return patchSessionConfig(pid, sid,
                              [&](SessionConfig& c) { c.setInt("edit_state", state); }, err);
}
bool Store::renameSessionIfEmpty(long long pid, const std::string& sid, const std::string& title,
                                 std::string* err) {
    const long long rowid = std::atoll(sid.c_str());
    if (rowid <= 0) {
        if (err) *err = "会话 id 不是有效行号: " + sid;
        return false;
    }
    if (title.empty()) {
        if (err) *err = "renameSessionIfEmpty: 标题为空";
        return false;
    }
    // 自动标题的覆盖判据(两条都在这里读一次,config JSON 解析同源 SessionConfig):
    //   ① title_locked=1 → 用户手改过,自动标题不覆盖;
    //   ② title 非空     → 已有标题,不改。
    SessionRow row;
    if (!getSession(pid, sid, &row, err)) return false;
    if (row.title_locked) return true;
    if (!row.title.empty()) return true;
    // 写入:「title 为空」这个判据在 model 层 renameIfEmpty(WHERE title='')—— 单一真源,
    // midware 不再另写一份 UPDATE。⚠ 旧实现带「已有消息就不改」的判据,自动标题写在收口时
    // 必然已有消息 → 标题永远写不进去(写回形同虚设)。
    return agent::storage::Storage::instance().sessions(pid).renameSessionIfEmpty(
        pid, rowid, title, err);
}
bool Store::updateSessionStatus(long long pid, const std::string& sid, int status,
                                std::string* err) {
    const long long rowid = std::atoll(sid.c_str());
    if (rowid <= 0) { if (err) *err = "会话 id 不是有效行号: " + sid; return false; }
    return agent::storage::Storage::instance().sessions(pid).updateStatus(pid, rowid, status, err);
}

bool Store::touchSession(long long pid, const std::string& sid, std::string* err) {
    const long long rowid = std::atoll(sid.c_str());
    if (rowid <= 0) {
        if (err) *err = "会话 id 不是有效行号: " + sid;
        return false;
    }
    auto& db = agent::storage::Storage::instance().db();
    std::string e;
    int rc = db.project(pid).execute(
        "UPDATE conversationlist SET lastupdate=? WHERE conv_id=?",
        {Param::n(nowMs()), Param::n(rowid)}, &e);
    if (rc < 0) { if (err) *err = e; return false; }
    return true;
}

}  // namespace midware

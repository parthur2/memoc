// midware/_util/midware_storage_message.cpp —— midware 存储适配层:消息 + 轮次(project 库)
// 承载消息追加/结果回填(tasksteps/file_changes/usage)、翻页查询与 roundlist 读写。
#include "midware/_util/midware_storage_impl.h"

namespace midware {

// ---- 消息 ----
long long Store::appendMessage(long long pid, long long session_id, const std::string& cid,
                              int round_id, const std::string& role, const std::string& content,
                              const std::string& result_summary, const std::string& model_id,
                              std::string* err, long long* out_id) {
    long long id = agent::storage::Storage::instance().messages(pid).append(
        pid, session_id, cid, round_id, role, content, result_summary, model_id, err);
    if (out_id) *out_id = id;
    return id;
}
bool Store::setMessageFileChanges(long long pid, const std::string& cid, long long msg_id,
                                  const std::string& xml, std::string* err) {
    return agent::storage::Storage::instance().messages(pid).setFileChanges(pid, cid, msg_id, xml, err);
}
bool Store::setMessageTaskSteps(long long pid, const std::string& cid, long long msg_id,
                                const std::string& xml, std::string* err) {
    return agent::storage::Storage::instance().messages(pid).setTaskSteps(pid, cid, msg_id, xml, err);
}
bool Store::setMessageUsage(long long pid, const std::string& cid, long long msg_id,
                            long long usage_tokens, double performtk, std::string* err) {
    return agent::storage::Storage::instance().messages(pid).setUsage(
        pid, cid, msg_id, usage_tokens, performtk, err);
}
bool Store::recalcMessageUsage(long long pid, const std::string& cid, long long msg_id,
                               std::string* err) {
    const long long conv_id = resolveConvRowId(pid, cid, err);
    if (conv_id <= 0) return false;
    return agent::storage::Storage::instance().messages(pid).recalcUsage(pid, conv_id, msg_id, nullptr, err);
}

bool Store::setMessageResult(long long pid, const std::string& cid, long long msg_id,
                             const std::string& result, const std::string& result_summary,
                             std::string* err) {
    return agent::storage::Storage::instance().messages(pid).setResult(
        pid, cid, msg_id, result, result_summary, err);
}
std::string Store::latestMessageTaskSteps(long long pid, const std::string& cid, std::string* err) {
    // 🔴 2026-10-25（B1a）：SQL 归位 model 层（MessageModel::latestTaskSteps）。
    return agent::storage::Storage::instance().messages(pid).latestTaskSteps(pid, cid, err);
}
std::vector<MessageRow> Store::listMessages(long long pid, const std::string& sid, int limit,
                                            bool ascending, std::string* err) {
    auto rows = agent::storage::Storage::instance().messages(pid).listBy(
        pid, std::atoll(sid.c_str()), limit, ascending, err);
    std::vector<MessageRow> out;
    out.reserve(rows.size());
    for (auto& r : rows) {
        MessageRow m;
        m.session_id = r.session_id;
        m.conversation_id = r.conversation_id;
        m.project_id = r.project_id;
        m.round_id = r.round_id;
        m.role = r.role;
        m.content = r.content;
        m.created_at = r.created_at;
        m.status = r.status;
        m.message_row_id = r.message_row_id;
        out.push_back(std::move(m));
    }
    return out;
}
std::vector<MessageRow> Store::listMessagesPage(long long pid, const std::string& sid,
                                                 long long before_id, int limit, bool ascending,
                                                 bool* has_more, std::string* err) {
    std::vector<MessageRow> out;
    if (has_more) *has_more = false;
    const long long rowid = std::atoll(sid.c_str());
    if (rowid <= 0) {
        if (err) *err = "会话 id 不是有效行号: " + sid;
        return out;
    }
    // 口径真源在 storage model 层(一行=一轮 → 展开成 user/assistant 两条)。
    auto rows = agent::storage::Storage::instance().messages(pid).listPage(
        pid, rowid, before_id, limit, ascending, has_more, err);
    out.reserve(rows.size());
    for (auto& r : rows) {
        MessageRow m;
        m.session_id = r.session_id;
        m.conversation_id = r.conversation_id;
        m.project_id = r.project_id;
        m.round_id = r.round_id;
        m.role = r.role;
        m.content = r.content;
        m.created_at = r.created_at;
        m.status = r.status;
        m.message_row_id = r.message_row_id;
        out.push_back(std::move(m));
    }
    return out;
}
std::vector<RoundTextRow> Store::listRoundTextsByMessageIds(long long pid,
                                                            const std::vector<long long>& message_ids,
                                                            std::string* err) {
    std::vector<RoundTextRow> out;
    auto rows = agent::storage::Storage::instance().rounds(pid).listByMessageIds(pid, message_ids, err);
    out.reserve(rows.size());
    for (auto& r : rows) {
        RoundTextRow t;
        t.message_id = r.msg_id;
        // round_id = **会话累计轮号**（不是 roundlist.round_id —— 那是项目内全局自增 PK，
        // 与 toolcalls.roundid / uipc 的 ev.r 不同源 ⇒ 拿它对工具卡会错位）。
        t.round_id = r.conv_round;
        t.system_msg = r.systemmsg;
        t.think = r.think;
        t.content = r.content;
        // 本轮 usage 明细（JSON 原文）：对话区轮次徽标要显示上下文占用 ⇒ 必须随轮次一起读出来。
        t.usage = r.usage;
        // 用户「插入」的补充信息：对话区要单独展示（区别于用户原始发言）。
        t.insert_msg = r.insert_msg;
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<SessionLogRow> Store::listSessionLogs(long long pid, const std::string& sid,
                                                   std::string* err) {
    return listSessionLogs(pid, sid, {}, 1000, err);
}
std::vector<SessionLogRow> Store::listSessionLogs(long long pid, const std::string& conv_id,
                                                   const std::vector<std::string>& types,
                                                   int max, std::string* err) {
    // 🔴 2026-10-25（B1a）：跨表 UNION SQL 归位 model 层（LogReadModel::listSessionLogs）。
    //   行类型 midware::SessionLogRow = model::SessionLogRow（别名）⇒ 本函数签名与返回类型不变。
    return agent::storage::Storage::instance().models().log_read().listSessionLogs(
        pid, conv_id, types, max, err);
}

bool Store::listSessionTree(long long pid, const std::string& conv_id,
                            SessionTree* out, std::string* err) {
    // ---- 会话树（Z2「日志」页层级视图）----
    // 四张表各一条 SQL，父子关系由前端按 messageId / roundId 归位（后端只保证字段完整 + 轮号同源）。
    // 🔴 轮次行的轮号 = **有效轮号**：round_no>0 取之；老行（升级前写的，round_no 恒 0）回落
    //    「会话内同 subid 的行序」—— 与 storage 层 RoundModel::listByMessageIds 的 conv_round 同一口径，
    //    必须一致：toolcalls.roundid / oplogs.roundid / uipc 事件 r 用的都是会话累计轮号。
    // 🔴 2026-10-25（B1a）：四条跨表 SQL 归位 model 层（TreeReadModel::listSessionTree）。
    //   行类型 midware::SessionTree = model::SessionTree（别名）⇒ 本函数签名与返回类型不变。
    return agent::storage::Storage::instance().models().tree_read().listSessionTree(
        pid, conv_id, out, err);
}

// ---- 轮次 ----
// 🔴 轮次行的业务键 = (会话行号, subid, 轮号)；这里的 round 参数是**会话累计轮号**
//    （= ctx.round_id），不是 roundlist.id。
long long Store::ensureRoundLLM(long long pid, const std::string& cid, int round,
                                const std::string& model_id, const std::string& systemmsg,
                                const std::string& usermsg, std::string* err) {
    const long long conv_id = resolveConvRowId(pid, cid, err);
    if (conv_id <= 0) return -1;
    return agent::storage::Storage::instance().rounds(pid).ensure(
        pid, conv_id, round, /*subid=*/0, /*messageId=*/0,
        model_id, systemmsg, usermsg, err);
}
long long Store::countRounds(long long pid, const std::string& cid, std::string* err) {
    const long long conv_id = resolveConvRowId(pid, cid, err);
    if (conv_id <= 0) return -1;
    // 🔴 2026-10-25（B1a）：SQL 归位 model 层（RoundModel::countAllByConv）。
    //   口径保留：**不限 subid**、查询失败返回 -1（与旧实现逐字一致）。
    return agent::storage::Storage::instance().rounds(pid).countAllByConv(pid, conv_id, err);
}

}  // namespace midware

// model/message/message_model.cpp —— MessageModel 实现
#include "message/message_model.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

#include "storage/db/infra/infra.h"

namespace agent::storage::model {

using entity::MessageRow;

namespace {

// messagelist 一行 = 一轮:message 列=用户原文,result 列=助手正文。
// 读回的列名口径(本文件唯一真源,listBy/listPage/listSince/listByRunStatus 共用)。
constexpr char kTurnFields[] =
    "conv_id AS session_id, '' AS conversation_id, project_id, msg_id AS round_id,"
    " message AS user_message, result AS assistant_result,"
    " createtime AS created_at, 'ok' AS status, msg_id AS message_row_id";

// 宽视图：窄视图 + 结果摘要/任务步骤/token/运行状态。
// 🔴 只给「要看这些列的调用方」用（子 Agent 的 conv_messages 工具）——历史回放等读路径仍走窄视图，
//    免得多查 4 列把每轮读取都拖慢。
constexpr char kWideFields[] =
    "conv_id AS session_id, '' AS conversation_id, project_id, msg_id AS round_id,"
    " message AS user_message, result AS assistant_result,"
    " createtime AS created_at, 'ok' AS status, msg_id AS message_row_id,"
    " result_summary, tasksteps, usage_tokens, runstatus";

// 一行拆两条消息(user + assistant):只回一条的话用户提问整段丢失,
// 历史回放只剩助手回答(与前端「一问一答」的气泡结构对不上)。
void expandTurn(const db::RawRow& r, std::vector<MessageRow>* out) {
    const std::string user_msg = r.get("user_message");
    const std::string asst_msg = r.get("assistant_result");
    MessageRow m = MessageRow::fromRawRow(r);
    if (!user_msg.empty() && !asst_msg.empty()) {
        m.role = "user";
        m.content = user_msg;
        out->push_back(m);
        m.role = "assistant";
        m.content = asst_msg;
        out->push_back(m);
        return;
    }
    m.role = asst_msg.empty() ? "user" : "assistant";
    m.content = asst_msg.empty() ? user_msg : asst_msg;
    out->push_back(m);
}

// 该会话的 agent_id（conversationlist.config JSON 里的 agent_id；查不到 ⇒ 0）。
// 🔴 消息的 Agent 归属**跟会话走** ⇒ 不扩 append 的参数（调用点 dozens 处），按会话行反查。
// ⚠ 形参**不能叫 db**（会遮蔽命名空间 agent::storage::db ⇒ 函数体里的 db::QueryCond 编译不过）。
long long sessionAgentId(db::Db& d, long long sid) {
    if (sid <= 0) return 0;
    db::QueryCond cond;
    cond.table = "conversationlist";
    cond.fields = "config";
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(sid)}});
    cond.limit = 1;
    auto rows = d.query(cond);
    if (rows.empty()) return 0;
    const std::string cfg = rows[0].get("config");
    if (cfg.empty()) return 0;
    // config 是 JSON：{"title_locked":false,"agent_id":3,"cwd":"…"}
    const std::string key = "\"agent_id\":";
    const size_t pos = cfg.find(key);
    if (pos == std::string::npos) return 0;
    return std::atoll(cfg.c_str() + pos + key.size());
}

}  // namespace

long long MessageModel::append(long long pid, long long sid, std::string_view cid,
                                int round_id, std::string_view role,
                                std::string_view content,
                                std::string_view result_summary,
                                std::string_view model_id,
                                std::string* err) {
    auto& db = projectDb_(pid);
    long long now = db::infra::nowMs();
    db::InsertSpec ins;
    ins.table = "messagelist";
    ins.columns = {"project_id", "model_id", "agent_id", "conv_id", "message",
                   "summary", "tasksteps", "result_summary", "result",
                   "createtime", "lastupdate", "runstatus", "file_changes",
                   "usage_tokens", "performtk"};
    ins.rows.push_back({db::Param::n(pid),
                        db::Param::t(std::string(model_id)),
                        db::Param::n(sessionAgentId(db, sid)),
                        db::Param::n(sid),
                        db::Param::t(std::string(role == "user" ? std::string(content) : "")),
                        db::Param::t(""),
                        db::Param::t(""),
                        db::Param::t(std::string(role == "assistant" ? std::string(result_summary) : "")),
                        db::Param::t(std::string(role == "assistant" ? std::string(content) : "")),
                        db::Param::n(now),
                        db::Param::n(now),
                        db::Param::n(0),
                        db::Param::t("[]"),
                        db::Param::n(0),
                        db::Param::f(0.0)});
    return db.insert(ins, err);
}

bool MessageModel::setResult(long long pid, std::string_view cid, long long msg_id,
                             std::string_view result, std::string_view result_summary,
                             std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "messagelist";
    spec.sets.push_back({"result", {db::Param::t(std::string(result))}});
    spec.sets.push_back({"result_summary", {db::Param::t(std::string(result_summary))}});
    spec.sets.push_back({"runstatus", {db::Param::n(2)}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"msg_id", db::WhereItem::Op::Eq, {db::Param::n(msg_id)}});
    return db.execute(spec, err) > 0;
}

bool MessageModel::setFileChanges(long long pid, std::string_view cid, long long msg_id,
                                  std::string_view xml, std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "messagelist";
    spec.sets.push_back({"file_changes", {db::Param::t(std::string(xml))}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"msg_id", db::WhereItem::Op::Eq, {db::Param::n(msg_id)}});
    return db.execute(spec, err) > 0;
}

bool MessageModel::setTaskSteps(long long pid, std::string_view cid, long long msg_id,
                                std::string_view xml, std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "messagelist";
    spec.sets.push_back({"tasksteps", {db::Param::t(std::string(xml))}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"msg_id", db::WhereItem::Op::Eq, {db::Param::n(msg_id)}});
    return db.execute(spec, err) > 0;
}

bool MessageModel::setErrorData(long long pid, std::string_view cid, long long msg_id,
                                std::string_view errordata, std::string* err) {
    if (errordata.empty()) return true;
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "messagelist";
    spec.sets.push_back({"errordata", {db::Param::t(std::string(errordata))}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"msg_id", db::WhereItem::Op::Eq, {db::Param::n(msg_id)}});
    return db.execute(spec, err) > 0;
}

std::string MessageModel::latestTaskSteps(long long pid, std::string_view cid,
                                           std::string* err) {
    auto& db = projectDb_(pid);
    std::string e;
    // 该会话**最近**一份非空 tasksteps 原文（请求组装时注入 user 消息用）。
    // 走子查询按业务 conversation_id 定位会话行号 —— 与本类其余方法的 cid 口径一致。
    auto rows = db.query(
        "SELECT tasksteps FROM messagelist WHERE conv_id=(SELECT conv_id FROM conversationlist "
        "  WHERE conversationId=?) AND tasksteps!='' ORDER BY msg_id DESC LIMIT 1",
        {db::Param::t(std::string(cid))}, &e);
    if (!e.empty()) { if (err) *err = e; return {}; }
    if (rows.empty()) return {};
    return rows.front().get("tasksteps");
}

bool MessageModel::setUsage(long long pid, std::string_view cid, long long msg_id,
                            long long usage_tokens, double performtk,
                            std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "messagelist";
    spec.sets.push_back({"usage_tokens", {db::Param::n(usage_tokens)}});
    spec.sets.push_back({"performtk", {db::Param::f(performtk)}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"msg_id", db::WhereItem::Op::Eq, {db::Param::n(msg_id)}});
    return db.execute(spec, err) > 0;
}

// 消息的总消耗（口径：主会话各轮 + 该消息派生的所有子 Agent）。
// 参数：pid = 项目 id；conv_id = 会话行号；msg_id = 消息行号；out = 出参；err = 出错原因（可空）。
bool MessageModel::computeUsage(long long pid, long long conv_id, long long msg_id,
                                entity::MessageUsage* out, std::string* err) {
    auto& d = projectDb_(pid);
    std::string e;
    const std::vector<db::Param> params = {db::Param::n(conv_id), db::Param::n(msg_id)};
    const auto mainRows = d.query(
        "SELECT COALESCE(SUM(usage_tokens),0) AS tokens,"
        "       COALESCE(SUM(CASE WHEN performtk>0 THEN performtk ELSE 0 END),0) AS tps_sum,"
        "       COUNT(CASE WHEN performtk>0 THEN 1 END) AS tps_cnt"
        "  FROM roundlist WHERE conv_id=? AND msg_id=? AND subid=0 AND rtype=0", params, &e);
    if (!e.empty()) { if (err) *err = e; return false; }
    const auto subRows = d.query(
        "SELECT COALESCE(SUM(usage_tokens),0) AS tokens,"
        "       COALESCE(SUM(CASE WHEN performtk>0 THEN performtk ELSE 0 END),0) AS tps_sum,"
        "       COUNT(CASE WHEN performtk>0 THEN 1 END) AS tps_cnt,"
        "       COALESCE(SUM(CASE WHEN runstatus IN (3,4) THEN usage_tokens ELSE 0 END),0) AS failed"
        "  FROM subagentlist WHERE conv_id=? AND msg_id=?", params, &e);
    if (!e.empty()) { if (err) *err = e; return false; }
    entity::MessageUsage u;
    double tps_sum = 0.0;
    if (!mainRows.empty()) {
        u.main_tokens = db::rowInt64(mainRows[0], "tokens");
        tps_sum += std::atof(db::rowStr(mainRows[0], "tps_sum").c_str());
        u.performtk_samples += db::rowInt64(mainRows[0], "tps_cnt");
    }
    if (!subRows.empty()) {
        u.sub_tokens = db::rowInt64(subRows[0], "tokens");
        u.failed_tokens = db::rowInt64(subRows[0], "failed");
        tps_sum += std::atof(db::rowStr(subRows[0], "tps_sum").c_str());
        u.performtk_samples += db::rowInt64(subRows[0], "tps_cnt");
    }
    u.total_tokens = u.main_tokens + u.sub_tokens;
    if (u.performtk_samples > 0)
        u.performtk = std::round((tps_sum / (double)u.performtk_samples) * 100.0) / 100.0;
    if (out) *out = u;
    return true;
}

// 算完直接写回 messagelist.usage_tokens / performtk（落 total_tokens 与平均速度）。
bool MessageModel::recalcUsage(long long pid, long long conv_id, long long msg_id,
                               entity::MessageUsage* out, std::string* err) {
    entity::MessageUsage u;
    if (!computeUsage(pid, conv_id, msg_id, &u, err)) return false;
    auto& d = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "messagelist";
    spec.sets.push_back({"usage_tokens", {db::Param::n(u.total_tokens)}});
    spec.sets.push_back({"performtk", {db::Param::f(u.performtk)}});
    spec.wheres.push_back({"msg_id", db::WhereItem::Op::Eq, {db::Param::n(msg_id)}});
    if (d.execute(spec, err) < 0) return false;
    if (out) *out = u;
    return true;
}

std::vector<MessageRow> MessageModel::listBy(long long pid, long long sid, int limit,
                                             bool ascending, std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "messagelist";
    cond.fields = kTurnFields;
    if (sid > 0) {
        cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(sid)}});
    }
    cond.orders.push_back({"msg_id", ascending});
    if (limit > 0) cond.limit = limit;
    std::vector<MessageRow> out;
    for (const auto& r : db.query(cond, err)) expandTurn(r, &out);
    return out;
}

std::vector<MessageRow> MessageModel::listPage(long long pid, long long sid, long long before_id,
                                                int limit, bool ascending, bool* has_more,
                                                std::string* err) {
    return listPageFields(pid, sid, before_id, limit, ascending, has_more, false, err);
}

std::vector<MessageRow> MessageModel::listPageWide(long long pid, long long sid, long long before_id,
                                                     int limit, bool ascending, bool* has_more,
                                                     std::string* err) {
    return listPageFields(pid, sid, before_id, limit, ascending, has_more, true, err);
}

// listPageFields：按会话分页取消息行（宽/窄视图共用一套排序与翻页口径）。
// wide=true 时查 kWideFields（多 4 列：结果摘要/任务步骤/token/运行状态）。
std::vector<MessageRow> MessageModel::listPageFields(long long pid, long long sid, long long before_id,
                                                       int limit, bool ascending, bool* has_more,
                                                       bool wide, std::string* err) {
    std::vector<MessageRow> out;
    if (has_more) *has_more = false;
    if (sid <= 0) return out;
    auto& db = projectDb_(pid);
    std::string sql = std::string("SELECT ") + (wide ? kWideFields : kTurnFields) +
                      " FROM messagelist WHERE conv_id=?";
    std::vector<db::Param> params = {db::Param::n(sid)};
    if (before_id > 0) {
        sql += " AND msg_id<?";
        params.push_back(db::Param::n(before_id));
    }
    // SQL 按行取(一行=一轮),回正成时间序后再展开成 user/assistant 两条。
    sql += " ORDER BY msg_id DESC";
    if (limit > 0) {
        sql += " LIMIT ?";
        params.push_back(db::Param::n((long long)limit));
    }
    std::string e;
    auto rows = db.query(sql, params, &e);
    if (!e.empty()) { if (err) *err = e; return out; }
    // 🔴 顺序口径：rows 是 id DESC（每行一轮，展开成 user + assistant 两条）。
    // 升序时**按轮**反序展开（rbegin→rend），轮内保持 user→assistant；
    // 绝不能对整条 out 做 reverse —— 那会把**轮内**的 [user, assistant] 也倒过来，
    // 于是历史里「助手回答」排到「用户提问」上方（实时追加顺序却是 user 在前）。
    // 降序时轮序取最新的在前、轮内整体倒序（= 严格的整体倒序口径）。
    out.reserve(rows.size() * 2);
    if (ascending) {
        for (auto it = rows.rbegin(); it != rows.rend(); ++it) expandTurn(*it, &out);
    } else {
        for (const auto& r : rows) {
            const size_t base = out.size();
            expandTurn(r, &out);
            std::reverse(out.begin() + static_cast<long>(base), out.end());
        }
    }
    if (has_more && !out.empty()) {
        // 最老一条消息所属的 messagelist 行 id（= 更早一页的游标上界）。
        long long oldest = out.front().message_row_id;
        for (const auto& m : out) oldest = std::min(oldest, m.message_row_id);
        auto more = db.query("SELECT COUNT(*) AS cnt FROM messagelist WHERE conv_id=? AND msg_id<?",
                             {db::Param::n(sid), db::Param::n(oldest)}, &e);
        if (e.empty() && !more.empty()) {
            *has_more = std::atoll(more.front().get("cnt").c_str()) > 0;
        }
    }
    return out;
}

long long MessageModel::countMessages(long long pid, long long conv_id) {
    auto& db = projectDb_(pid);
    if (!db.isOpen()) return -1;
    db::QueryCond cond;
    cond.table = "messagelist";
    cond.fields = "count(*) AS cnt";
    // conv_id = **会话行号**（conversationlist.id）⇒ messagelist.convId 就是它。
    if (conv_id > 0) {
        cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    }
    return db.count(cond);
}

bool MessageModel::get(long long pid, long long msg_id, MessageRow* out, std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "messagelist";
    // Worker-7 修复:messagelist 表列是 id/model_id/agent_id/convId/message/summary/...
    // MessageRow::fromRawRow 期望 session_id/conversation_id/project_id/round_id/role/
    //   content/created_at/status/message_row_id,所以 SELECT* 转出来字段错位(W-4 遗留)。
    // 显式 AS 让转回正常(对齐 listBy/listSince/listByRunStatus 的语义):
    //   convId → session_id,'' → conversation_id,
    //   id → round_id(无 round_id 列,用 rowid 兜底),
    //   COALESCE(NULLIF(result,''), message) → content(role=user 存 message 列;
    //     role=assistant 存 result 列;NULLIF(result,'') 非空用 result,否则回退到 message),
    //   id → message_row_id,
    //   createtime → created_at,runstatus → status。
    cond.fields = "conv_id AS session_id, '' AS conversation_id, project_id, msg_id AS round_id,"
                  " 'user' AS role,"
                  " COALESCE(NULLIF(result, ''), message) AS content,"
                  " createtime AS created_at, 'ok' AS status,"
                  " msg_id AS message_row_id";
    cond.wheres.push_back({"msg_id", db::WhereItem::Op::Eq, {db::Param::n(msg_id)}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    if (rows.empty()) return false;
    if (out) *out = MessageRow::fromRawRow(rows[0]);
    return true;
}

bool MessageModel::markStatus(long long pid, long long msg_id, int runstatus,
                              std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "messagelist";
    spec.sets.push_back({"runstatus", {db::Param::n(runstatus)}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"msg_id", db::WhereItem::Op::Eq, {db::Param::n(msg_id)}});
    return db.execute(spec, err) > 0;
}

bool MessageModel::deleteByConv(long long pid, long long cid, std::string* err) {
    auto& db = projectDb_(pid);
    db::DeleteSpec spec;
    spec.table = "messagelist";
    spec.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(cid)}});
    return db.execute(spec, err) > 0;
}

std::vector<MessageRow> MessageModel::listSince(long long pid, long long cid,
                                                long long since_ms, std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "messagelist";
    cond.fields = kTurnFields;
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(cid)}});
    cond.wheres.push_back({"lastupdate", db::WhereItem::Op::Ge, {db::Param::n(since_ms)}});
    cond.orders.push_back({"msg_id", true});
    std::vector<MessageRow> out;
    for (const auto& r : db.query(cond, err)) expandTurn(r, &out);
    return out;
}

std::vector<MessageRow> MessageModel::listByRunStatus(long long pid, int runstatus,
                                                      std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "messagelist";
    cond.fields = kTurnFields;
    cond.wheres.push_back({"runstatus", db::WhereItem::Op::Eq, {db::Param::n(runstatus)}});
    cond.orders.push_back({"msg_id", true});
    std::vector<MessageRow> out;
    for (const auto& r : db.query(cond, err)) expandTurn(r, &out);
    return out;
}

}  // namespace agent::storage::model
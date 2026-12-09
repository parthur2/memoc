// model/session/session_model.cpp —— SessionModel 实现
#include "session/session_model.h"

#include <cstdlib>

#include "storage/db/infra/infra.h"
#include "utils/support/json_mini.h"

namespace agent::storage::model {

using entity::ConversationRow;

namespace {

// 会话行的 config 对象（title_locked / agent_id / cwd / window_id / mcp_status）。
// 🔴 必须走 json_mini 拼再 dump：手拼字符串时 cwd 里的反斜杠**不会转义**
//    （`"cwd":"<PROJECT_ROOT>"` 的 `\a` 是非法 JSON 转义）⇒ 外部严格 JSON 工具直接解析失败。
std::string buildConfigJson(const SessionSpec& spec) {
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["title_locked"] = json_mini::Value::makeBool(false);
    o.obj["agent_id"] = json_mini::Value::makeNumber((double)spec.agent_id);
    o.obj["cwd"] = json_mini::Value::makeString(spec.cwd);
    o.obj["window_id"] = json_mini::Value::makeNumber((double)spec.window_id);
    o.obj["mcp_status"] = json_mini::Value::makeString(spec.mcp_status);
    return json_mini::dump(o);
}

}  // namespace

long long SessionModel::create(const SessionSpec& spec, std::string* err) {
    auto& db = projectDb_(spec.project_id);
    long long now = db::infra::nowMs();
    db::InsertSpec ins;
    ins.table = "conversationlist";
    ins.columns = {"project_id", "conversationId", "title", "config",
                   "createtime", "lastupdate", "parent_id", "is_delete", "status"};
    // config = 简化的 JSON（含 title_locked/agent_id/cwd/window_id/mcp_status）
    // 🔴 agent_id = registry.db.agentlist 的自增 id（数字）⇒ Agent 改名/换文件名都不影响会话归属。
    const std::string cfg = buildConfigJson(spec);
    ins.rows.push_back({db::Param::n(spec.project_id),
                        db::Param::t(spec.conversation_id),
                        db::Param::t(spec.title),
                        db::Param::t(cfg),
                        db::Param::n(now),
                        db::Param::n(now),
                        db::Param::n(0),
                        db::Param::n(0),
                        db::Param::n(0)});
    return db.insert(ins, err);
}

bool SessionModel::rename(long long pid, long long sid, std::string_view title,
                          std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "conversationlist";
    spec.sets.push_back({"title", {db::Param::t(std::string(title))}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(sid)}});
    return db.execute(spec, err) > 0;
}

bool SessionModel::renameIfEmpty(long long pid, long long sid, std::string_view title,
                                 std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "conversationlist";
    spec.sets.push_back({"title", {db::Param::t(std::string(title))}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(sid)}});
    spec.wheres.push_back({"title", db::WhereItem::Op::Eq, {db::Param::t("")}});
    return db.execute(spec, err) > 0;
}

bool SessionModel::touch(long long pid, long long sid, std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "conversationlist";
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(sid)}});
    return db.execute(spec, err) > 0;
}

bool SessionModel::updateStatus(long long pid, long long sid, int status, std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "conversationlist";
    spec.sets.push_back({"status", {db::Param::n(status)}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(sid)}});
    return db.execute(spec, err) > 0;
}

std::vector<ConversationRow> SessionModel::listAll(long long pid, std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "conversationlist";
    cond.fields = "conv_id, project_id, conversationId AS conversation_id, title, config,"
                  " createtime, lastupdate, parent_id, is_delete, status";
    cond.wheres.push_back({"is_delete", db::WhereItem::Op::Eq, {db::Param::n(0)}});
    cond.orders.push_back({"lastupdate", false});
    return ConversationRow::fromRawRows(db.query(cond, err));
}

bool SessionModel::get(long long pid, long long sid, ConversationRow* out, std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "conversationlist";
    cond.fields = "*";
    cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(sid)}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    if (rows.empty()) return false;
    if (out) *out = ConversationRow::fromRawRow(rows[0]);
    return true;
}

bool SessionModel::findByConversation(long long pid, std::string_view cid,
                                      ConversationRow* out, std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "conversationlist";
    cond.fields = "*";
    cond.wheres.push_back({"conversationId", db::WhereItem::Op::Eq,
                           {db::Param::t(std::string(cid))}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    if (rows.empty()) return false;
    if (out) *out = ConversationRow::fromRawRow(rows[0]);
    return true;
}

std::vector<ConversationRow> SessionModel::listByStatus(long long pid, int status,
                                                          std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "conversationlist";
    cond.fields = "conv_id, project_id, conversationId AS conversation_id, title, config,"
                  " createtime, lastupdate, parent_id, is_delete, status";
    cond.wheres.push_back({"status", db::WhereItem::Op::Eq, {db::Param::n(status)}});
    cond.wheres.push_back({"is_delete", db::WhereItem::Op::Eq, {db::Param::n(0)}});
    cond.orders.push_back({"lastupdate", false});
    return ConversationRow::fromRawRows(db.query(cond, err));
}

bool SessionModel::setConfig(long long pid, long long sid, std::string_view config_json,
                             std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "conversationlist";
    spec.sets.push_back({"config", {db::Param::t(std::string(config_json))}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(sid)}});
    return db.execute(spec, err) > 0;
}

bool SessionModel::hardDelete(long long pid, long long sid, std::string* err) {
    auto& db = projectDb_(pid);
    db::DeleteSpec spec;
    spec.table = "conversationlist";
    spec.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(sid)}});
    return db.execute(spec, err) > 0;
}

}  // namespace agent::storage::model
// model/subagent/subagent_model.cpp —— SubAgentModel 实现
#include "subagent/subagent_model.h"

#include "storage/db/infra/infra.h"
#include "storage/model/entity/session.h"

namespace agent::storage::model {

using entity::SubAgentRow;

long long SubAgentModel::create(long long pid, long long conv_id, long long agent_id,
                                long long modelid, const std::string& title,
                                const std::string& message, std::string* err) {
    return create(pid, conv_id, 0, agent_id, modelid, 0, 0, title, message, err);
}

long long SubAgentModel::create(long long pid, long long conv_id, long long msg_id,
                                long long agent_id, long long modelid, int launch_kind,
                                long long resumed_from, const std::string& title,
                                const std::string& message, std::string* err) {
    auto& db = projectDb_(pid);
    long long now = db::infra::nowMs();
    db::InsertSpec ins;
    ins.table = "subagentlist";
    ins.columns = {"project_id", "modelid", "agent_id", "conv_id", "msg_id", "title",
                   "message", "summary", "result", "result_summary", "mtype",
                   "launch_kind", "resumed_from", "createtime", "lastupdate"};
    ins.rows.push_back({db::Param::n(pid),
                        db::Param::n(modelid),
                        db::Param::n(agent_id),
                        db::Param::n(conv_id),
                        db::Param::n(msg_id),
                        db::Param::t(title),
                        db::Param::t(message),
                        db::Param::t(""),
                        db::Param::t(""),
                        db::Param::t(""),
                        db::Param::n(0),
                        db::Param::n(launch_kind),
                        db::Param::n(resumed_from),
                        db::Param::n(now),
                        db::Param::n(now)});
    return db.insert(ins, err);
}

bool SubAgentModel::setResult(long long pid, long long sub_id, const std::string& summary,
                              const std::string& result, const std::string& result_summary,
                              std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "subagentlist";
    spec.sets.push_back({"summary", {db::Param::t(summary)}});
    spec.sets.push_back({"result", {db::Param::t(result)}});
    spec.sets.push_back({"result_summary", {db::Param::t(result_summary)}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(sub_id)}});
    return db.execute(spec, err) > 0;
}

bool SubAgentModel::setState(long long pid, long long sub_id, int runstatus,
                              const std::string& errormsg, std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "subagentlist";
    spec.sets.push_back({"runstatus", {db::Param::n(runstatus)}});
    spec.sets.push_back({"errormsg", {db::Param::t(errormsg)}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(sub_id)}});
    return db.execute(spec, err) > 0;
}

bool SubAgentModel::setFileChanges(long long pid, long long sub_id, const std::string& xml,
                                    std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "subagentlist";
    spec.sets.push_back({"file_changes", {db::Param::t(xml)}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(sub_id)}});
    return db.execute(spec, err) > 0;
}

bool SubAgentModel::setUsage(long long pid, long long sub_id, long long usage_tokens, double performtk,
                             const std::string& tasksteps, std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "subagentlist";
    spec.sets.push_back({"usage_tokens", {db::Param::n(usage_tokens)}});
    spec.sets.push_back({"performtk", {db::Param::f(performtk)}});
    spec.sets.push_back({"tasksteps", {db::Param::t(tasksteps)}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(sub_id)}});
    return db.execute(spec, err) > 0;
}

bool SubAgentModel::setErrorData(long long pid, long long sub_id, const std::string& errordata,
                                 std::string* err) {
    if (errordata.empty()) return true;
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "subagentlist";
    spec.sets.push_back({"errordata", {db::Param::t(errordata)}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(sub_id)}});
    return db.execute(spec, err) > 0;
}

std::vector<entity::SubAgentRow> SubAgentModel::listBy(long long pid, long long conv_id, std::string* err) {
    using agent::storage::model::entity::SubAgentRow;
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "subagentlist";
    cond.fields = "*";
    if (conv_id > 0) {
        cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    }
    cond.orders.push_back({"subid", true});
    return SubAgentRow::fromRawRows(db.query(cond, err));
}

std::vector<entity::SubAgentRow> SubAgentModel::listByMsg(long long pid, long long conv_id,
                                                            long long msg_id, std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "subagentlist";
    cond.fields = "*";
    if (conv_id > 0) {
        cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    }
    if (msg_id > 0) {
        cond.wheres.push_back({"msg_id", db::WhereItem::Op::Eq, {db::Param::n(msg_id)}});
    }
    cond.orders.push_back({"subid", true});
    return entity::SubAgentRow::fromRawRows(db.query(cond, err));
}

bool SubAgentModel::get(long long pid, long long subid, SubAgentRow* out,
                        std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "subagentlist";
    cond.fields = "*";
    cond.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(subid)}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    if (rows.empty()) return false;
    if (out) *out = SubAgentRow::fromRawRow(rows[0]);
    return true;
}

bool SubAgentModel::deleteByConv(long long pid, long long cid, std::string* err) {
    auto& db = projectDb_(pid);
    db::DeleteSpec spec;
    spec.table = "subagentlist";
    spec.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(cid)}});
    return db.execute(spec, err) > 0;
}

bool SubAgentModel::setTitle(long long pid, long long subid, std::string_view title,
                             std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "subagentlist";
    spec.sets.push_back({"title", {db::Param::t(std::string(title))}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(subid)}});
    return db.execute(spec, err) > 0;
}

bool SubAgentModel::setMType(long long pid, long long subid, int mtype,
                             std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "subagentlist";
    spec.sets.push_back({"mtype", {db::Param::n(mtype)}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(subid)}});
    return db.execute(spec, err) > 0;
}

bool SubAgentModel::setResumedFrom(long long pid, long long subid, long long resumed_from,
                                   std::string* err) {
    auto& db = projectDb_(pid);
    db::UpdateSpec spec;
    spec.table = "subagentlist";
    spec.sets.push_back({"resumed_from", {db::Param::n(resumed_from)}});
    spec.sets.push_back({"lastupdate", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"subid", db::WhereItem::Op::Eq, {db::Param::n(subid)}});
    return db.execute(spec, err) > 0;
}

// 「谁是从这个 subid 重开出来的」—— 反查重开血缘。
// 参数：pid = 项目 id；conv_id = 会话（<=0 = 不限会话）；subid = 被重开的那个 subid。
// 返回：重开它的新子 Agent 行（没有 ⇒ 空）。
std::vector<entity::SubAgentRow> SubAgentModel::listResumedFrom(long long pid, long long conv_id,
                                                                 long long subid, std::string* err) {
    auto& db = projectDb_(pid);
    db::QueryCond cond;
    cond.table = "subagentlist";
    cond.fields = "*";
    if (conv_id > 0) {
        cond.wheres.push_back({"conv_id", db::WhereItem::Op::Eq, {db::Param::n(conv_id)}});
    }
    cond.wheres.push_back({"resumed_from", db::WhereItem::Op::Eq, {db::Param::n(subid)}});
    cond.orders.push_back({"subid", true});
    return entity::SubAgentRow::fromRawRows(db.query(cond, err));
}

}  // namespace agent::storage::model
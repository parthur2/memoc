// model/register/agent/agent_model.cpp —— AgentModel 实现
#include "agent/agent_model.h"

#include <algorithm>
#include <cstdlib>

#include "storage/db/infra/infra.h"
#include "storage/model/schema/registry_schema.h"

namespace agent::storage::model {

using entity::AgentRow;

namespace {

// 按 agent_name 查 id；查不到返回 0（表不存在时也返回 0，不报错）。
long long idByNameOf(db::Db& db, const std::string& agent_name) {
    db::QueryCond cond;
    cond.table = "agentlist";
    cond.fields = "agent_id";
    cond.wheres.push_back({"agent_name", db::WhereItem::Op::Eq, {db::Param::t(agent_name)}});
    cond.limit = 1;
    auto opt = db.first(cond);
    if (!opt) return 0;
    return std::atoll(opt->get("agent_id").c_str());
}

// 老库补列（幂等）：逐条查 PRAGMA table_info，缺哪列补哪列（列已在就跳过；表还不存在 ⇒ 跳过）。
// 参数：db = registry 库；table_found = agentlist 表是否存在（出参）；err = 出错原因（可空）。
bool addMissingColumns(db::Db& db, bool* table_found, std::string* err) {
    *table_found = false;
    for (const auto& add : schema::kRegistryColumnAdditions) {
        std::string e;
        const auto cols = db.getColumn("name", std::string("PRAGMA table_info(") +
                                                    add.table + ")", {}, &e);
        if (!e.empty()) { if (err) *err = e; return false; }
        if (cols.empty()) continue;
        *table_found = true;
        if (std::find(cols.begin(), cols.end(), std::string(add.column)) != cols.end()) continue;
        const std::string sql = std::string("ALTER TABLE ") + add.table +
                                 " ADD COLUMN " + add.column + " " + add.decl;
        if (!db.execMulti(sql.c_str(), err)) return false;
    }
    return true;
}

// 老库改名：'default' ⇒ 'worker'（**agent_id 不变** ⇒ 历史会话归属不丢），并置 is_subagent=1。
// 已有 'worker' 行 ⇒ 只把它的 is_subagent 置 1（不改名、不动 id）；其余 agent 一律保持 0。
// 参数：db = registry 库；err = 出错原因（可空）。返回 false = 迁移失败。
bool renameLegacyAgent(db::Db& db, std::string* err) {
    if (idByNameOf(db, schema::kAgentNameWorker) <= 0) {
        if (idByNameOf(db, schema::kAgentNameLegacy) <= 0) return true;
        db::UpdateSpec spec;
        spec.table = "agentlist";
        spec.sets.push_back({"agent_name", {db::Param::t(schema::kAgentNameWorker)}});
        spec.wheres.push_back({"agent_name", db::WhereItem::Op::Eq,
                               {db::Param::t(schema::kAgentNameLegacy)}});
        if (db.execute(spec, err) < 0) return false;
    }
    db::UpdateSpec spec;
    spec.table = "agentlist";
    spec.sets.push_back({"is_subagent", {db::Param::n(1)}});
    spec.wheres.push_back({"agent_name", db::WhereItem::Op::Eq,
                           {db::Param::t(schema::kAgentNameWorker)}});
    return db.execute(spec, err) >= 0;
}

}  // namespace

long long AgentModel::idByName(const std::string& agent_name) {
    auto& db = registryDb_();
    db::QueryCond cond;
    cond.table = "agentlist";
    cond.fields = "agent_id";
    cond.wheres.push_back({"agent_name", db::WhereItem::Op::Eq,
                           {db::Param::t(agent_name)}});
    cond.limit = 1;
    auto opt = db.first(cond);
    if (!opt) return 0;
    return std::atoll(opt->get("agent_id").c_str());
}

long long AgentModel::ensure(const std::string& agent_name, const std::string& display_name,
                             std::string* err) {
    if (agent_name.empty()) {
        if (err) *err = "agent_name 为空";
        return 0;
    }
    auto& db = registryDb_();
    db::QueryCond cond;
    cond.table = "agentlist";
    cond.fields = "agent_id";
    cond.wheres.push_back({"agent_name", db::WhereItem::Op::Eq,
                           {db::Param::t(agent_name)}});
    cond.limit = 1;
    auto opt = db.first(cond, err);
    if (opt) return std::atoll(opt->get("agent_id").c_str());
    db::InsertSpec spec;
    spec.table = "agentlist";
    spec.columns = {"agent_name", "display_name"};
    spec.rows.push_back({db::Param::t(agent_name),
                          db::Param::t(display_name.empty() ? agent_name : display_name)});
    return db.insert(spec, err);
}

bool AgentModel::setDisplayName(const std::string& agent_name, const std::string& display_name,
                                 std::string* err) {
    auto& db = registryDb_();
    db::UpdateSpec spec;
    spec.table = "agentlist";
    spec.sets.push_back({"display_name", {db::Param::t(display_name)}});
    spec.wheres.push_back({"agent_name", db::WhereItem::Op::Eq,
                           {db::Param::t(agent_name)}});
    return db.execute(spec, err) > 0;
}

std::vector<AgentRow> AgentModel::listAll() {
    auto& db = registryDb_();
    db::QueryCond cond;
    cond.table = "agentlist";
    cond.fields = "agent_id, agent_name, display_name, is_subagent";
    cond.orders.push_back({"agent_id", true});
    return AgentRow::fromRawRows(db.query(cond));
}

bool AgentModel::get(long long id, entity::AgentRow* out, std::string* err) {
    auto& db = registryDb_();
    db::QueryCond cond;
    cond.table = "agentlist";
    cond.fields = "agent_id, agent_name, display_name, is_subagent";
    cond.wheres.push_back({"agent_id", db::WhereItem::Op::Eq, {db::Param::n(id)}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    if (rows.empty()) return false;
    if (out) *out = AgentRow::fromRawRow(rows[0]);
    return true;
}

// 老库迁移（幂等）：agentlist 补 is_subagent 列 + 'default' 改名 'worker'（表还不存在 ⇒ 跳过）。
// 参数：err = 出错原因（可空）。返回 false = 迁移失败。
bool AgentModel::migrateSubAgent(std::string* err) {
    auto& db = registryDb_();
    bool table_found = false;
    if (!addMissingColumns(db, &table_found, err)) return false;
    if (!table_found) return true;
    return renameLegacyAgent(db, err);
}

// 按 agent_id 设置「可否作子 Agent」标记。
// 参数：agent_id = agentlist.agent_id；is_subagent = 0/1；err = 出错原因（可空）。
bool AgentModel::setSubAgentFlag(long long agent_id, int is_subagent, std::string* err) {
    auto& db = registryDb_();
    db::UpdateSpec spec;
    spec.table = "agentlist";
    spec.sets.push_back({"is_subagent", {db::Param::n(is_subagent ? 1 : 0)}});
    spec.wheres.push_back({"agent_id", db::WhereItem::Op::Eq, {db::Param::n(agent_id)}});
    return db.execute(spec, err) > 0;
}

// 全部「可作子 Agent」的 Agent（is_subagent=1；按 agent_id 升序）。
// 参数：err = 出错原因（可空）。
std::vector<AgentRow> AgentModel::listSubAgents(std::string* err) {
    auto& db = registryDb_();
    db::QueryCond cond;
    cond.table = "agentlist";
    cond.fields = "agent_id, agent_name, display_name, is_subagent";
    cond.wheres.push_back({"is_subagent", db::WhereItem::Op::Eq, {db::Param::n(1)}});
    cond.orders.push_back({"agent_id", true});
    return AgentRow::fromRawRows(db.query(cond, err));
}

}  // namespace agent::storage::model

// model/entity/agent.cpp —— AgentRow 转换实现
#include "storage/model/entity/agent.h"

#include <cstdlib>

#include "storage/model/schema/registry_schema.h"

namespace agent::storage::model::entity {

namespace {
std::map<std::string, long long> g_agent_name_map;
}  // namespace

// 存进进程内快照（建库钩子内只查内存，不能查库）；老名 'default' 已改名 'worker'（同一行同一 id）
// ⇒ 补一个别名，让老会话 config 里的 "agent_name":"default" 仍解析到原来的 agent_id（不丢归属）。
// 参数：names = 名字 → agent_id 映射。
void setAgentNameMap(const std::map<std::string, long long>& names) {
    g_agent_name_map = names;
    if (g_agent_name_map.count(schema::kAgentNameLegacy) == 0) {
        const auto it = g_agent_name_map.find(schema::kAgentNameWorker);
        if (it != g_agent_name_map.end()) g_agent_name_map[schema::kAgentNameLegacy] = it->second;
    }
}

const std::map<std::string, long long>& agentNameMap() {
    return g_agent_name_map;
}

AgentRow AgentRow::fromRawRow(const db::RawRow& r) {
    AgentRow a;
    a.agent_id = std::atoll(r.get("agent_id").c_str());
    a.agent_name = r.get("agent_name");
    a.display_name = r.get("display_name");
    a.is_subagent = std::atoi(r.get("is_subagent").c_str());
    return a;
}

std::vector<AgentRow> AgentRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<AgentRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

}  // namespace agent::storage::model::entity

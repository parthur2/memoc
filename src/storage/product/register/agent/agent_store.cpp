// product/register/agent/agent_store.cpp —— Agent 清单业务流实现
#include "agent/agent_store.h"

namespace agent::storage::product {

using model::entity::AgentRow;

std::vector<AgentRow> AgentStore::listAgents() {
    return model_.listAll();
}

long long AgentStore::agentIdByName(const std::string& agent_name) {
    return model_.idByName(agent_name);
}

long long AgentStore::ensureAgent(const std::string& agent_name, const std::string& display_name,
                                  std::string* err) {
    return model_.ensure(agent_name, display_name, err);
}

bool AgentStore::getAgent(long long id, model::entity::AgentRow* out, std::string* err) {
    return model_.get(id, out, err);
}

bool AgentStore::migrateSubAgent(std::string* err) {
    return model_.migrateSubAgent(err);
}

bool AgentStore::setSubAgentFlag(long long agent_id, int is_subagent, std::string* err) {
    return model_.setSubAgentFlag(agent_id, is_subagent, err);
}

std::vector<AgentRow> AgentStore::listSubAgents(std::string* err) {
    return model_.listSubAgents(err);
}

int AgentStore::syncFromItems(const std::vector<std::pair<std::string, std::string>>& items,
                              std::string* err) {
    int count = 0;
    for (const auto& it : items) {
        const std::string& agentName = it.first;
        if (agentName.empty()) continue;
        const std::string& display = it.second.empty() ? agentName : it.second;
        const long long existing = model_.idByName(agentName);
        if (existing > 0) {
            // 同名行已在 ⇒ 只更新显示名（**不新建 ⇒ agent_id 不变 ⇒ 历史归属不受影响**）。
            std::string e;
            model_.setDisplayName(agentName, display, &e);
            ++count;
            continue;
        }
        std::string e;
        if (model_.ensure(agentName, display, &e) > 0) ++count;
    }
    return count;
}

}  // namespace agent::storage::product

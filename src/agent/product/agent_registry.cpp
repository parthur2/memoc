// product/agent_registry.cpp —— Agent yaml 清单 ⇄ registry.db agentlist 的同步实现
#include "product/agent_registry.h"

#include <filesystem>
#include <utility>
#include <vector>

#include "storage/product/bridge/facade/storage.h"

namespace agent::product {

int syncAgentListFromYamlDir(const std::string& agent_dir,
                             std::map<std::string, agent::AgentDef>* defs,
                             std::string* err) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<std::pair<std::string, std::string>> items;
    for (const auto& entry : fs::directory_iterator(agent_dir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() != ".yaml") continue;
        const std::string agent_name = entry.path().stem().string();
        if (agent_name.empty()) continue;
        const agent::AgentDef def = agent::AgentDef::loadFromYaml(entry.path().string());
        if (defs) (*defs)[agent_name] = def;
        items.emplace_back(agent_name, def.name.empty() ? agent_name : def.name);
    }
    if (items.empty()) return 0;
    const int n = agent::storage::Storage::instance().agents().syncFromItems(items, err);
    // 🔴 同步完刷新「名字 → id」快照（project 库的建表钩子在建库锁内跑 ⇒ 钩子里不能查 registry.db）。
    agent::storage::Storage::instance().refreshAgentNameMap();
    return n;
}

bool markSubAgentRole(const std::string& agent_name, std::string* err) {
    if (agent_name.empty()) return true;
    auto& agents = agent::storage::Storage::instance().agents();
    const long long wid = agents.agentIdByName(agent_name);
    if (wid <= 0) {
        if (err) *err = "agent not in agentlist: " + agent_name;
        return false;
    }
    return agents.setSubAgentFlag(wid, 1, err);
}

}  // namespace agent::product

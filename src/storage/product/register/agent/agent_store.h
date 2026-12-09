// product/register/agent/agent_store.h —— Agent 清单业务流程封装
// 业务规则：Agent 清单来自「随包部署的 yaml 文件目录」，表里存**文件名**与**显示名**；
//           project.db 的会话/消息只存 agent_id（数字）⇒ 改名不影响历史归属。
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "storage/model/entity/agent.h"
#include "storage/model/manager/model_manager.h"
#include "storage/model/register/agent/agent_model.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class AgentStore {
public:
    friend class ::agent::storage::Storage;
    explicit AgentStore(model::AgentModel& m) : model_(m) {}

    /// 全部 Agent（按 agent_id 升序）。
    std::vector<model::entity::AgentRow> listAgents();
    /// 按 agent_name（文件名，不含扩展名）查 id；查不到返回 0。
    long long agentIdByName(const std::string& agent_name);
    /// 按 agent_name 查 id；查不到则新建并返回新 id。
    long long ensureAgent(const std::string& agent_name, const std::string& display_name,
                          std::string* err);
    /// 按 id 取一行；查不到返回 false。
    bool getAgent(long long id, model::entity::AgentRow* out, std::string* err);
    /// 老库迁移（幂等）：agentlist 补 is_subagent 列 + 'default' 改名 'worker'。
    /// 参数：err = 出错原因（可空）。返回 false = 迁移失败。
    bool migrateSubAgent(std::string* err);
    /// 按 id 设置「可否作子 Agent」标记（1 = 可以 / 0 = 不可以）。
    /// 参数：agent_id = agentlist.agent_id；is_subagent = 0/1；err = 出错原因（可空）。
    bool setSubAgentFlag(long long agent_id, int is_subagent, std::string* err);
    /// 全部「可作子 Agent」的 Agent（按 agent_id 升序）。
    /// 参数：err = 出错原因（可空）。
    std::vector<model::entity::AgentRow> listSubAgents(std::string* err);

    /// **把 Agent 清单同步进 agentlist**：已存在同名行 ⇒ 只更新 display_name
    /// （**不新建、不改 id** ⇒ 历史归属不受影响）；不存在 ⇒ 新建一行。
    /// 参数：items = (agent_name, display_name) 列表；返回同步进来的行数（-1 = 失败）。
    int syncFromItems(const std::vector<std::pair<std::string, std::string>>& items,
                      std::string* err);

private:
    model::AgentModel& model_;
    model::AgentModel& agentModel_() {
        return model::ModelManager::instance().agents();
    }
};

}  // namespace agent::storage::product

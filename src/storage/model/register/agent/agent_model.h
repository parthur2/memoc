// model/register/agent/agent_model.h —— AgentModel（registry.db.agentlist 的便捷封装）
// 持 DbManager 引用，按需拿 registry Db。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_manager.h"
#include "storage/model/entity/agent.h"

namespace agent::storage::model {

class AgentModel {
private:
    friend class RegisterModels;
    // 构造即跑老库迁移（补 is_subagent 列 + 'default' 改名 'worker'）⇒ 老库一开就升级。
    explicit AgentModel(db::DbManager& mgr) : mgr_(mgr) { migrateSubAgent(nullptr); }

public:
    /// 按 agent_name（文件名，不含扩展名）查 id；查不到返回 0（不报错）。
    long long idByName(const std::string& agent_name);
    /// 按 agent_name 查 id；查不到则**新建一行**并返回新 id（幂等：同名只建一次）。
    long long ensure(const std::string& agent_name, const std::string& display_name,
                     std::string* err);
    /// 更新 display_name（按 agent_name 命中；没有这行则不建）。
    bool setDisplayName(const std::string& agent_name, const std::string& display_name,
                         std::string* err);
    /// 全部 Agent（按 agent_id 升序）。
    std::vector<entity::AgentRow> listAll();
    /// 按 id 取一行；查不到返回 false。
    bool get(long long id, entity::AgentRow* out, std::string* err);
    /// 老库迁移（幂等）：agentlist 补 is_subagent 列 + 'default' 改名 'worker'。
    /// 参数：err = 出错原因（可空）。返回 false = 迁移失败。
    bool migrateSubAgent(std::string* err);
    /// 按 agent_id 设置「可否作子 Agent」标记。
    /// 参数：agent_id = agentlist.agent_id；is_subagent = 0/1；err = 出错原因（可空）。
    bool setSubAgentFlag(long long agent_id, int is_subagent, std::string* err);
    /// 全部「可作子 Agent」的 Agent（is_subagent=1；按 agent_id 升序）。
    /// 参数：err = 出错原因（可空）。
    std::vector<entity::AgentRow> listSubAgents(std::string* err);

private:
    db::DbManager& mgr_;
    db::Db& registryDb_() { return mgr_.registry(); }
};

}  // namespace agent::storage::model

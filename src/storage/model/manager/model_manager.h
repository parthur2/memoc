// model/manager/model_manager.h —— model 层 multi 主入口(与 db::DbManager 对称)
// 持有 2 个 sub-manager:RegisterModels(registry.db 5 个 Model) + ProjectModels(project.db 8 个 Model)。
// Model ctor 私有 + friend RegisterModels/ProjectModels;ModelManager 不直接构造 Model。
// 旧 API(workspaces/sessions/... 等 10 个)保留为转发 inline,新代码推荐走 register_models()/project_models()。
#pragma once

#include <map>
#include <memory>
#include <string>

#include "storage/db/db_manager.h"
#include "storage/model/manager/project_models.h"
#include "storage/model/manager/register_models.h"

namespace agent::storage::model {

/// 老会话 config 的 agent 归属迁移：`"agent_name":"default"` ⇒ `"agent_id":N`。
/// 🔴 需求：会话的 agent 归属改存**数字 id**（跨库引用 registry.db.agentlist）。
///    查不到名字 ⇒ 落 0（**不编 id**）；已有 agent_id 键的行跳过（幂等）。
/// 参数：db = project 库；err = 出错原因。返回 false = 迁移失败。
bool migrateSessionConfigAgentId(db::Db& db, std::string* err);

class ModelManager final {
public:
    static ModelManager& instance();

    // 启动:注入 DbManager 引用,构造 2 个 sub-manager。
    void init(db::DbManager& dbm);
    // 关闭:释放 2 个 sub-manager,置空 DbManager 引用。
    void shutdown();
    bool ready() const { return dbm_ != nullptr; }
    db::DbManager& db() { return *dbm_; }

    // 新分发 API:推荐用法
    RegisterModels& register_models();
    ProjectModels&  project_models();

    // 旧 API:保留为转发,业务调用方不需改动。store 内 helper 可逐步迁移到 register_models()/project_models()
    WorkspaceModel& workspaces()   { return register_models().workspaces(); }
    ProjectModel&   projects()     { return register_models().projects(); }
    ProviderModel&  providers()    { return register_models().providers(); }
    ConfigModel&    configs()      { return register_models().configs(); }
    MetaModel&      metas()        { return register_models().metas(); }
    AgentModel&     agents()       { return register_models().agents(); }
    SessionModel&   sessions()     { return project_models().sessions(); }
    MessageModel&   messages()     { return project_models().messages(); }
    RoundModel&     rounds()       { return project_models().rounds(); }
    ToolCallModel&  toolcalls()    { return project_models().toolcalls(); }
    OpLogModel&     oplogs()       { return project_models().oplogs(); }
    SubAgentModel&  subagents()    { return project_models().subagents(); }
    ProjectTableModel& project_table() { return project_models().project_table(); }
    MessageQueueModel& message_queues() { return project_models().message_queues(); }
    // 跨表读模型（SQL 拼装归 model 层；业务口径归 product 层）。
    LogReadModel&  log_read()  { return project_models().log_read(); }
    TreeReadModel& tree_read() { return project_models().tree_read(); }

private:
    // 启动即登记全部项目的 pid → ws 路由（见 .cpp 的 bindAllProjects_）。
    void bindAllProjects_();
    // 启动即把活跃工作区对齐到 registry 的第一个工作区（见 .cpp 的 alignActiveWorkspace_）。
    void alignActiveWorkspace_();
    ModelManager() = default;
    ~ModelManager() = default;
    ModelManager(const ModelManager&) = delete;
    ModelManager& operator=(const ModelManager&) = delete;

    db::DbManager* dbm_ = nullptr;
    std::unique_ptr<RegisterModels> reg_;
    std::unique_ptr<ProjectModels>  proj_;
};

}  // namespace agent::storage::model

// model/manager/register_models.h —— registry.db 6 个 Model 的 sub-manager
// 持有 WorkspaceModel / ProjectModel / ProviderModel / ConfigModel / MetaModel / AgentModel 实例。
// 由 ModelManager 独占持有,外部通过 ModelManager::register_models() 访问。
#pragma once

#include <memory>

#include "storage/db/db_manager.h"

namespace agent::storage::model {

class WorkspaceModel;
class ProjectModel;
class ProviderModel;
class ConfigModel;
class MetaModel;
class AgentModel;
class ToastLogModel;

class RegisterModels {
public:
    explicit RegisterModels(db::DbManager& dbm);
    ~RegisterModels();

    WorkspaceModel& workspaces();
    ProjectModel&   projects();
    ProviderModel&  providers();
    ConfigModel&    configs();
    MetaModel&      metas();
    AgentModel&     agents();
    ToastLogModel&  toastLogs();

private:
    RegisterModels(const RegisterModels&) = delete;
    RegisterModels& operator=(const RegisterModels&) = delete;

    db::DbManager& mgr_;
    std::unique_ptr<WorkspaceModel> ws_;
    std::unique_ptr<ProjectModel>   proj_;
    std::unique_ptr<ProviderModel>  prov_;
    std::unique_ptr<ConfigModel>    cfg_;
    std::unique_ptr<MetaModel>      meta_;
    std::unique_ptr<AgentModel>     agent_;
    std::unique_ptr<ToastLogModel>  toast_;
};

}  // namespace agent::storage::model

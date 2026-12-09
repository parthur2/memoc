// model/manager/register_models.cpp —— RegisterModels 实现
#include "manager/register_models.h"

#include "register/agent/agent_model.h"
#include "register/config/config_model.h"
#include "register/meta/meta_model.h"
#include "register/project/project_model.h"
#include "register/provider/provider_model.h"
#include "register/toast_log/toast_log_model.h"
#include "register/workspace/workspace_model.h"

namespace agent::storage::model {

RegisterModels::RegisterModels(db::DbManager& dbm) : mgr_(dbm) {
    ws_.reset(new WorkspaceModel(mgr_));
    proj_.reset(new ProjectModel(mgr_));
    prov_.reset(new ProviderModel(mgr_));
    cfg_.reset(new ConfigModel(mgr_));
    meta_.reset(new MetaModel(mgr_));
    agent_.reset(new AgentModel(mgr_));
    toast_.reset(new ToastLogModel(mgr_));
}

RegisterModels::~RegisterModels() = default;

WorkspaceModel& RegisterModels::workspaces() { return *ws_; }
ProjectModel&   RegisterModels::projects()   { return *proj_; }
ProviderModel&  RegisterModels::providers()  { return *prov_; }
ConfigModel&    RegisterModels::configs()    { return *cfg_; }
MetaModel&      RegisterModels::metas()      { return *meta_; }
AgentModel&     RegisterModels::agents()     { return *agent_; }
ToastLogModel&  RegisterModels::toastLogs()  { return *toast_; }

}  // namespace agent::storage::model

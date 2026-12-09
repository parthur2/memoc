// product/workspace/workspace_store.h —— 工作区业务流程封装
// 业务规则：默认工作区保护、命名规范化、空工作区删除策略。
#pragma once

#include <string>
#include <vector>

#include "storage/model/manager/model_manager.h"
#include "storage/model/register/workspace/workspace_model.h"
#include "storage/model/entity/workspace.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class WorkspaceStore {
public:
    friend class ::agent::storage::Storage;
    explicit WorkspaceStore(model::WorkspaceModel& m) : model_(m) {}

    long long ensureWorkspace(std::string_view name, std::string* err);
    std::vector<model::entity::WorkspaceRow> listAll();
    bool renameWorkspace(long long id, std::string_view name, std::string* err);
    model::DeleteWorkspaceStatus deleteWorkspace(long long id, long long* project_count,
                                                 std::string* err);
    bool getWorkspace(long long id, model::entity::WorkspaceRow* out, std::string* err);
    bool setSortOrder(long long id, int sort_order, std::string* err);
    bool touchOpen(long long id, std::string* err);

private:
    model::WorkspaceModel& model_;
    // helper：走下一层入口 ModelManager，与 db 层 projectDb_(pid) 命名对齐
    model::WorkspaceModel& workspaceModel_() {
        return model::ModelManager::instance().workspaces();
    }
};

}  // namespace agent::storage::product
// product/workspace/workspace_store.cpp —— 工作区业务流实现
#include "workspace/workspace_store.h"

#include "storage/model/schema/registry_schema.h"

namespace agent::storage::product {

using model::entity::WorkspaceRow;

long long WorkspaceStore::ensureWorkspace(std::string_view name, std::string* err) {
    // 业务决策：空名 / 默认名 → 默认工作区 id
    if (name.empty() || name == "default" || name == "默认") {
        return model::schema::kDefaultWorkspaceId;
    }
    return model_.ensure(name, err);
}

std::vector<WorkspaceRow> WorkspaceStore::listAll() {
    return model_.listAll();
}

bool WorkspaceStore::renameWorkspace(long long id, std::string_view name, std::string* err) {
    if (id == model::schema::kDefaultWorkspaceId) {
        if (err) *err = "cannot rename default workspace";
        return false;
    }
    return model_.rename(id, name, err);
}

model::DeleteWorkspaceStatus WorkspaceStore::deleteWorkspace(long long id, long long* project_count,
                                                             std::string* err) {
    return model_.deleteEmpty(id, project_count, err);
}

bool WorkspaceStore::getWorkspace(long long id, model::entity::WorkspaceRow* out,
                                  std::string* err) {
    return model_.get(id, out, err);
}

bool WorkspaceStore::setSortOrder(long long id, int sort_order, std::string* err) {
    return model_.setSortOrder(id, sort_order, err);
}

bool WorkspaceStore::touchOpen(long long id, std::string* err) {
    return model_.touchOpen(id, err);
}

}  // namespace agent::storage::product
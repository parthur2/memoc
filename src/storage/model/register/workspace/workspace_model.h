// model/workspace/workspace_model.h —— WorkspaceModel（针对 workspaces 表的便捷封装）
// 持 DbManager 引用，按需拿 registry Db。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_manager.h"
#include "storage/model/entity/workspace.h"

namespace agent::storage::model {

enum class DeleteWorkspaceStatus { Ok, DefaultWorkspace, NotFound, NotEmpty, Error };

class WorkspaceModel {
private:
    friend class RegisterModels;
    explicit WorkspaceModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
    long long ensure(std::string_view name, std::string* err);
    std::vector<entity::WorkspaceRow> listAll();
    bool rename(long long id, std::string_view name, std::string* err);
    DeleteWorkspaceStatus deleteEmpty(long long id, long long* project_count,
                                      std::string* err);
    bool get(long long id, entity::WorkspaceRow* out, std::string* err);
    bool setSortOrder(long long id, int sort_order, std::string* err);
    bool touchOpen(long long id, std::string* err);

private:
    db::DbManager& mgr_;
    // helper：走下一层入口 DbManager::registry()，与 db 层 projectDb_(pid) 命名对齐
    db::Db& registryDb_() { return mgr_.registry(); }
};

}  // namespace agent::storage::model
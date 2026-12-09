// product/project/project_store.h —— 项目业务流程封装
#pragma once

#include <string>
#include <vector>

#include "storage/model/manager/model_manager.h"
#include "storage/model/register/project/project_model.h"
#include "storage/model/entity/project.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class ProjectStore {
public:
    friend class ::agent::storage::Storage;
    explicit ProjectStore(model::ProjectModel& m) : model_(m) {}

    long long ensureProject(long long ws_id, std::string_view abs_path,
                            std::string_view display_name, std::string* err);
    bool renameProject(long long pid, std::string_view name, std::string* err);
    bool moveProject(long long pid, long long ws_id, std::string* err);
    bool deleteProject(long long pid, std::string* err);
    bool markMissing(long long pid, bool missing, std::string* err);
    bool touchSession(long long pid, std::string* err);
    bool get(long long pid, model::entity::ProjectRow* out, std::string* err);
    bool stats(long long pid, model::ProjectStats* out, std::string* err);
    std::vector<model::entity::ProjectRow> listByWorkspace(long long ws_id);

private:
    // 把项目库目录从旧工作区搬到新工作区（move_project 的物理部分）。
    bool relocateDbDir_(long long pid, long long from_ws, long long to_ws, std::string* err);
    model::ProjectModel& model_;
    model::ProjectModel& projectModel_() {
        return model::ModelManager::instance().projects();
    }
};

}  // namespace agent::storage::product
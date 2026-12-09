// model/project/project_model.h —— ProjectModel（针对 projectlist 表的便捷封装）
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_manager.h"
#include "storage/model/entity/project.h"

namespace agent::storage::model {

struct ProjectStats {
    long long sessions = 0;
    long long messages = 0;
    long long bytes = 0;
};

class ProjectModel {
private:
    friend class RegisterModels;
    explicit ProjectModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
    long long ensure(long long ws_id, std::string_view abs_path,
                     std::string_view display_name, std::string* err);
    bool findByPath(std::string_view abs_path, entity::ProjectRow* out);
    bool get(long long pid, entity::ProjectRow* out, std::string* err = nullptr);
    std::vector<entity::ProjectRow> listByWorkspace(long long ws_id);
    bool rename(long long pid, std::string_view name, std::string* err);
    bool moveTo(long long pid, long long ws_id, std::string* err);
    bool remove(long long pid, std::string* err);
    bool markMissing(long long pid, bool missing, std::string* err);
    bool touchSession(long long pid, std::string* err);
    bool stats(long long pid, ProjectStats* out, std::string* err);

private:
    db::DbManager& mgr_;
    db::Db& registryDb_() { return mgr_.registry(); }
    // 登记 pid → ws 路由（DbManager::project 据此定位项目库目录）。
    void bindWs_(long long pid, long long ws_id);
    // 既有项目行的显示名为空 ⇒ 用路径末段名补上（只补空，不覆盖用户改过的名）。
    bool fillEmptyName_(long long pid, std::string_view abs_path);
};

}  // namespace agent::storage::model
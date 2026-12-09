// model/project/project/project_table_model.h —— ProjectTableModel（针对 project.db.project 表）
// 项目级元数据：path / display_name / session_count / last_update_at / created_at / schema_version。
// PK = project_id（与 registry.db.projectlist.project_id 对齐但独立于 registry 表）。
#pragma once

#include <string>

#include "storage/db/db_manager.h"
#include "storage/model/entity/project_table.h"

namespace agent::storage::model {

class ProjectTableModel {
private:
    friend class ProjectModels;
    explicit ProjectTableModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
    // 已存在则更新 path/display_name/last_update_at;否则插一条。
    // 返回 project_id(已存在的或新生成的)。
    long long initOrTouch(long long pid, std::string_view path,
                          std::string_view display_name, std::string* err);
    bool get(long long pid, entity::ProjectTableRow* out, std::string* err);
    bool setSessionCount(long long pid, long long n, std::string* err);
    bool touch(long long pid, std::string* err);
    bool updateSchema(long long pid, int schema_version, std::string* err);

private:
    db::DbManager& mgr_;
    db::Db& projectDb_(long long pid) { return mgr_.project(pid); }
};

}  // namespace agent::storage::model

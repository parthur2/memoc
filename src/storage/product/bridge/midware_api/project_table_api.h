// product/bridge/midware_api/project_table_api.h —— midware 侧 project.db.project 表 API
// 与 project_list_api(registry.db.projectlist 全局列表)区分：本入口管项目库里的
// session_count/schema_version/created_at 等单项目元数据。
#pragma once

#include <string>
#include <string_view>

#include "storage/model/entity/project_table.h"

namespace agent::storage::product::bridge {

class ProjectTableApi {
public:
    static ProjectTableApi& instance();

    // 取项目级元数据(不存在 false)
    bool getProjectTable(long long pid, agent::storage::model::entity::ProjectTableRow* out,
                         std::string* err);
    // 直接改 session_count
    bool setProjectSessionCount(long long pid, long long n, std::string* err);
    // 刷新 last_update_at
    bool touchProject(long long pid, std::string* err);
    // 更新 schema_version(migration 用)
    bool updateProjectSchema(long long pid, int schema_version, std::string* err);
    // 已存在则 touch path/display_name;否则 insert
    long long initOrTouchProject(long long pid, std::string_view path,
                                  std::string_view display_name, std::string* err);
};

}  // namespace agent::storage::product::bridge
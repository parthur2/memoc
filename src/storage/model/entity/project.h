// model/entity/project.h —— 项目行结构（POD）+ RawRow 转换
// 对应 registry.db.projectlist 表。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

struct ProjectRow {
    long long   project_id = 0;
    long long   workspace_id = 0;
    std::string path;
    std::string path_key;
    std::string display_name;
    std::string root_dir;
    int         session_count = 0;
    long long   created_at = 0;
    long long   last_open_at = 0;
    long long   last_session_at = 0;
    bool        missing = false;

    static ProjectRow fromRawRow(const db::RawRow& r);
    static std::vector<ProjectRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

}  // namespace agent::storage::model::entity
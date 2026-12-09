// model/entity/project_table.h —— project.db.project 表行结构(POD)+ RawRow 转换
// 对应 project.db.project 表。注意:不同于 registry.db.projectlist 表;
// 项目级 project 表存的是项目级元数据(session_count / schema_version 等)。
#pragma once

#include <cstdlib>
#include <string>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

struct ProjectTableRow {
    long long   project_id = 0;
    std::string path;
    std::string display_name;
    long long   session_count = 0;
    long long   last_update_at = 0;
    long long   created_at = 0;
    int         schema_version = 1;

    static ProjectTableRow fromRawRow(const db::RawRow& r);
    static std::vector<ProjectTableRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

}  // namespace agent::storage::model::entity

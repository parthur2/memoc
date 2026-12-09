// model/entity/workspace.h —— 工作区行结构（POD）+ RawRow 转换
// 对应 registry.db.workspaces 表。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

struct WorkspaceRow {
    long long   workspace_id = 0;
    std::string name;
    int         sort_order = 0;
    long long   created_at = 0;
    long long   last_open_at = 0;

    static WorkspaceRow fromRawRow(const db::RawRow& r);
    static std::vector<WorkspaceRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

}  // namespace agent::storage::model::entity
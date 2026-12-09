// model/entity/workspace.cpp —— WorkspaceRow 转换实现
#include "storage/model/entity/workspace.h"

#include <cstdlib>

namespace agent::storage::model::entity {

WorkspaceRow WorkspaceRow::fromRawRow(const db::RawRow& r) {
    WorkspaceRow w;
    w.workspace_id = std::atoll(r.get("workspace_id").c_str());
    w.name         = r.get("name");
    w.sort_order   = std::atoi(r.get("sort_order").c_str());
    w.created_at   = std::atoll(r.get("created_at").c_str());
    w.last_open_at = std::atoll(r.get("last_open_at").c_str());
    return w;
}

std::vector<WorkspaceRow> WorkspaceRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<WorkspaceRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

}  // namespace agent::storage::model::entity
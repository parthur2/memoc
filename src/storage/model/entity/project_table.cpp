// model/entity/project_table.cpp —— ProjectTableRow 转换实现
#include "storage/model/entity/project_table.h"

namespace agent::storage::model::entity {

ProjectTableRow ProjectTableRow::fromRawRow(const db::RawRow& r) {
    ProjectTableRow p;
    p.project_id     = std::atoll(r.get("project_id").c_str());
    p.path           = r.get("path");
    p.display_name   = r.get("display_name");
    p.session_count  = std::atoll(r.get("session_count").c_str());
    p.last_update_at = std::atoll(r.get("last_update_at").c_str());
    p.created_at     = std::atoll(r.get("created_at").c_str());
    p.schema_version = std::atoi(r.get("schema_version").c_str());
    return p;
}

std::vector<ProjectTableRow> ProjectTableRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<ProjectTableRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

}  // namespace agent::storage::model::entity

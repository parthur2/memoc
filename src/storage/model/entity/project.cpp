// model/entity/project.cpp —— ProjectRow 转换实现
#include "storage/model/entity/project.h"

#include <cstdlib>

namespace agent::storage::model::entity {

ProjectRow ProjectRow::fromRawRow(const db::RawRow& r) {
    ProjectRow p;
    p.project_id      = std::atoll(r.get("project_id").c_str());
    p.workspace_id    = std::atoll(r.get("workspace_id").c_str());
    p.path            = r.get("path");
    p.path_key        = r.get("path_key");
    p.display_name    = r.get("display_name");
    p.root_dir        = r.get("root_dir");
    p.session_count   = std::atoi(r.get("session_count").c_str());
    p.created_at      = std::atoll(r.get("created_at").c_str());
    p.last_open_at    = std::atoll(r.get("last_open_at").c_str());
    long long lsa = std::atoll(r.get("last_session_at").c_str());
    p.last_session_at = lsa;
    p.missing         = std::atoi(r.get("missing").c_str()) != 0;
    return p;
}

std::vector<ProjectRow> ProjectRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<ProjectRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

}  // namespace agent::storage::model::entity
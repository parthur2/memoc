// model/workspace/workspace_model.cpp —— WorkspaceModel 实现
#include "workspace/workspace_model.h"

#include "storage/db/infra/infra.h"

namespace agent::storage::model {

using entity::WorkspaceRow;

long long WorkspaceModel::ensure(std::string_view name, std::string* err) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "workspaces";
    cond.fields = "workspace_id";
    cond.wheres.push_back({"name", db::WhereItem::Op::Eq,
                           {db::Param::t(std::string(name))}});
    cond.limit = 1;
    auto opt = db.first(cond, err);
    if (opt) return std::atoll(opt->get("workspace_id").c_str());
    long long now = db::infra::nowMs();
    db::InsertSpec spec;
    spec.table = "workspaces";
    spec.columns = {"name", "sort_order", "created_at", "last_open_at"};
    spec.rows.push_back({db::Param::t(std::string(name)),
                         db::Param::n(0),
                         db::Param::n(now),
                         db::Param::n(now)});
    return db.insert(spec, err);
}

std::vector<WorkspaceRow> WorkspaceModel::listAll() {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "workspaces";
    cond.fields = "workspace_id, name, sort_order, created_at, last_open_at";
    cond.orders.push_back({"sort_order", true});
    cond.orders.push_back({"workspace_id", true});
    return WorkspaceRow::fromRawRows(db.query(cond));
}

bool WorkspaceModel::rename(long long id, std::string_view name, std::string* err) {
    auto& db = mgr_.registry();
    db::UpdateSpec spec;
    spec.table = "workspaces";
    spec.sets.push_back({"name", {db::Param::t(std::string(name))}});
    spec.wheres.push_back({"workspace_id", db::WhereItem::Op::Eq,
                           {db::Param::n(id)}});
    return db.execute(spec, err) > 0;
}

DeleteWorkspaceStatus WorkspaceModel::deleteEmpty(long long id, long long* project_count,
                                                  std::string* err) {
    if (id == 1) return DeleteWorkspaceStatus::DefaultWorkspace;
    auto& db = mgr_.registry();
    // 检查项目数
    db::QueryCond cond;
    cond.table = "projectlist";
    cond.fields = "count(*) AS cnt";
    cond.wheres.push_back({"workspace_id", db::WhereItem::Op::Eq,
                           {db::Param::n(id)}});
    long long cnt = db.count(cond, err);
    if (project_count) *project_count = cnt;
    if (cnt > 0) return DeleteWorkspaceStatus::NotEmpty;
    db::DeleteSpec spec;
    spec.table = "workspaces";
    spec.wheres.push_back({"workspace_id", db::WhereItem::Op::Eq,
                           {db::Param::n(id)}});
    return db.execute(spec, err) > 0 ? DeleteWorkspaceStatus::Ok
                                     : DeleteWorkspaceStatus::Error;
}

bool WorkspaceModel::get(long long id, entity::WorkspaceRow* out, std::string* err) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "workspaces";
    cond.fields = "workspace_id, name, sort_order, created_at, last_open_at";
    cond.wheres.push_back({"workspace_id", db::WhereItem::Op::Eq,
                           {db::Param::n(id)}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    if (rows.empty()) return false;
    if (out) *out = WorkspaceRow::fromRawRow(rows[0]);
    return true;
}

bool WorkspaceModel::setSortOrder(long long id, int sort_order, std::string* err) {
    auto& db = mgr_.registry();
    db::UpdateSpec spec;
    spec.table = "workspaces";
    spec.sets.push_back({"sort_order", {db::Param::n(sort_order)}});
    spec.wheres.push_back({"workspace_id", db::WhereItem::Op::Eq,
                           {db::Param::n(id)}});
    return db.execute(spec, err) > 0;
}

bool WorkspaceModel::touchOpen(long long id, std::string* err) {
    auto& db = mgr_.registry();
    db::UpdateSpec spec;
    spec.table = "workspaces";
    spec.sets.push_back({"last_open_at", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"workspace_id", db::WhereItem::Op::Eq,
                           {db::Param::n(id)}});
    return db.execute(spec, err) > 0;
}

}  // namespace agent::storage::model
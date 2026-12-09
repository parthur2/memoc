// model/project/project_model.cpp —— ProjectModel 实现
#include "project/project_model.h"

#include <cstdlib>
#include <filesystem>

#include "storage/db/infra/infra.h"
#include "support/path_util.h"

namespace agent::storage::model {

using entity::ProjectRow;

void ProjectModel::bindWs_(long long pid, long long ws_id) {
    // 登记 pid → ws 路由：DbManager::project(pid) 据此定位 <root>/<wsId>/<pid>/project.db。
    // 🔴 不登记就回落 ws=1 ⇒ 其它工作区的项目库全落 ws=1 目录（与 projectDbPathOf 回显的路径不符）。
    if (pid > 0 && ws_id > 0) mgr_.bindProjectWs(pid, ws_id);
}

// 新建 (path_key miss) / 复用命中 (path_key hit)
// display_name 空 ⇒ 取路径末段名（目录名）；命中既有行且其名仍为空 ⇒ 顺手补上。
long long ProjectModel::ensure(long long ws_id, std::string_view abs_path,
                               std::string_view display_name, std::string* err) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "projectlist";
    cond.fields = "project_id, workspace_id, path, path_key, display_name, root_dir, session_count, created_at, last_open_at, last_session_at, missing";
    cond.wheres.push_back({"path_key", db::WhereItem::Op::Eq,
                           {db::Param::t(std::string(abs_path))}});
    cond.limit = 1;
    auto opt = db.first(cond, err);
    if (opt) {
        const long long pid = std::atoll(opt->get("project_id").c_str());
        bindWs_(pid, std::atoll(opt->get("workspace_id").c_str()));
        if (opt->get("display_name").empty()) fillEmptyName_(pid, abs_path);
        return pid;
    }

    const std::string name = display_name.empty()
                                 ? memoc::util::baseName(std::string(abs_path))
                                 : std::string(display_name);
    long long now = db::infra::nowMs();
    db::InsertSpec spec;
    spec.table = "projectlist";
    spec.columns = {"workspace_id", "path", "path_key", "display_name",
                    "root_dir", "session_count", "created_at", "last_open_at", "missing"};
    std::string root_dir = std::to_string(now);
    spec.rows.push_back({db::Param::n(ws_id > 0 ? ws_id : 1),
                         db::Param::t(std::string(abs_path)),
                         db::Param::t(std::string(abs_path)),
                         db::Param::t(name),
                         db::Param::t(root_dir),
                         db::Param::n(0),
                         db::Param::n(now),
                         db::Param::n(now),
                         db::Param::n(0)});
    const long long pid = db.insert(spec, err);
    bindWs_(pid, ws_id > 0 ? ws_id : 1);
    return pid;
}

// 既有项目行的显示名为空 ⇒ 用路径末段名补上（只补空，不覆盖用户改过的名）。
bool ProjectModel::fillEmptyName_(long long pid, std::string_view abs_path) {
    auto& db = mgr_.registry();
    db::UpdateSpec spec;
    spec.table = "projectlist";
    spec.sets.push_back({"display_name",
                          {db::Param::t(memoc::util::baseName(std::string(abs_path)))}});
    spec.wheres.push_back({"project_id", db::WhereItem::Op::Eq, {db::Param::n(pid)}});
    return db.execute(spec, nullptr) > 0;
}

bool ProjectModel::findByPath(std::string_view abs_path, ProjectRow* out) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "projectlist";
    cond.fields = "*";
    cond.wheres.push_back({"path_key", db::WhereItem::Op::Eq,
                           {db::Param::t(std::string(abs_path))}});
    cond.limit = 1;
    auto rows = db.query(cond);
    if (rows.empty()) return false;
    const ProjectRow row = ProjectRow::fromRawRow(rows[0]);
    if (out) *out = row;
    bindWs_(row.project_id, row.workspace_id);
    return true;
}

bool ProjectModel::get(long long pid, ProjectRow* out, std::string* err) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "projectlist";
    cond.fields = "*";
    cond.wheres.push_back({"project_id", db::WhereItem::Op::Eq,
                           {db::Param::n(pid)}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    if (rows.empty()) return false;
    const ProjectRow row = ProjectRow::fromRawRow(rows[0]);
    if (out) *out = row;
    bindWs_(row.project_id, row.workspace_id);
    return true;
}

std::vector<ProjectRow> ProjectModel::listByWorkspace(long long ws_id) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "projectlist";
    cond.fields = "*";
    if (ws_id > 0) {
        cond.wheres.push_back({"workspace_id", db::WhereItem::Op::Eq,
                               {db::Param::n(ws_id)}});
    }
    cond.orders.push_back({"last_open_at", false});
    auto rows = ProjectRow::fromRawRows(db.query(cond));
    for (const auto& r : rows) bindWs_(r.project_id, r.workspace_id);
    return rows;
}

bool ProjectModel::rename(long long pid, std::string_view name, std::string* err) {
    auto& db = mgr_.registry();
    db::UpdateSpec spec;
    spec.table = "projectlist";
    spec.sets.push_back({"display_name", {db::Param::t(std::string(name))}});
    spec.wheres.push_back({"project_id", db::WhereItem::Op::Eq,
                           {db::Param::n(pid)}});
    return db.execute(spec, err) > 0;
}

bool ProjectModel::moveTo(long long pid, long long ws_id, std::string* err) {
    auto& db = mgr_.registry();
    db::UpdateSpec spec;
    spec.table = "projectlist";
    spec.sets.push_back({"workspace_id", {db::Param::n(ws_id)}});
    spec.wheres.push_back({"project_id", db::WhereItem::Op::Eq,
                           {db::Param::n(pid)}});
    if (db.execute(spec, err) <= 0) return false;
    // 路由跟着走：项目库目录 = <root>/<新ws>/<pid>/
    bindWs_(pid, ws_id);
    return true;
}

bool ProjectModel::remove(long long pid, std::string* err) {
    auto& db = mgr_.registry();
    db::DeleteSpec spec;
    spec.table = "projectlist";
    spec.wheres.push_back({"project_id", db::WhereItem::Op::Eq,
                           {db::Param::n(pid)}});
    return db.execute(spec, err) > 0;
}

bool ProjectModel::markMissing(long long pid, bool missing, std::string* err) {
    auto& db = mgr_.registry();
    db::UpdateSpec spec;
    spec.table = "projectlist";
    spec.sets.push_back({"missing", {db::Param::n(missing ? 1 : 0)}});
    spec.wheres.push_back({"project_id", db::WhereItem::Op::Eq,
                           {db::Param::n(pid)}});
    return db.execute(spec, err) > 0;
}

bool ProjectModel::touchSession(long long pid, std::string* err) {
    auto& db = mgr_.registry();
    db::UpdateSpec spec;
    spec.table = "projectlist";
    spec.sets.push_back({"last_session_at", {db::Param::n(db::infra::nowMs())}});
    spec.wheres.push_back({"project_id", db::WhereItem::Op::Eq,
                           {db::Param::n(pid)}});
    return db.execute(spec, err) > 0;
}

bool ProjectModel::stats(long long pid, ProjectStats* out, std::string* err) {
    // 简化实现：只统计会话数（来自 registry）；消息/字节数按需扩展
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "projectlist";
    cond.fields = "session_count";
    cond.wheres.push_back({"project_id", db::WhereItem::Op::Eq,
                           {db::Param::n(pid)}});
    auto rows = db.query(cond, err);
    if (rows.empty()) return false;
    if (out) {
        out->sessions = std::atoll(rows[0].get("session_count").c_str());
        out->messages = 0;
        out->bytes = 0;
    }
    return true;
}

}  // namespace agent::storage::model
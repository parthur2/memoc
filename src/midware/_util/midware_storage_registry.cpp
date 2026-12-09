// midware/_util/midware_storage_registry.cpp —— midware 存储适配层:工作区 + 项目(registry 库)
// 承载 workspace/project 的增删改查、统计与缺失标记,1:1 走新 storage 的 registry store。
#include "midware/_util/midware_storage_impl.h"

namespace midware {

// ---- 工作区 ----
long long Store::ensureWorkspace(std::string_view name, std::string* err) {
    return agent::storage::Storage::instance().workspaces().ensureWorkspace(name, err);
}
std::vector<WorkspaceRow> Store::listWorkspaces() {
    auto rows = agent::storage::Storage::instance().workspaces().listAll();
    std::vector<WorkspaceRow> out;
    out.reserve(rows.size());
    for (auto& r : rows) {
        WorkspaceRow w;
        w.workspace_id  = r.workspace_id;
        w.name          = r.name;
        w.sort_order    = r.sort_order;
        w.created_at    = r.created_at;
        w.last_open_at  = r.last_open_at;
        out.push_back(std::move(w));
    }
    return out;
}
bool Store::renameWorkspace(long long id, std::string_view name, std::string* err) {
    return agent::storage::Storage::instance().workspaces().renameWorkspace(id, name, err);
}
bool Store::touchWorkspace(long long id, std::string* err) {
    (void)id; (void)err;
    // 新 WorkspaceStore 没暴露 touchWorkspace;用 SQL 直接更新 last_open_at
    std::string e;
    auto& reg = agent::storage::Storage::instance().db().registry();
    int rc = reg.execute("UPDATE workspaces SET last_open_at=? WHERE workspace_id=?",
                         P2(nowMs(), id), &e);
    if (rc <= 0 && !e.empty() && err) *err = e;
    return rc >= 0;
}
DeleteWorkspaceStatus Store::deleteWorkspace(long long id, long long* project_count, std::string* err) {
    // 旧语义:DefaultWorkspace(id=1)不让删;NotFound/NotEmpty 业务态;Error 内部失败
    if (id == schema::kDefaultWorkspaceId) return DeleteWorkspaceStatus::DefaultWorkspace;
    // 找 project 数
    long long cnt = 0;
    auto& reg = agent::storage::Storage::instance().db().registry();
    {
        std::string e;
        auto rows = reg.query(
            "SELECT COUNT(*) AS n FROM projectlist WHERE workspace_id=?",
            P1(id), &e);
        if (!e.empty()) { if (err) *err = e; return DeleteWorkspaceStatus::Error; }
        if (!rows.empty()) cnt = getRowInt64(rows.front(), "n", 0);
        if (project_count) *project_count = cnt;
    }
    if (cnt > 0) return DeleteWorkspaceStatus::NotEmpty;
    // 删
    std::string e;
    if (reg.execute("DELETE FROM workspaces WHERE workspace_id=?", P1(id), &e) < 0) {
        if (err) *err = e; return DeleteWorkspaceStatus::Error;
    }
    return DeleteWorkspaceStatus::Ok;
}

// ---- 项目 ----
long long Store::ensureProject(long long ws_id, const std::string& abs_path,
                               const std::string& display_name, std::string* err) {
    return agent::storage::Storage::instance().projects().ensureProject(ws_id, abs_path, display_name, err);
}
bool Store::findProjectByPath(const std::string& path, ProjectRow* out, std::string* err) {
    auto& reg = agent::storage::Storage::instance().db().registry();
    std::string e;
    auto rows = reg.query(
        "SELECT project_id, workspace_id, path, display_name, session_count, "
        "       created_at, last_open_at, missing "
        "  FROM projectlist WHERE LOWER(path)=LOWER(?) LIMIT 1",
        P1s(path), &e);
    if (!e.empty()) { if (err) *err = e; return false; }
    if (rows.empty()) return false;
    auto& r = rows.front();
    if (out) {
        out->project_id     = getRowInt64(r, "project_id");
        out->workspace_id   = getRowInt64(r, "workspace_id", schema::kDefaultWorkspaceId);
        out->path           = getRowStr(r, "path");
        // 旧字段：直接用 path
        out->path_key       = getRowStr(r, "path");
        out->display_name   = getRowStr(r, "display_name");
        out->root_dir       = std::to_string(out->project_id);
        out->session_count  = getRowInt(r, "session_count", 0);
        out->created_at     = getRowInt64(r, "created_at");
        out->last_open_at   = getRowInt64(r, "last_open_at");
        // 新表没单独字段
        out->last_session_at = getRowInt64(r, "last_open_at");
        out->missing        = getRowInt(r, "missing", 0) != 0;
    }
    return true;
}
bool Store::getProject(long long pid, ProjectRow* out, std::string* err) {
    auto& reg = agent::storage::Storage::instance().db().registry();
    std::string e;
    auto rows = reg.query(
        "SELECT project_id, workspace_id, path, display_name, session_count, "
        "       created_at, last_open_at, missing "
        "  FROM projectlist WHERE project_id=? LIMIT 1",
        P1(pid), &e);
    if (!e.empty()) { if (err) *err = e; return false; }
    if (rows.empty()) return false;
    auto& r = rows.front();
    if (out) {
        out->project_id     = getRowInt64(r, "project_id");
        out->workspace_id   = getRowInt64(r, "workspace_id", schema::kDefaultWorkspaceId);
        out->path           = getRowStr(r, "path");
        out->path_key       = getRowStr(r, "path");
        out->display_name   = getRowStr(r, "display_name");
        out->root_dir       = std::to_string(pid);
        out->session_count  = getRowInt(r, "session_count", 0);
        out->created_at     = getRowInt64(r, "created_at");
        out->last_open_at   = getRowInt64(r, "last_open_at");
        out->last_session_at = getRowInt64(r, "last_open_at");
        out->missing        = getRowInt(r, "missing", 0) != 0;
    }
    return true;
}
std::vector<ProjectRow> Store::listProjects(long long ws_id, std::string* err) {
    std::vector<ProjectRow> out;
    auto& reg = agent::storage::Storage::instance().db().registry();
    std::string e;
    auto rows = reg.query(
        "SELECT project_id, workspace_id, path, display_name, session_count, "
        "       created_at, last_open_at, missing "
        "  FROM projectlist WHERE workspace_id=? ORDER BY last_open_at DESC",
        P1(ws_id), &e);
    if (!e.empty()) { if (err) *err = e; return out; }
    for (auto& r : rows) {
        ProjectRow p;
        p.project_id      = getRowInt64(r, "project_id");
        p.workspace_id    = getRowInt64(r, "workspace_id", schema::kDefaultWorkspaceId);
        p.path            = getRowStr(r, "path");
        p.path_key        = getRowStr(r, "path");
        p.display_name    = getRowStr(r, "display_name");
        p.root_dir        = std::to_string(p.project_id);
        p.session_count   = getRowInt(r, "session_count", 0);
        p.created_at      = getRowInt64(r, "created_at");
        p.last_open_at    = getRowInt64(r, "last_open_at");
        p.last_session_at = getRowInt64(r, "last_open_at");
        p.missing         = getRowInt(r, "missing", 0) != 0;
        out.push_back(std::move(p));
    }
    return out;
}
bool Store::renameProject(long long pid, const std::string& name, std::string* err) {
    return agent::storage::Storage::instance().projects().renameProject(pid, name, err);
}
bool Store::moveProject(long long pid, long long ws_id, std::string* err) {
    return agent::storage::Storage::instance().projects().moveProject(pid, ws_id, err);
}
bool Store::deleteProject(long long pid, std::string* err, bool warn) {
    (void)warn;
    return agent::storage::Storage::instance().projects().deleteProject(pid, err);
}
bool Store::markMissing(long long pid, bool missing, std::string* err) {
    return agent::storage::Storage::instance().projects().markMissing(pid, missing, err);
}
bool Store::touchProjectSession(long long pid, std::string* err) {
    return agent::storage::Storage::instance().projects().touchSession(pid, err);
}
bool Store::syncSessionCount(long long pid, long long count, std::string* err) {
    // 新 ProjectStore 没暴露此方法;raw SQL 更新 session_count + last_session_at
    auto& reg = agent::storage::Storage::instance().db().registry();
    std::string e;
    int rc = reg.execute(
        "UPDATE projectlist SET session_count=?, last_session_at=?, last_open_at=? WHERE project_id=?",
        P4(count, nowMs(), nowMs(), pid), &e);
    if (rc < 0) { if (err) *err = e; return false; }
    return true;
}
bool Store::syncSessionCount(long long pid, std::nullptr_t, std::string* err) {
    // 旧语义:count 传 nullptr = 自动从本项目 conversationlist 统计
    auto& db = agent::storage::Storage::instance().db();
    std::string e;
    auto rows = db.project(pid).query(
        "SELECT COUNT(*) AS cnt FROM conversationlist WHERE is_delete=0", P0(), &e);
    if (!e.empty()) { if (err) *err = e; return false; }
    long long count = rows.empty() ? 0 : getRowInt64(rows.front(), "cnt");
    return syncSessionCount(pid, count, err);
}
Store::ProjectStats Store::projectStats(long long pid, std::string* err) {
    agent::storage::model::ProjectStats ns;
    if (!agent::storage::Storage::instance().projects().stats(pid, &ns, err))
        return ProjectStats{};
    ProjectStats out;
    out.sessions = ns.sessions;
    out.messages = ns.messages;
    out.bytes    = ns.bytes;
    return out;
}

}  // namespace midware

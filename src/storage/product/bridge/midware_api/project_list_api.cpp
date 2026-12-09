// product/bridge/midware_api/project_list_api.cpp —— 走新 Storage facade 包装
#include "storage/product/bridge/midware_api/project_list_api.h"

#include "storage/model/entity/workspace.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/meta/meta_store.h"
#include "storage/product/register/project/project_store.h"
#include "storage/product/register/workspace/workspace_store.h"

namespace agent::storage::product::bridge {

ProjectListApi& ProjectListApi::instance() {
    static ProjectListApi s;
    return s;
}

std::vector<WorkspaceInfo> ProjectListApi::listAllWorkspaces(std::string* err) {
    (void)err;
    auto rows = agent::storage::Storage::instance().workspaces().listAll();
    std::vector<WorkspaceInfo> out;
    out.reserve(rows.size());
    for (const auto& r : rows) {
        WorkspaceInfo w;
        w.workspace_id = r.workspace_id;
        w.name = r.name;
        w.sort_order = r.sort_order;
        w.created_at = r.created_at;
        w.last_open_at = r.last_open_at;
        out.push_back(std::move(w));
    }
    return out;
}

std::vector<ProjectInfo> ProjectListApi::listProjectsInWorkspace(long long ws_id, std::string* err) {
    (void)err;
    auto rows = agent::storage::Storage::instance().projects().listByWorkspace(ws_id);
    std::vector<ProjectInfo> out;
    out.reserve(rows.size());
    for (const auto& r : rows) {
        ProjectInfo p;
        p.project_id = r.project_id;
        p.workspace_id = r.workspace_id;
        p.path = r.path;
        p.display_name = r.display_name;
        p.root_dir = r.root_dir;
        p.session_count = r.session_count;
        p.created_at = r.created_at;
        p.last_open_at = r.last_open_at;
        p.last_session_at = r.last_session_at;
        p.missing = r.missing;
        out.push_back(std::move(p));
    }
    return out;
}

bool ProjectListApi::getProject(long long pid, ProjectInfo* out, std::string* err) {
    agent::storage::model::entity::ProjectRow r;
    if (!agent::storage::Storage::instance().projects().get(pid, &r, err)) {
        return false;
    }
    if (out) {
        out->project_id = r.project_id;
        out->workspace_id = r.workspace_id;
        out->path = r.path;
        out->display_name = r.display_name;
        out->root_dir = r.root_dir;
        out->session_count = r.session_count;
        out->created_at = r.created_at;
        out->last_open_at = r.last_open_at;
        out->last_session_at = r.last_session_at;
        out->missing = r.missing;
    }
    return true;
}

long long ProjectListApi::ensureProject(long long ws_id, const std::string& abs_path,
                                         const std::string& display_name, std::string* err) {
    return agent::storage::Storage::instance().projects().ensureProject(ws_id, abs_path, display_name, err);
}

// ---- Worker-6 新增:工作区/元数据 CRUD ----

bool ProjectListApi::getWorkspace(long long id,
                                   agent::storage::model::entity::WorkspaceRow* out,
                                   std::string* err) {
    if (!out) { if (err) *err = "out is null"; return false; }
    return agent::storage::Storage::instance().workspaces().getWorkspace(id, out, err);
}

bool ProjectListApi::setWorkspaceSortOrder(long long id, int order, std::string* err) {
    return agent::storage::Storage::instance().workspaces().setSortOrder(id, order, err);
}

bool ProjectListApi::touchWorkspaceOpen(long long id, std::string* err) {
    return agent::storage::Storage::instance().workspaces().touchOpen(id, err);
}

bool ProjectListApi::getMeta(std::string_view key, std::string* out, std::string* err) {
    if (!out) { if (err) *err = "out is null"; return false; }
    return agent::storage::Storage::instance().metas().get(key, out, err);
}

bool ProjectListApi::setMeta(std::string_view key, std::string_view value, std::string* err) {
    return agent::storage::Storage::instance().metas().set(key, value, err);
}

std::vector<MetaKv> ProjectListApi::listAllMeta() {
    return agent::storage::Storage::instance().metas().all();
}

}  // namespace agent::storage::product::bridge
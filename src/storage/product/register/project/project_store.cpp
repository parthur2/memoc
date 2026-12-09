// product/project/project_store.cpp —— 项目业务流实现
#include "project/project_store.h"

#include <filesystem>
#include <system_error>

#include "storage/db/db_manager.h"
#include "storage/model/schema/registry_schema.h"
#include "storage/product/register/paths/paths.h"

namespace agent::storage::product {

using agent::storage::model::entity::ProjectRow;

long long ProjectStore::ensureProject(long long ws_id, std::string_view abs_path,
                                      std::string_view display_name, std::string* err) {
    long long use_ws = ws_id > 0 ? ws_id : agent::storage::model::schema::kDefaultWorkspaceId;
    return model_.ensure(use_ws, abs_path, display_name, err);
}

bool ProjectStore::renameProject(long long pid, std::string_view name, std::string* err) {
    return model_.rename(pid, name, err);
}

bool ProjectStore::moveProject(long long pid, long long ws_id, std::string* err) {
    // ① 旧工作区（registry 里的 workspace_id）
    long long old_ws = 0;
    ProjectRow row;
    if (model_.get(pid, &row, err) && row.workspace_id > 0) old_ws = row.workspace_id;
    // ② 项目库目录跟着工作区走：不搬 ⇒ DbManager 按新 workspace_id 找库 ⇒ 会话读不到。
    if (old_ws > 0 && old_ws != ws_id) {
        if (!relocateDbDir_(pid, old_ws, ws_id, err)) return false;
    }
    // ③ 改 registry + 重新绑定 pid→ws 路由
    return model_.moveTo(pid, ws_id, err);
}

// 把项目库目录从旧工作区搬到新工作区：<root>/<from_ws>/<pid>/ → <root>/<to_ws>/<pid>/
// 🔴 必须搬：DbManager 按 registry 的 workspace_id 定位项目库 ⇒ 不搬 = 搬完后读不到会话。 项目的**工作目录**(path)不动 —— 搬家是「归类」，不是换目录。
// 还没建过库 ⇒ 无需搬 先关连接：Windows 上开着移不动
bool ProjectStore::relocateDbDir_(long long pid, long long from_ws, long long to_ws,
                                   std::string* err) {
    auto& dbm = agent::storage::db::DbManager::instance();
    const std::string root = dbm.root();
    const std::string old_dir = paths::projectDir(root, from_ws, pid);
    const std::string new_dir = paths::projectDir(root, to_ws, pid);
    std::error_code ec;
    if (!std::filesystem::exists(old_dir, ec)) return true;
    std::filesystem::create_directories(std::filesystem::path(new_dir).parent_path(), ec);
    dbm.forget(paths::projectDb(root, from_ws, pid));
    std::filesystem::rename(old_dir, new_dir, ec);
    if (ec) {
        if (err) *err = "move_project: 项目库目录搬迁失败: " + ec.message();
        return false;
    }
    dbm.bindProjectWs(pid, to_ws);
    return true;
}

bool ProjectStore::deleteProject(long long pid, std::string* err) {
    return model_.remove(pid, err);
}

bool ProjectStore::markMissing(long long pid, bool missing, std::string* err) {
    return model_.markMissing(pid, missing, err);
}

bool ProjectStore::touchSession(long long pid, std::string* err) {
    return model_.touchSession(pid, err);
}

bool ProjectStore::get(long long pid, model::entity::ProjectRow* out, std::string* err) {
    return model_.get(pid, out, err);
}

std::vector<model::entity::ProjectRow> ProjectStore::listByWorkspace(long long ws_id) {
    return model_.listByWorkspace(ws_id);
}

bool ProjectStore::stats(long long pid, agent::storage::model::ProjectStats* out, std::string* err) {
    return model_.stats(pid, out, err);
}

}  // namespace agent::storage::product
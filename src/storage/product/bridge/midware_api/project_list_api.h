// product/bridge/midware_api/project_list_api.h —— midware 侧项目/工作区/元数据 API
// midware 侧项目/工作区/元数据 API(替代旧 RegistryDb / ProjectDb)。
#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "storage/model/entity/workspace.h"

namespace agent::storage::product::bridge {

struct WorkspaceInfo {
    long long   workspace_id = 0;
    std::string name;
    int         sort_order = 0;
    long long   created_at = 0;
    long long   last_open_at = 0;
};

struct ProjectInfo {
    long long   project_id = 0;
    long long   workspace_id = 0;
    std::string path;
    std::string display_name;
    std::string root_dir;
    int         session_count = 0;
    long long   created_at = 0;
    long long   last_open_at = 0;
    long long   last_session_at = 0;
    bool        missing = false;
};

// MetaStore k/v 行(registry.db.meta 表)— 直接暴露 pair,业务方按 key 查
using MetaKv = std::pair<std::string, std::string>;

class ProjectListApi {
public:
    static ProjectListApi& instance();

    std::vector<WorkspaceInfo> listAllWorkspaces(std::string* err);
    std::vector<ProjectInfo>   listProjectsInWorkspace(long long ws_id, std::string* err);
    bool getProject(long long pid, ProjectInfo* out, std::string* err);
    long long ensureProject(long long ws_id, const std::string& abs_path,
                            const std::string& display_name, std::string* err);

    // ---- Worker-6 新增:工作区/元数据 CRUD(Webview/TUI 设置页)----
    // 取单个工作区行;失败 *err 非空,out 不修改
    bool getWorkspace(long long id, agent::storage::model::entity::WorkspaceRow* out,
                      std::string* err);
    // 重排工作区显示顺序
    bool setWorkspaceSortOrder(long long id, int order, std::string* err);
    // 刷新 last_open_at(用户打开工作区触发)
    bool touchWorkspaceOpen(long long id, std::string* err);

    // 取单个 meta 项;不存在返回 false 且 *out 不变
    bool getMeta(std::string_view key, std::string* out, std::string* err);
    // 写 meta(insert-or-replace)
    bool setMeta(std::string_view key, std::string_view value, std::string* err);
    // 全表加载(导出/审计用)
    std::vector<MetaKv> listAllMeta();
};

}  // namespace agent::storage::product::bridge
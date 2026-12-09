// midware/_util/midware_storage_core.cpp —— midware 存储适配层:单例生命周期 + 库路径
// 承载 Store 单例、开库/关库/降级告警,以及 project/inbox 库路径解析与 paths 镜像。
#include "midware/_util/midware_storage_impl.h"

namespace midware {

// ---- 单例 ----
Store& Store::instance() { static Store s; return s; }

// ---- 生命周期 ----
bool Store::open(const std::string& root, std::string* err) {
    root_ = root;
    bool ok = agent::storage::Storage::instance().open(root, err);
    // 只在开库失败/降级时落盘：成功路径不刷日志。
    if (!ok || !agent::storage::Storage::instance().initWarn().empty())
        memoc::util::logWarn("[store] open root=" + root + " ok=" + (ok ? "1" : "0") +
                             " err=" + (err ? *err : std::string()) +
                             " warn=" + agent::storage::Storage::instance().initWarn() +
                             " state=" + agent::storage::Storage::instance().debugState());
    return ok;
}

// 幂等开库：库未开时按默认存储根打开。
// 适配层必须自己兜住"库还没开"——上层直接解引用 Storage 的 store 指针
// 在未开库时就是空指针(0xC0000005)，不能让调用方承担这个风险。
bool Store::ensureOpen(std::string* err) {
    if (agent::storage::Storage::instance().ok()) return true;
    return agent::storage::Storage::instance().open(
        agent::storage::product::paths::storageRoot(), err);
}

void Store::close() { agent::storage::Storage::instance().close(); }
bool Store::ok() const { return agent::storage::Storage::instance().ok(); }
const std::string& Store::initWarn() const {
    return agent::storage::Storage::instance().initWarn();
}

// ---- 路径 ----
std::string Store::projectDbPath(long long pid) {
    // 与 DbManager::project(pid) 用**同一套** ws 解析（pid→ws 路由表，来源 = registry 的 workspace_id）。
    // 🔴 旧实现自己查 registry，而 DbManager 按路由表（未绑定 ⇒ ws=1）⇒ 两处算出不同的库。
    const long long wsId = agent::storage::Storage::instance().db().resolveProjectWs(pid);
    return agent::storage::product::paths::projectDb(root_, wsId, pid);
}
std::string Store::inboxDbPath() {
    // 未指定项目库 = 当前活跃工作区的 <root>/<ws>/0/project.db（与 DbManager::project(0) 同一库）。
    // ⚠ 旧实现是 projectDb(root, kDefaultWorkspaceId, kDefaultWorkspaceId) —— 那是
    //   「workspace id 当 project id 用」，算出 <root>/1/1/project.db，与 project(0) 的 0 目录分裂。
    long long ws = activeWorkspace();
    if (ws <= 0) ws = schema::kDefaultWorkspaceId;
    return agent::storage::product::paths::projectDb(root_, ws, 0);
}
void Store::setActiveWorkspace(long long ws_id) {
    agent::storage::Storage::instance().db().setActiveWorkspace(ws_id);
}
long long Store::activeWorkspace() {
    return agent::storage::Storage::instance().db().activeWorkspace();
}

// ---- 工具函数 ----
long long nowMs() {
    return (long long)std::time(nullptr) * 1000LL;
}

namespace paths {
std::string storageRoot() { return agent::storage::product::paths::storageRoot(); }
std::string registryDb(const std::string& root) {
    return agent::storage::product::paths::registryDb(root);
}
// 原 storage_old::paths 镜像:tui 端直接调
std::string exeDir() { return agent::storage::product::paths::exeDir(); }
std::string logsRoot() { return agent::storage::product::paths::logsRoot(); }
std::string logDirForProject(const std::string& log_root, const std::string& project_path,
                             const std::string& conversation_id) {
    return agent::storage::product::paths::logDirForProject(log_root, project_path,
                                                            conversation_id);
}
}  // namespace paths

}  // namespace midware

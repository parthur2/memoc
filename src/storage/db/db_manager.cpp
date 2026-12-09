// storage/db/db_manager.cpp —— DbManager 多例主入口实现
// 进程级 init/shutdown + 通道路由 + LRU 缓存。dbs_/lru_ 由 cache_mu_ 保护。
#include "storage/db/db_manager.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <stdexcept>

#include "storage/db/batch/batch_writer.h"
#include "storage/db/infra/exec.h"
#include "storage/db/infra/infra.h"

namespace agent::storage::db {

namespace {
// project.db 建表钩子(model 层注册);未注册时 project 库不自动建表。
DbManager::ProjectSchemaHook g_project_schema_hook = nullptr;
}  // namespace

void DbManager::setProjectSchemaHook(ProjectSchemaHook hook) {
    g_project_schema_hook = hook;
}

DbManager& DbManager::instance() {
    static DbManager mgr;
    return mgr;
}

// 调用方必须已 lock cache_mu_。内部不重新 lock,避免重入 deadlock。
Db* DbManager::createDb_(const std::string& path, bool is_project_db, long long pid,
                          std::string* err) {
    // 建库前先确保父目录存在(registry / project / inbox 三种库都需要)
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    auto db = std::make_unique<Db>();
    if (!db->open(path, is_project_db, cfg_, err)) {
        return nullptr;
    }
    if (is_project_db && g_project_schema_hook) {
        std::string e2;
        if (!g_project_schema_hook(*db, pid, &e2)) {
            if (err) *err = "project schema: " + e2;
            return nullptr;
        }
    }
    auto* ptr = db.get();
    dbs_[path] = std::move(db);
    lru_.push_front(path);
    return ptr;
}

bool DbManager::init(const DbConfig& cfg, const std::string& root, std::string* err) {
    std::lock_guard<std::mutex> g(cache_mu_);
    if (!root.empty()) root_ = root;
    cfg_ = cfg;
    if (!routing_) routing_ = std::make_unique<PidWsMap>();
    // 建 registry 通道
    std::string registry_path = root_ + "/registry.db";
    if (!dbs_.count(registry_path)) {
        if (!createDb_(registry_path, /*is_project_db=*/false, /*pid=*/-1, err)) return false;
    }
    return true;
}

void DbManager::shutdown() {
    // 关闭动作（Db::close 会取 wmtx_ + 做 WAL checkpoint）**必须在临界区外**做：
    // 持着 cache_mu_ 去等别的库的写锁 ⇒ 整个 DbManager 被卡住（表现＝「数据库锁死」）。
    std::vector<std::unique_ptr<Db>> victims;
    {
        std::lock_guard<std::mutex> g(cache_mu_);
        for (auto& kv : dbs_) victims.push_back(std::move(kv.second));
        dbs_.clear();
        lru_.clear();
        routing_.reset();
    }
    for (auto& db : victims) db->close();
    for (auto& db : retired_) db->close();
    retired_.clear();
}

void DbManager::forget(const std::string& path) {
    Db* victim = nullptr;
    {
        std::lock_guard<std::mutex> g(cache_mu_);
        auto it = dbs_.find(path);
        if (it != dbs_.end()) {
            auto owned = std::move(it->second);
            dbs_.erase(it);
            retired_.push_back(std::move(owned));
            victim = retired_.back().get();
        }
        lru_.remove(path);
    }
    if (victim) victim->close();
}

Db& DbManager::registry() {
    std::lock_guard<std::mutex> g(cache_mu_);
    std::string key = root_ + "/registry.db";
    auto it = dbs_.find(key);
    if (it != dbs_.end()) {
        lru_.remove(key);
        lru_.push_front(key);
        return *it->second;
    }
    std::string e;
    auto* p = createDb_(key, false, /*pid=*/-1, &e);
    if (!p) throw std::runtime_error("DbManager::registry: " + e);
    return *p;
}

// LRU 淘汰：把最久未用的库移出缓存（**不析构**），返回被淘汰者的裸指针。
// 调用方必须已 lock cache_mu_；close() 由调用方在释放锁之后做。
Db* DbManager::evictLocked_() {
    if ((int)dbs_.size() < cfg_.project_cache_max) return nullptr;
    auto last = lru_.back();
    lru_.pop_back();
    auto vit = dbs_.find(last);
    if (vit == dbs_.end()) return nullptr;
    auto owned = std::move(vit->second);
    dbs_.erase(vit);
    retired_.push_back(std::move(owned));
    return retired_.back().get();
}

Db& DbManager::project(long long pid) {
    std::unique_lock<std::mutex> g(cache_mu_);
    // pid=0 = **未指定项目** ⇒ 落「当前活跃工作区」的未指定项目库 <root>/<activeWs>/0/project.db。
    // 🔴 不能用 routing_->resolve(0)：pid→ws 映射表里没有 0 ⇒ 恒回落 ws=1 ⇒ 切工作区后
    //    读写的是**另一个**工作区的库（会话看似丢了）。活跃工作区才是 pid=0 的真源。
    if (pid == 0) {
        long long ws = active_ws_ > 0 ? active_ws_ : 1;
        return inboxLocked_(ws);
    }
    long long ws_id = resolveProjectWs(pid);
    std::string key = root_ + "/" + std::to_string(ws_id) + "/" + std::to_string(pid) + "/project.db";
    auto it = dbs_.find(key);
    if (it != dbs_.end()) {
        lru_.remove(key);
        lru_.push_front(key);
        return *it->second;
    }
    Db* victim = evictLocked_();
    std::string e;
    Db* p = createDb_(key, true, /*pid=*/pid, &e);
    g.unlock();
    // close 在临界区外：Db::close() 取 wmtx_ + WAL checkpoint，不能占着 cache_mu_ 等。
    if (victim) victim->close();
    if (!p) throw std::runtime_error("DbManager::project(" + std::to_string(pid) + "): " + e);
    return *p;
}

Db& DbManager::inbox(long long wsId) {
    std::lock_guard<std::mutex> g(cache_mu_);
    return inboxLocked_(wsId);
}

// 未指定项目库：<root>/<wsId>/0/project.db（pid 即目录名，规则唯一）。
// ⚠ 历史上这里叫「default 库」= <root>/<wsId>/default/project.db，与 project(0) 算出的 <root>/<wsId>/0/project.db **不是同一个库** ⇒ 同一批会话在两处各写一份（数据分裂）。
//   现统一到 pid 目录：未指定项目只有一个库。
Db& DbManager::inboxLocked_(long long wsId) {
    std::string key = root_ + "/" + std::to_string(wsId) + "/0/project.db";
    auto it = dbs_.find(key);
    if (it != dbs_.end()) {
        lru_.remove(key);
        lru_.push_front(key);
        return *it->second;
    }
    std::string e;
    auto* p = createDb_(key, true, /*pid=*/0, &e);
    if (!p) throw std::runtime_error("DbManager::inbox(" + std::to_string(wsId) + "): " + e);
    return *p;
}

Db& DbManager::byPath(const std::string& path, bool is_project_db) {
    std::lock_guard<std::mutex> g(cache_mu_);
    auto it = dbs_.find(path);
    if (it != dbs_.end()) {
        lru_.remove(path);
        lru_.push_front(path);
        return *it->second;
    }
    std::string e;
    auto* p = createDb_(path, is_project_db, /*pid=*/-1, &e);
    if (!p) throw std::runtime_error("DbManager::byPath(" + path + "): " + e);
    return *p;
}

void DbManager::bindProjectWs(long long pid, long long ws_id) {
    // routing_ 写:放 cache_mu_ 内防与 project()/inbox() 内部 resolve 并发;
    // PidWsMap 自身非线程安全。
    std::lock_guard<std::mutex> g(cache_mu_);
    if (routing_) routing_->bind(pid, ws_id);
}

long long DbManager::resolveProjectWs(long long pid) const {
    // pid=0 = 未指定项目：它按**活跃工作区**分库，不走 pid→ws 路由表（路由表里没有 0）。
    if (pid == 0) return active_ws_ > 0 ? active_ws_ : 1;
    const long long ws = routing_ ? routing_->resolve(pid) : 0;
    return ws > 0 ? ws : 1;
}

void DbManager::setActiveWorkspace(long long ws_id) {
    std::lock_guard<std::mutex> g(cache_mu_);
    active_ws_ = ws_id;
}

DbConfig DbManager::config() const {
    std::lock_guard<std::mutex> g(cache_mu_);
    return cfg_;
}

bool DbManager::updateConfig(const DbConfig& cfg) {
    std::lock_guard<std::mutex> g(cache_mu_);
    cfg_ = cfg;
    for (auto& kv : dbs_) {
        // 简化：仅缓存新配置，不下发到每个 Db（Db 暂不暴露 applyConfig）
    }
    return true;
}

}  // namespace agent::storage::db

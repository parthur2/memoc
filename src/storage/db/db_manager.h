// storage/db/db_manager.h —— DbManager 多例主入口（db 层唯一构造 Db 的入口）
// 进程启动后 init(root) 建所有 Db 长连接；shutdown() flush + 关连接。Db 实例常驻内存。
#pragma once

#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "storage/db/db.h"
#include "storage/db/routing/pid_ws_map.h"

namespace agent::storage::db {

// 进程级 Db 实例管理：每个 Db 实例 = 一个数据库长连接（registry/project/inbox）。
// 线程安全：dbs_/lru_ 由 cache_mu_ 保护。createDb_ 假定调用方已 lock,不重入（避免 deadlock）。
class DbManager final {
public:
    static DbManager& instance();

    // 启动：建 registry 通道 + 预热。root = 存储根。失败填 err 并返回 false（通道仍注册）。
    bool init(const DbConfig& cfg, const std::string& root, std::string* err);
    // 关闭：flush 全部批量队列 → checkpoint → 关连接。调用后此前持有的 Db& 全部失效。
    void shutdown();
    // 关闭并从缓存移除指定库（项目目录删除/移入 .trash 前必须先调）。
    void forget(const std::string& path);

    // ====== 通道路由 ======
    Db& registry();                                  // 全局库 <root>/registry.db
    // 项目库 <root>/<wsId>/<id>/project.db；id=0 = **未指定项目** ⇒ 落 <root>/<activeWs>/0/project.db。
    Db& project(long long project_id);
    Db& inbox(long long wsId);                       // 未指定项目库 <root>/<wsId>/0/project.db（≡ project(0)）
    Db& byPath(const std::string& path, bool is_project_db);  // 按路径（agent_cli 启动期用）

    // pid → wsId 路由
    void bindProjectWs(long long pid, long long ws_id);
    // 解析项目所在工作区：路由表命中用它；未登记则回落默认工作区 1。
    long long resolveProjectWs(long long pid) const;
    // 存储根目录（<root>）。
    const std::string& root() const { return root_; }
    // 活跃工作区（inbox(0) 语义）
    void setActiveWorkspace(long long ws_id);
    long long activeWorkspace() const { return active_ws_; }

    // project.db 建表钩子:DDL 真源在 model/schema/project_schema.h,db 层不依赖它,
    // 由 model 层注册(model 层 init 时注入)。建 project 库时自动执行一次。
    // pid = 该库归属的项目 id（0 = 未指定项目）；byPath 打开时 pid 未知 ⇒ 传 -1。
    using ProjectSchemaHook = bool (*)(db::Db& db, long long pid, std::string* err);
    void setProjectSchemaHook(ProjectSchemaHook hook);

    // 配置
    DbConfig config() const;
    bool updateConfig(const DbConfig& cfg);

private:
    DbManager() = default;
    ~DbManager() = default;

    // 调用方必须已 lock cache_mu_。内部不重新 lock,避免重入 deadlock。
    // pid = 该库归属的项目 id（0 = 未指定项目）；-1 = 未知（registry 库 / byPath）。
    Db* createDb_(const std::string& path, bool is_project_db, long long pid, std::string* err);
    // 未指定项目库通道：<root>/<wsId>/0/project.db。调用方必须已 lock cache_mu_。
    Db& inboxLocked_(long long wsId);
    // LRU 淘汰：把最久未用的库**移出缓存**（对象不析构），返回被淘汰者的裸指针。
    // 🔴 只在临界区内做「移出」；close() 必须由调用方在**释放 cache_mu_ 之后**做
    //    （Db::close() 会取 Db::wmtx_ 并做 WAL checkpoint ⇒ 持 cache_mu_ 调它会把
    //    整个 DbManager 卡在别的库的写事务后面 —— 表现就是「数据库锁死」）。
    Db* evictLocked_();

    mutable std::mutex cache_mu_;
    std::unordered_map<std::string, std::unique_ptr<Db>> dbs_;
    std::list<std::string> lru_;  // LRU 缓存顺序（最近用在前）
    // 被淘汰的 Db：**不立刻析构**（外部线程可能还持有它的 Db& ⇒ 析构就是悬垂引用），
    // 只在这里留到 shutdown() 才释放。close() 已做过 ⇒ 连接不占文件句柄。
    std::vector<std::unique_ptr<Db>> retired_;
    DbConfig cfg_;
    std::unique_ptr<PidWsMap> routing_;
    long long active_ws_ = 0;
    std::string root_;
};

}  // namespace agent::storage::db
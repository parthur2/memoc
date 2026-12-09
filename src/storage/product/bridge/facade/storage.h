// product/facade/storage.h —— product 层唯一入口（Storage 单例 facade）
// 持有 13 个 Store（5 个 registry + 8 个 per-project）；Store ctor private + friend Storage。
// 业务代码一律走 Storage::instance().xxxStore 或 Storage::instance().xxxStore(pid)。
#pragma once

#include <memory>
#include <string>

#include "storage/db/db_manager.h"
#include "storage/model/manager/model_manager.h"
#include "storage/product/register/agent/agent_store.h"
#include "storage/product/register/config/config_store.h"
#include "storage/product/register/meta/meta_store.h"
#include "storage/product/register/toast_log/toast_log_store.h"
#include "storage/product/project/message/message_store.h"
#include "storage/product/project/message_queue/message_queue_store.h"
#include "storage/product/project/op_log/op_log_store.h"
#include "storage/product/project/project/project_store.h"
#include "storage/product/register/project/project_store.h"
#include "storage/product/register/provider/provider_store.h"
#include "storage/product/project/round/round_store.h"
#include "storage/product/project/session/session_store.h"
#include "storage/product/project/subagent/subagent_store.h"
#include "storage/product/project/tool_call/tool_call_store.h"
#include "storage/product/register/workspace/workspace_store.h"

namespace agent::storage {

class Storage {
public:
    static Storage& instance();

    bool open(const std::string& root, std::string* err);
    void close();
    bool ok() const;
    const std::string& root() const { return root_; }
    // 降级告警：建表/种子部分失败但库仍可用时非空（空 = 无降级）。
    const std::string& initWarn() const { return init_warn_; }
    // 诊断快照：ok 标志 + 各 store 指针（排查空指针/悬垂用）。
    std::string debugState() const;

    // 下一层入口
    db::DbManager& db() { return db::DbManager::instance(); }
    model::ModelManager& models() { return model::ModelManager::instance(); }

    // ====== registry 库 store（per-DbManager） ======
    product::WorkspaceStore& workspaces() { return *ws_store_; }
    product::ProjectStore& projects() { return *proj_store_; }
    product::ProviderStore& providers() { return *prov_store_; }
    product::ConfigStore& configs() { return *cfg_store_; }
    product::MetaStore& metas() { return *meta_store_; }
    product::AgentStore& agents() { return *agent_store_; }
    /// 提示/事件日志（registry.db.toast_log）：前端 toast 与渲染进程事件都落这里。
    /// 写入后自动裁剪到容量上限（base_config 的 ui.toast_log.max_rows，默认 1 万条）。
    product::ToastLogStore& toastLogs() { return *toast_store_; }

    /// 刷新「Agent 名 → agent_id」进程内快照（读 registry.db.agentlist）。
    /// 🔴 必须在**建库锁外**调用：project 库的建表钩子在 DbManager 的建库锁内跑，
    ///    钩子里再查 registry.db 会自死锁（resource deadlock would occur）。
    void refreshAgentNameMap();

    // ====== project 库 store（per-pid，内部走 projectDb_(pid)） ======
    product::SessionStore& sessions(long long pid);
    product::MessageStore& messages(long long pid);
    product::RoundStore& rounds(long long pid);
    product::ToolCallStore& toolcalls(long long pid);
    product::OpLogStore& oplogs(long long pid);
    product::SubAgentStore& subagents(long long pid);
    product::ProjectTableStore& projectTable(long long pid);
    product::MessageQueueStore& messageQueues(long long pid);

private:
    Storage() = default;
    Storage(const Storage&) = delete;
    Storage& operator=(const Storage&) = delete;

    // 构造 13 个 Store（幂等：重复调用即重建）
    void buildStores_();
    void initRegistry_(db::DbManager& db_mgr);

    // registry 库 store 单例持有
    std::unique_ptr<product::WorkspaceStore> ws_store_;
    std::unique_ptr<product::ProjectStore> proj_store_;
    std::unique_ptr<product::ProviderStore> prov_store_;
    std::unique_ptr<product::ConfigStore> cfg_store_;
    std::unique_ptr<product::MetaStore> meta_store_;
    std::unique_ptr<product::AgentStore> agent_store_;
    std::unique_ptr<product::ToastLogStore> toast_store_;

    // project 库 store 单例持有（model 内部按 pid 拿 db，无需 per-pid 缓存）
    std::unique_ptr<product::SessionStore> sess_store_;
    std::unique_ptr<product::MessageStore> msg_store_;
    std::unique_ptr<product::RoundStore> round_store_;
    std::unique_ptr<product::ToolCallStore> tc_store_;
    std::unique_ptr<product::OpLogStore> oplog_store_;
    std::unique_ptr<product::SubAgentStore> sa_store_;
    std::unique_ptr<product::ProjectTableStore> ptable_store_;
    std::unique_ptr<product::MessageQueueStore> queue_store_;

    std::string root_;
    std::string init_warn_;
    bool ok_{false};
};

}  // namespace agent::storage
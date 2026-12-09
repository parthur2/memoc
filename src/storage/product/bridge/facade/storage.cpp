// product/facade/storage.cpp —— Storage 单例实现
#include "facade/storage.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <thread>

#include "storage/db/infra/exec.h"
#include "storage/model/schema/registry_schema.h"
#include "storage/model/schema/registry_seed_compress.h"
#include "storage/product/register/paths/paths.h"

namespace agent::storage {

Storage& Storage::instance() {
    static Storage s;
    return s;
}

namespace {
// 老库迁移：models 表主键列 id → mid（2026-10-24，模型标识统一为自增 mid）。
// 🔴 必须**先于** DDL 跑：DDL 里「只保留一个 is_default」的语句已按 mid 写， 老库此刻列还叫 id ⇒ 那句报 "no such column: mid" ⇒ execMulti 遇错即停 ⇒ 后面所有建表/种子都被跳过 ⇒ registry 半残。
// 幂等：只有「有 id 且没有 mid」时才改名（新库直接由 DDL 建出 mid）。
bool migrateModelsMid(db::Db& reg, std::string* err) {
    std::string e;
    const auto cols = reg.getColumn("name", "PRAGMA table_info(models)", {}, &e);
    if (!e.empty()) {
        if (err) *err = e;
        return false;
    }
    const bool hasId = std::find(cols.begin(), cols.end(), std::string("id")) != cols.end();
    const bool hasMid = std::find(cols.begin(), cols.end(), std::string("mid")) != cols.end();
    if (!hasId || hasMid) return true;
    return reg.execMulti("ALTER TABLE models RENAME COLUMN id TO mid;", err);
}

// 建表 + 种子（registry）。多进程并发开库时会撞写锁（SQLITE_BUSY），
// 最多重试 2 次；仍失败则由调用方降级处理，不在此处致命退出。
bool execRegistryDdl(db::Db& reg, std::string* err) {
    std::string combined = std::string(model::schema::kRegistryDdl) + model::schema::kRegistrySeed +
                           model::schema::kRegistrySeedWeb + model::schema::kRegistrySeedResult +
                           model::schema::kRegistrySeedRound + model::schema::kRegistrySeedCompress;
    for (int attempt = 0; attempt < 3; ++attempt) {
        std::string e;
        if (reg.execMulti(combined.c_str(), &e)) return true;
        if (err) *err = e;
        if (attempt < 2) std::this_thread::sleep_for(std::chrono::milliseconds(120 * (attempt + 1)));
    }
    return false;
}
}  // namespace

// 把 registry.db.agentlist 的「名字 → id」备成进程内快照（供 project 库的建表钩子用）。
// 🔴 必须在**建库锁外**调用：钩子在 DbManager 的建库锁内跑，钩子里再查 registry 会自死锁。
void Storage::refreshAgentNameMap() {
    std::map<std::string, long long> names;
    auto rows = db().registry().query("SELECT agent_id, agent_name FROM agentlist");
    for (const auto& r : rows) {
        names[r.get("agent_name")] = std::atoll(r.get("agent_id").c_str());
    }
    model::entity::setAgentNameMap(names);
}

bool Storage::open(const std::string& root, std::string* err) {
    init_warn_.clear();
    // 空 root = 默认存储根(<exeDir>/.memoc/workspace)。不解析的话 DbManager 拿到空 root_,
    // registry 通道会落到 "/registry.db"(盘根),project 库落到 "/<pid>/project.db" —— 错位且跨盘。
    root_ = root.empty() ? product::paths::storageRoot() : root;
    // 1. 路径迁移（M1：root 搬家）
    product::paths::migrateRootRename();

    // 2. 初始化 DbManager 单例（建 registry 通道）
    auto& db_mgr = db::DbManager::instance();
    db::DbConfig cfg;
    bool db_ready = db_mgr.init(cfg, root_, err);

    // 3. ModelManager + 12 个 Store 一律要建：store 指针留空时上层一访问就是
    //    空指针解引用(0xC0000005)。库没开好也只是读侧拿空集/报错，不会崩。
    model::ModelManager::instance().init(db_mgr);
    buildStores_();

    if (!db_ready) {
        init_warn_ = "db init: " + (err ? *err : std::string("unknown"));
        ok_ = false;
        return false;
    }

    // 4. 建表 + 种子 + 裁剪（registry）；部分失败只降级不致命。
    initRegistry_(db_mgr);

    ok_ = true;
    return true;
}

// registry 库建表 + 种子 + agent 名映射刷新 + 提示日志容量裁剪（失败只降级不致命）。
// 参数：db_mgr = 已初始化的 DbManager。
void Storage::initRegistry_(db::DbManager& db_mgr) {
    try {
        std::string e;
        // 4.1 老库迁移（models 主键列 id → mid）必须先跑，失败就别跑 DDL
        //     （DDL 里的语句已按 mid 写，老库没改名必然报 no such column）。
        if (!migrateModelsMid(db_mgr.registry(), &e)) {
            init_warn_ = "registry migrate(models.mid): " + e;
        } else if (!execRegistryDdl(db_mgr.registry(), &e)) {
            init_warn_ = "registry init: " + e;
        }
        // 🔴 agentlist 的数据来自「扫 <exeDir>/.memoc/agent/*.yaml」⇒ 需要 agent 层解析 yaml，
        // 而 storage 层**不允许**依赖 agent 层（分层单向）⇒ 同步放在 midware 层
        // （midware/config/agent_config.cpp 的 loadAgentDefAndLogs）。
        // 这里先把 agentlist 的「名字 → id」映射备成进程内快照（锁外）——
        // project 库的建表钩子在**建库锁内**跑，钩子里查 registry.db 会自死锁。
        refreshAgentNameMap();
        // 提示日志容量：开库时裁一次（老库可能已超上限；写入路径也会裁）。
        std::string te;
        toast_store_->trimToLimit(&te);
    } catch (const std::exception& ex) {
        init_warn_ = std::string("registry init: ") + ex.what();
    }
}

// 构造各 Store（13 个，按数据库分类一次性拿）
// Store ctor 是 private + friend Storage，make_unique 不能调，用裸 new
// 走新分发 API:register_models()/project_models(),语义清晰分组
void Storage::buildStores_() {
    auto& mm = model::ModelManager::instance();
    auto& reg  = mm.register_models();
    auto& proj = mm.project_models();
    ws_store_.reset(new product::WorkspaceStore(reg.workspaces()));
    proj_store_.reset(new product::ProjectStore(reg.projects()));
    prov_store_.reset(new product::ProviderStore(reg.providers()));
    cfg_store_.reset(new product::ConfigStore(reg.configs()));
    meta_store_.reset(new product::MetaStore(reg.metas()));
    agent_store_.reset(new product::AgentStore(reg.agents()));
    toast_store_.reset(new product::ToastLogStore(reg.toastLogs(), *cfg_store_));
    sess_store_.reset(new product::SessionStore(proj.sessions(), proj));
    msg_store_.reset(new product::MessageStore(proj.messages()));
    round_store_.reset(new product::RoundStore(proj.rounds()));
    tc_store_.reset(new product::ToolCallStore(proj.toolcalls()));
    oplog_store_.reset(new product::OpLogStore(proj.oplogs()));
    sa_store_.reset(new product::SubAgentStore(proj.subagents()));
    ptable_store_.reset(new product::ProjectTableStore(proj.project_table()));
    queue_store_.reset(new product::MessageQueueStore(proj.message_queues()));
}

void Storage::close() {
    queue_store_.reset();
    ptable_store_.reset();
    sa_store_.reset();
    oplog_store_.reset();
    tc_store_.reset();
    round_store_.reset();
    msg_store_.reset();
    sess_store_.reset();
    meta_store_.reset();
    // 🔴 toast_store_ 持有 ConfigStore& ⇒ 必须排在 cfg_store_ 之前析构（否则悬垂引用）。
    toast_store_.reset();
    cfg_store_.reset();
    prov_store_.reset();
    proj_store_.reset();
    ws_store_.reset();
    model::ModelManager::instance().shutdown();
    db::DbManager::instance().shutdown();
    ok_ = false;
}

bool Storage::ok() const { return ok_; }

std::string Storage::debugState() const {
    auto p = [](const void* q) {
        char b[32];
        std::snprintf(b, sizeof(b), "%p", q);
        return std::string(b);
    };
    return "ok=" + std::string(ok_ ? "1" : "0") +
           " ws=" + p(ws_store_.get()) + " proj=" + p(proj_store_.get()) +
           " prov=" + p(prov_store_.get()) + " cfg=" + p(cfg_store_.get()) +
           " meta=" + p(meta_store_.get()) + " sess=" + p(sess_store_.get()) +
           " msg=" + p(msg_store_.get()) + " round=" + p(round_store_.get()) +
           " tc=" + p(tc_store_.get()) + " oplog=" + p(oplog_store_.get()) +
           " sa=" + p(sa_store_.get()) + " ptable=" + p(ptable_store_.get()) +
           " queue=" + p(queue_store_.get());
}

product::SessionStore&  Storage::sessions(long long pid)   { (void)pid; return *sess_store_; }
product::MessageStore&  Storage::messages(long long pid)   { (void)pid; return *msg_store_; }
product::RoundStore&    Storage::rounds(long long pid)     { (void)pid; return *round_store_; }
product::ToolCallStore& Storage::toolcalls(long long pid)  { (void)pid; return *tc_store_; }
product::OpLogStore&    Storage::oplogs(long long pid)     { (void)pid; return *oplog_store_; }
product::SubAgentStore& Storage::subagents(long long pid)  { (void)pid; return *sa_store_; }
product::ProjectTableStore& Storage::projectTable(long long pid) { (void)pid; return *ptable_store_; }
product::MessageQueueStore& Storage::messageQueues(long long pid) { (void)pid; return *queue_store_; }

}  // namespace agent::storage
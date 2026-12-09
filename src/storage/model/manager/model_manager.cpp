// model/manager/model_manager.cpp —— ModelManager 实现
// 拆为 RegisterModels + ProjectModels 两个 sub-manager,本类只持有它们 + 转发旧 API。
// 迁移三步：补列(老库加新列) → 删列(老库去掉历史遗留列) → 补索引。
#include "storage/model/manager/model_manager.h"

#include "storage/db/infra/infra.h"
#include "storage/model/entity/agent.h"
#include "utils/support/json_mini.h"
#include "storage/model/schema/project_schema.h"

#include <cstdlib>

namespace agent::storage::model {

namespace {

// 老库补列:DDL 是 CREATE TABLE IF NOT EXISTS,已存在的表不会自动长出新列。
// 逐条查 PRAGMA table_info,缺哪列补哪列(幂等,重复跑无副作用)。
bool applyColumnAdditions(db::Db& db, std::string* err) {
    for (const auto& add : model::schema::kProjectColumnAdditions) {
        std::string e;
        const auto cols = db.getColumn("name", std::string("PRAGMA table_info(") +
                                                    add.table + ")");
        if (!e.empty()) {
            if (err) *err = e;
            return false;
        }
        bool exists = false;
        for (const auto& c : cols) {
            if (c == add.column) { exists = true; break; }
        }
        if (exists) continue;
        const std::string sql = std::string("ALTER TABLE ") + add.table +
                                 " ADD COLUMN " + add.column + " " + add.decl;
        if (!db.execMulti(sql.c_str(), err)) return false;
    }
    return true;
}

// 老库删列：prompt_ctx = 历史遗留的上下文列，源码已无任何读写 ⇒ 彻底删除。
// 🔴 失败**不致命**：DROP COLUMN 需要 SQLite ≥ 3.35，老 SQLite 会失败； 失败就跳过（列留着也不影响任何读写）⇒ 不能让它打断整个 project.db 建表流程
//    （库打不开 ⇒ 会话建不出来）。err 只占位不写错误，避免上层误判整体失败。
void applyColumnDrops(db::Db& db, std::string* err) {
    (void)err;
    for (const auto& drop : model::schema::kProjectColumnDrops) {
        std::string e;
        const auto cols = db.getColumn("name", std::string("PRAGMA table_info(") +
                                                    drop.table + ")", {}, &e);
        if (!e.empty()) continue;
        bool exists = false;
        for (const auto& c : cols) {
            if (c == drop.column) { exists = true; break; }
        }
        if (!exists) continue;
        const std::string sql = std::string("ALTER TABLE ") + drop.table +
                                 " DROP COLUMN " + drop.column;
        std::string de;
        db.execMulti(sql.c_str(), &de);
    }
}

// 老库改列名：把历史列名（id / convId / messageId）统一成新口径（conv_id / msg_id / round_id…）。
// 🔴 用 ALTER TABLE … RENAME COLUMN（SQLite ≥ 3.25）而不是「删列+加列」——后者会**丢数据**；
//    改名后 SQLite 自动同步索引定义与 DDL 文本；旧列不在就跳过，失败必须报错（否则留下半吊子库）。
bool applyColumnRenames(db::Db& db, std::string* err) {
    for (const auto& rn : model::schema::kProjectColumnRenames) {
        std::string e;
        const auto cols = db.getColumn("name", std::string("PRAGMA table_info(") +
                                                    rn.table + ")", {}, &e);
        if (!e.empty()) {
            if (err) *err = e;
            return false;
        }
        bool hasOld = false;
        bool hasNew = false;
        for (const auto& c : cols) {
            if (c == rn.from) hasOld = true;
            if (c == rn.to) hasNew = true;
        }
        // 已改过名（或新库直接就是新名）⇒ 无需处理
        if (!hasOld) continue;        if (hasNew) {
            if (err) *err = std::string("表 ") + rn.table + " 同时存在旧列 " + rn.from +
                            " 与新列 " + rn.to + "，无法自动改名";
            return false;
        }
        const std::string sql = std::string("ALTER TABLE ") + rn.table +
                                 " RENAME COLUMN " + rn.from + " TO " + rn.to;
        std::string de;
        if (!db.execMulti(sql.c_str(), &de)) {
            if (err) *err = std::string("列改名失败：") + sql + " ⇒ " + de;
            return false;
        }
    }
    return true;
}

// 补列**之后**建索引：索引语句里引用刚补的列 ⇒ 必须在补列之后跑。
// （放进 DDL 会让老库在 DDL 阶段就因「列还不存在」报错，并连带中断后面的建表/建索引
//   ⇒ 老库打不开 ⇒ 会话建不出来。幂等：IF NOT EXISTS，重复跑无副作用。）
bool applyIndexAdditions(db::Db& db, std::string* err) {
    for (const auto& add : model::schema::kProjectIndexAdditions) {
        if (!db.execMulti(add.sql, err)) return false;
    }
    return true;
}

// project.db 的项目元数据行：project_id（主键）+ schema_version（**库版本真源**）。
// 🔴 这张表此前**从无一行** ⇒ schema_version 无处可读 ⇒ 任何「库版本是否需要迁移」的判断都失效 （kProjectSchemaVersion 常量与 ProjectTableStore 5 个 API 都在，只是没人写这行）。
// path/display_name 留空：真值在 registry.db.projectlist，这两列暂无消费方。
bool ensureProjectMetaRow(db::Db& db, long long pid, std::string* err) {
    // byPath 打开的库：pid 未知 ⇒ 不写
    if (pid < 0) return true;
    const long long now = db::infra::nowMs();
    // 冲突时**升版本号**：schema_version 表达「该库的 DDL 版本」，
    // 补列逻辑（applyColumnAdditions）跑完后就是当前版本 ⇒ 老库重开即自动对齐。
    // ⚠ 不能用 INSERT OR IGNORE：老库已有的行会被原样留下，版本号永远停在旧值。
    //   path / display_name **不覆盖**（那是外部填的项目信息，本函数只管版本与时间）。
    const std::string sql =
        "INSERT INTO project(project_id, path, display_name, session_count, "
        "last_update_at, created_at, schema_version) VALUES(?,'','',0,?,?,?) "
        "ON CONFLICT(project_id) DO UPDATE SET schema_version=excluded.schema_version, "
        "last_update_at=excluded.last_update_at";
    const std::vector<db::Param> params = {
        db::Param::n(pid), db::Param::n(now), db::Param::n(now),
        db::Param::n(model::schema::kProjectSchemaVersion)};
    db.execute(sql, params, err);
    return err == nullptr || err->empty();
}

// 老会话 config 迁移：`"agent_name":"default"` ⇒ `"agent_id":N`（N = registry.db.agentlist 的 id）。
// 🔴 需求：config 里的 agent 归属改存**数字 id**（跨库引用 registry.db.agentlist）。
//    幂等：已有 agent_id 键的行直接跳过；查不到名字 ⇒ 落 0（**不编 id**）。
bool migrateSessionConfigAgentIdImpl(db::Db& db, std::string* err) {
    const std::map<std::string, long long>& names = entity::agentNameMap();
    db::QueryCond cond;
    cond.table = "conversationlist";
    cond.fields = "conv_id, config";
    auto rows = db.query(cond, err);
    if (!err->empty()) return false;
    for (const auto& r : rows) {
        const std::string cfg = r.get("config");
        if (cfg.empty()) continue;
        // 🔴 用 json_mini 解析/改/序列化（**不手工拼 JSON 字符串**）——
        //    手工拼容易切错位置（值/引号/逗号），历史上已经因此把 config 拼坏过。
        json_mini::Value v = json_mini::parse(cfg);
        if (!v.isObject()) continue;
        // 旧口径的名字（"agent_name":"default"）⇒ 名字值；新口径只有 agent_id（数字）。
        std::string agentName;
        const json_mini::Value* nm = v.get("agent_name");
        if (nm && nm->type == json_mini::Value::String) agentName = nm->str;
        long long agentId = 0;
        const json_mini::Value* idv = v.get("agent_id");
        if (idv && idv->type == json_mini::Value::Number) {
            agentId = static_cast<long long>(idv->num);
        }
        // 没有 agent 归属（既没名字也没 id）⇒ 不动。
        if (agentName.empty() && agentId <= 0) continue;
        // 名字 → id：查进程内快照（🔴 不能查 registry.db：此刻在建库锁内 ⇒ 自死锁）。
        if (!agentName.empty()) {
            const auto it = names.find(agentName);
            agentId = (it == names.end()) ? 0 : it->second;
        }
        // 无从解析出 id ⇒ 保留 0（不编 id）。
        if (agentId <= 0 && agentName.empty()) continue;
        // 去掉旧键，写成唯一的数字 id（同名重复键也一并清掉 ⇒ JSON 不会有两个 agent_id）。
        v.obj.erase("agent_name");
        v.obj.erase("agent_id");
        v.obj["agent_id"] = json_mini::Value::makeNumber(static_cast<double>(agentId));
        const std::string next = json_mini::dump(v);
        db::UpdateSpec spec;
        spec.table = "conversationlist";
        spec.sets.push_back({"config", {db::Param::t(next)}});
        spec.wheres.push_back({"conv_id", db::WhereItem::Op::Eq,
                               {db::Param::n(std::atoll(r.get("conv_id").c_str()))}});
        db.execute(spec, err);
        if (!err->empty()) return false;
    }
    return true;
}

// project.db 建表钩子:DDL 真源在本层(model/schema/project_schema.h)；db 层只调用,不依赖 DDL 内容。
// 🔴 顺序：**先改列名、再跑 DDL**（DDL 的 CREATE INDEX 引用新列名，老库此刻还是旧列名
//    ⇒ 索引语句会因「列不存在」报错并连带中断后面的建表 ⇒ 老库直接打不开）。
bool ensureProjectSchema(db::Db& db, long long pid, std::string* err) {
    if (!applyColumnRenames(db, err)) return false;
    if (!db.execMulti(model::schema::kProjectDdl, err)) return false;
    if (!applyColumnAdditions(db, err)) return false;
    applyColumnDrops(db, err);
    if (!applyIndexAdditions(db, err)) return false;
    if (!migrateSessionConfigAgentId(db, err)) return false;
    return ensureProjectMetaRow(db, pid, err);
}

// 进程启动即注册:保证任何入口(含先于 Storage::open 的路径)建 project 库都带表。
struct SchemaHookRegistrar {
    SchemaHookRegistrar() {
        db::DbManager::instance().setProjectSchemaHook(&ensureProjectSchema);
    }
} g_schema_hook_registrar;

}  // namespace

// 公开入口：老会话 config 的 agent 归属迁移（供闸门直接调用验证）。
bool migrateSessionConfigAgentId(db::Db& db, std::string* err) {
    return migrateSessionConfigAgentIdImpl(db, err);
}

ModelManager& ModelManager::instance() {
    static ModelManager m;
    return m;
}

// 启动即登记全部项目的 pid → ws 路由。
// 🔴 不登记 ⇒ DbManager::project(pid) 回落 ws=1 ⇒ 其它工作区的项目库定位错目录， 且与 SessionLifecycle::projDbPath（按 registry 的 workspace_id 解析）不是同一个库
//   ⇒ 同一会话被建两行。路由表必须与 registry 的 projectlist.workspace_id 一致。
void ModelManager::bindAllProjects_() {
    if (!dbm_) return;
    auto rows = dbm_->registry().query("SELECT project_id, workspace_id FROM projectlist");
    for (const auto& r : rows) {
        if (!r.has("project_id") || !r.has("workspace_id")) continue;
        const long long pid = std::atoll(r.get("project_id").c_str());
        const long long ws = std::atoll(r.get("workspace_id").c_str());
        if (pid > 0 && ws > 0) dbm_->bindProjectWs(pid, ws);
    }
}

// 启动即把活跃工作区对齐到 registry 里的第一个工作区（sort_order, workspace_id）。
// 🔴 不对齐 ⇒ active_ws_=0 ⇒ DbManager::project(0) 恒落 ws=1 的未指定项目库，
//   而 UI 显示的是 list_projects 回的「第一个工作区」⇒ 未指定项目的会话读写到别的库（看着像丢了）。
void ModelManager::alignActiveWorkspace_() {
    if (!dbm_) return;
    auto rows = dbm_->registry().query(
        "SELECT workspace_id FROM workspaces ORDER BY sort_order ASC, workspace_id ASC LIMIT 1");
    if (rows.empty() || !rows.front().has("workspace_id")) return;
    const long long ws = std::atoll(rows.front().get("workspace_id").c_str());
    if (ws > 0) dbm_->setActiveWorkspace(ws);
}

void ModelManager::init(db::DbManager& dbm) {
    dbm.setProjectSchemaHook(&ensureProjectSchema);
    if (dbm_) return;
    dbm_ = &dbm;
    reg_  = std::make_unique<RegisterModels>(*dbm_);
    proj_ = std::make_unique<ProjectModels>(*dbm_);
    bindAllProjects_();
    alignActiveWorkspace_();
}

void ModelManager::shutdown() {
    proj_.reset();
    reg_.reset();
    dbm_ = nullptr;
}

RegisterModels& ModelManager::register_models() { return *reg_; }
ProjectModels&  ModelManager::project_models()  { return *proj_; }

}  // namespace agent::storage::model

// test_agentlist.cpp —— registry.db.agentlist 闸门（Agent 清单 + 会话/消息的 agent_id 归属）
// 需求：agent/*.yaml 的文件列表进 agentlist 表；conversationlist.config 与 messagelist.agent_id
//       都用 agentlist 的 **数字 id**（不是名字字符串）。覆盖：同步/幂等/config/消息继承/老库迁移。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "storage/model/manager/model_manager.h"
#include "storage/model/schema/registry_schema.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/agent/agent_store.h"

namespace fs = std::filesystem;

static int g_fail = 0;
static int g_total = 0;

struct Checker {
    const char* name = nullptr;
    bool ok = true;
    std::string why;
    void req(bool cond, const std::string& exp, const std::string& act) {
        if (cond) return;
        ok = false;
        if (!why.empty()) why += "; ";
        why += "expected[" + exp + "] actual[" + act + "]";
    }
    void report() {
        ++g_total;
        if (ok) std::printf("PASS %s\n", name);
        else { ++g_fail; std::printf("FAIL %s — %s\n", name, why.c_str()); }
        std::fflush(stdout);
    }
};

// 造一个 agent yaml 目录（内容按 yaml 的 `name:` 字段区分显示名）。
static std::string makeAgentYamlDir(const std::string& root, const std::string& tag) {
    const std::string dir = root + "/agent_" + tag;
    fs::create_directories(dir);
    const std::string a = dir + "/default.yaml";
    const std::string b = dir + "/compress.yaml";
    const std::string c = dir + "/other.yaml";
    {
        std::ofstream f(a);
        f << "name: 默认助手\nallowed_tools:\n  - file_read\n";
    }
    {
        std::ofstream f(b);
        f << "name: compress\n";
    }
    {
        std::ofstream f(c);
        f << "no_name_field: true\n";
        // 没有 name 字段 ⇒ 显示名回落文件名。
    }
    return dir;
}

// T1 同步：每个 yaml 一行；显示名取 yaml 的 name，缺则回落文件名。
static void testT1Sync(agent::storage::product::AgentStore& agents,
                       const std::string& dir, std::string* err) {
    Checker c{"T1 同步 yaml ⇒ 一行/文件 + 显示名", true, {}};
    const int n = agents.syncFromItems({{"default", "默认助手"}, {"compress", "compress"},
                                         {"other", "other"}}, err);
    c.req(n == 3, "同步 3 行", std::to_string(n));
    const auto rows = agents.listAgents();
    c.req(rows.size() == 3, "表里 3 行", std::to_string(static_cast<long long>(rows.size())));
    bool foundDefault = false;
    for (const auto& r : rows) {
        if (r.agent_name == "default") {
            foundDefault = true;
            c.req(r.display_name == "默认助手", "display_name 取 yaml 的 name", r.display_name);
            c.req(r.agent_id > 0, "agent_id 自增且 > 0", std::to_string(r.agent_id));
        }
    }
    c.req(foundDefault, "有 default 行", "missing");
    c.report();
}

// T2 幂等：同名再同步 ⇒ 不新建（id 不变）⇒ 历史归属不受影响。
static void testT2Idempotent(agent::storage::product::AgentStore& agents,
                             std::string* err) {
    Checker c{"T2 同名再同步 ⇒ id 不变（不新建）", true, {}};
    const long long before = agents.agentIdByName("default");
    const int n = agents.syncFromItems({{"default", "改名后的显示名"}}, err);
    c.req(n == 1, "同步 1 行", std::to_string(n));
    const long long after = agents.agentIdByName("default");
    c.req(before == after, "agent_id 不变", std::to_string(before) + "→" + std::to_string(after));
    const size_t totalRows = agents.listAgents().size();
    c.req(totalRows == 3, "总行数仍 3", std::to_string(static_cast<long long>(totalRows)));
    agent::storage::model::entity::AgentRow row;
    agents.getAgent(after, &row, err);
    c.req(row.display_name == "改名后的显示名", "显示名被更新", row.display_name);
    c.report();
}

// T3 会话 config 落 agent_id（数字）而不是名字字符串。
static void testT3SessionConfig(agent::storage::Storage& st, long long pid,
                                 long long agentId, std::string* err) {
    Checker c{"T3 会话 config 落 agent_id", true, {}};
    agent::storage::model::SessionSpec spec;
    spec.project_id = pid;
    spec.conversation_id = "cid-agentlist";
    spec.title = "t";
    spec.agent_id = agentId;
    spec.cwd = "/tmp";
    spec.window_id = 0;
    spec.mcp_status = "off";
    const long long sid = st.sessions(pid).createSession(spec, err);
    c.req(sid > 0, "会话建成", err && !err->empty() ? *err : std::to_string(sid));
    auto rows = st.db().project(pid).query(
        "SELECT config FROM conversationlist WHERE conv_id=?", {agent::storage::db::Param::n(sid)});
    c.req(!rows.empty(), "读得到会话行", "empty");
    if (!rows.empty()) {
        const std::string cfg = rows[0].get("config");
        c.req(cfg.find("\"agent_id\":") != std::string::npos, "config 有 agent_id 键", cfg);
        c.req(cfg.find("\"agent_name\"") == std::string::npos, "config 不再有 agent_name 键", cfg);
        c.req(cfg.find("\"agent_id\":" + std::to_string(agentId)) != std::string::npos,
              "agent_id 值正确", cfg);
    }
    c.report();
}

// T4 消息按会话继承 agent_id。
static void testT4MessageAgentId(agent::storage::Storage& st, long long pid, long long sid,
                                 long long agentId, std::string* err) {
    Checker c{"T4 消息继承会话的 agent_id", true, {}};
    const long long mid = st.messages(pid).append(pid, sid, "cid-agentlist", 1, "user",
                                             "你好", "", "m1", err);
    c.req(mid > 0, "消息落库", err && !err->empty() ? *err : std::to_string(mid));
    auto rows = st.db().project(pid).query(
        "SELECT agent_id FROM messagelist WHERE msg_id=?", {agent::storage::db::Param::n(mid)});
    c.req(!rows.empty(), "读得到消息行", "empty");
    if (!rows.empty()) {
        c.req(rows[0].get("agent_id") == std::to_string(agentId),
              "messagelist.agent_id = 会话的 agent_id", rows[0].get("agent_id"));
    }
    c.report();
}

// T5 老库迁移：config 里的 "agent_name":"default" ⇒ "agent_id":N（数字）。
// 口径：老 config 用**名字**字符串，新口径用**数字 id** ⇒ 老库必须迁移（否则归属全丢）。
// 触发方式：插老行 → forget 掉 project 库 → 重新取（⇒ 走 schema hook ⇒ 跑迁移）。
static void testT5MigrateOldConfig(agent::storage::Storage& st, const std::string& root,
                                    long long pid, long long agentId, std::string* err) {
    Checker c{"T5 老 config 的 agent_name ⇒ agent_id", true, {}};
    st.db().project(pid).execMulti(
        "INSERT INTO conversationlist(conv_id,project_id,conversationId,title,config,"
        " createtime,lastupdate,parent_id,is_delete,status) VALUES(9001,1,'cid-old','老行',"
        "'{\"title_locked\":false,\"agent_name\":\"default\",\"cwd\":\"/x\"}',1,1,0,0,0);",
        err);
    if (err && !err->empty()) {
        c.req(false, "插入老口径会话行", *err);
        c.report();
        return;
    }
    // 直接调迁移函数（不重开库）⇒ 验证「老 config 的名字 ⇒ agentlist 的真 id」。
    // 🔴 迁移在**建库锁内**跑 ⇒ 钩子里不能查 registry.db（会自死锁）⇒ 映射是**锁外**注入的快照。
    //    这里模拟生产：先把 agentlist 的「名字 → id」备成快照，再调迁移。
    agent::storage::model::entity::setAgentNameMap({{"default", agentId}});
    std::string merr;
    const bool ok = agent::storage::model::migrateSessionConfigAgentId(
        agent::storage::Storage::instance().db().project(pid), &merr);
    c.req(ok, "迁移执行成功", merr);
    auto rows = agent::storage::Storage::instance().db().project(pid).query(
        "SELECT config FROM conversationlist WHERE conv_id=9001");
    c.req(!rows.empty(), "读得到老行", "empty");
    if (!rows.empty()) {
        const std::string cfg = rows[0].get("config");
        c.req(cfg.find("\"agent_id\":") != std::string::npos, "迁移后有 agent_id 键", cfg);
        c.req(cfg.find("\"agent_id\":" + std::to_string(agentId)) != std::string::npos,
              "agent_id 解析成 agentlist 的真 id", cfg);
        c.req(cfg.find("\"agent_name\"") == std::string::npos, "agent_name 键已移除", cfg);
    }
    c.report();
}

// T6 死锁回归：打开 project 库**不能**自死锁。
// 🔴 守的是这个坑：建表钩子在 DbManager 的**建库锁内**执行，钩子里若再查 registry.db
//    ⇒ "resource deadlock would occur" ⇒ 库打不开（映射改成锁外注入的进程内快照）。
static void testT6NoDeadlock(agent::storage::Storage& st, long long pid, std::string* err) {
    Checker c{"T6 打开 project 库不自死锁", true, {}};
    bool opened = false;
    try {
        auto& db = agent::storage::db::DbManager::instance().project(pid);
        opened = db.isOpen();
    } catch (const std::exception& e) {
        c.req(false, "打开 project 库", e.what());
    }
    c.req(opened, "打开 project 库成功（无 resource deadlock）", opened ? "ok" : "not open");
    c.report();
}

int main() {
    std::printf("== test_agentlist（Agent 清单 + agent_id 归属）==\n");
    fs::path tmp = fs::temp_directory_path() / "memoc_agentlist_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const std::string root = tmp.string();

    std::string err;
    auto& st = agent::storage::Storage::instance();
    if (!st.open(root, &err)) {
        std::printf("FAIL Storage::open — %s\n", err.c_str());
        return 1;
    }
    auto& agents = st.agents();

    // T0 造 yaml 目录（本用例直接用已解析好的清单，不依赖 agent 层解析）。
    const std::string dir = makeAgentYamlDir(root, "t1");

    testT1Sync(agents, dir, &err);
    const long long defaultId = agents.agentIdByName("default");
    testT2Idempotent(agents, &err);

    const long long pid = st.projects().ensureProject(1, (root + "/proj").c_str(), "proj", &err);
    if (pid <= 0) {
        std::printf("FAIL ensureProject — %s\n", err.c_str());
        return 1;
    }
    testT3SessionConfig(st, pid, defaultId, &err);
    // 取刚建的会话行号（config 断言里建的那条）。
    auto srows = st.db().project(pid).query(
        "SELECT conv_id FROM conversationlist WHERE conversationId=?",
        {agent::storage::db::Param::t("cid-agentlist")});
    if (!srows.empty()) {
        testT4MessageAgentId(st, pid, std::atoll(srows[0].get("conv_id").c_str()), defaultId, &err);
    } else {
        Checker c{"T4 消息继承会话的 agent_id", false, {}};
        c.why = "找不到刚建的会话行";
        c.report();
    }
    // T5 放最后：它会 forget 掉 project 库（关连接）⇒ 之后的用例不能再用这个库。
    testT6NoDeadlock(st, pid, &err);
    testT5MigrateOldConfig(st, root, pid, defaultId, &err);

    std::printf("---- 通过 %d / 失败 %d ----\n", g_total - g_fail, g_fail);
    return g_fail == 0 ? 0 : 1;
}

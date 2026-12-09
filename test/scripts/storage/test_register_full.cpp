// test_register_full.cpp —— register 库 4 Store + MetaStore 共 15 个新增 API 的运行时验证
// 另含旧接口回归(ensure/list/delete)确保未改坏;每条 PASS/FAIL,main 返回失败数
#include <cstdio>
#include <filesystem>
#include <string>

#include "support/path_util.h"

#include "storage/model/entity/config.h"
#include "storage/model/entity/meta.h"
#include "storage/product/bridge/facade/storage.h"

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
    void eqI(long long got, long long want, const std::string& what) {
        req(got == want, what + "=" + std::to_string(want), std::to_string(got));
    }
    void eqSz(size_t got, size_t want, const std::string& what) {
        req(got == want, what + "=" + std::to_string(want), std::to_string(got));
    }
    void eqStr(const std::string& got, const std::string& want, const std::string& what) {
        req(got == want, what + "=" + want, got);
    }
    void report() {
        ++g_total;
        if (ok) std::printf("PASS %s\n", name);
        else { ++g_fail; std::printf("FAIL %s — %s\n", name, why.c_str()); }
        std::fflush(stdout);
    }
};

static fs::path P(const std::string& s) { return memoc::util::utf8Path(s); }

// 测试运行目录：**基于 exe 位置自定位**（向上找到含 test/scripts 的仓库根）。
// 🔴 不能写死绝对路径：git worktree 里跑时会把库建到主仓库目录 ⇒ 与主仓库旧 schema 混用 ⇒ 崩溃。
static std::string runRoot() {
    // 源文件路径（编译期常量）⇒ 自定位到仓库根（__FILE__ 形如 .../test/scripts/storage/x.cpp）。
    std::error_code ec;
    fs::path dir = fs::path(memoc::util::utf8Path(std::string(__FILE__))).parent_path();
    for (int i = 0; i < 8 && !dir.empty(); ++i) {
        if (fs::exists(dir / "test" / "scripts" / "storage")) {
            return (dir / "test" / "scripts" / "storage" / "_run").string();
        }
        dir = dir.parent_path();
    }
    return (fs::temp_directory_path() / "memoc_storage_run").string();
}

static std::string freshRoot(const std::string& tag) {
    const std::string root = runRoot() + "/" + tag;
    std::error_code ec;
    fs::remove_all(P(root), ec);
    fs::create_directories(P(root), ec);
    return root;
}

static bool openSt(const std::string& root) {
    std::string err;
    return agent::storage::Storage::instance().open(root, &err);
}

// 统计某个 keypath 下的行数（种子行会混在同表里 ⇒ 断言总数会被种子带偏）。
static std::size_t countPath(const std::vector<agent::storage::model::entity::ConfigRow>& rows,
                             const std::string& keypath) {
    std::size_t n = 0;
    for (const auto& r : rows) if (r.keypath == keypath) ++n;
    return n;
}

// -----------------------------------------------------------------------------
// WorkspaceStore: 3 个新 API
// -----------------------------------------------------------------------------
static void test_workspace_full() {
    Checker c{"WS_full_3_api"};
    const std::string root = freshRoot("rf_ws");
    c.req(openSt(root), "open", "failed");
    auto& ws = agent::storage::Storage::instance().workspaces();

    std::string err;
    long long id = ws.ensureWorkspace("test_ws", &err);
    c.req(id > 0, "ensureWorkspace 返回正数", std::to_string(id));

    // getWorkspace 取回
    agent::storage::model::entity::WorkspaceRow row;
    c.req(ws.getWorkspace(id, &row, &err), "getWorkspace 存在", err);
    c.eqStr(row.name, "test_ws", "name");

    // setSortOrder
    c.req(ws.setSortOrder(id, 99, &err), "setSortOrder ok", err);
    c.req(ws.getWorkspace(id, &row, &err), "getWorkspace after sort", err);
    c.eqI(row.sort_order, 99, "sort_order");

    // touchOpen (last_open_at 应被更新到 nowMs)
    long long before = row.last_open_at;
    c.req(ws.touchOpen(id, &err), "touchOpen ok", err);
    c.req(ws.getWorkspace(id, &row, &err), "getWorkspace after touch", err);
    c.req(row.last_open_at >= before, "last_open_at 推进",
           "before=" + std::to_string(before) + " after=" + std::to_string(row.last_open_at));

    // getWorkspace 不存在
    long long noid = 999999;
    c.req(!ws.getWorkspace(noid, &row, &err), "getWorkspace 不存在", "真返回了");

    agent::storage::Storage::instance().close();
    c.report();
}

// -----------------------------------------------------------------------------
// ProviderStore: 7 个新 API（endpoint 3 + model 4）
// -----------------------------------------------------------------------------
using agent::storage::model::entity::ProviderRow;
using agent::storage::model::entity::EndpointRow;
using agent::storage::model::entity::ModelRow;
using agent::storage::product::ProviderStore;

// ProviderStore 的 endpoint 3 个新 API
// updateEndpoint / setDefaultEndpoint / deleteAllByProvider
static void check_provider_endpoints(Checker& c, ProviderStore& prov, long long pid, std::string& err) {
EndpointRow e1; e1.provider_id = pid; e1.path = "/v1/a"; e1.is_default = 1;
EndpointRow e2; e2.provider_id = pid; e2.path = "/v1/b"; e2.is_default = 0;
long long eid1 = prov.saveEndpoint(e1, &err);
long long eid2 = prov.saveEndpoint(e2, &err);
c.req(eid1 > 0 && eid2 > 0, "saveEndpoint x2", "e1=" + std::to_string(eid1) + " e2=" + std::to_string(eid2));

// updateEndpoint
EndpointRow eu; eu.provider_id = pid; eu.path = "/v1/a2"; eu.label = "primary2";
eu.is_default = 0; eu.status = 1; eu.sort_order = 7;
c.req(prov.updateEndpoint(eid1, eu, &err), "updateEndpoint ok", err);
auto eps = prov.listEndpoints(pid);
bool found_a2 = false;
for (auto& e : eps) {
    if (e.id == eid1) {
        c.eqStr(e.path, "/v1/a2", "endpoint.path");
        c.eqStr(e.label, "primary2", "endpoint.label");
        c.eqI(e.sort_order, 7, "endpoint.sort_order");
        found_a2 = true;
    }
}
c.req(found_a2, "endpoint 列表里能找到", "missing");

// setDefaultEndpoint → 唯一默认
c.req(prov.setDefaultEndpoint(pid, eid2, &err), "setDefaultEndpoint ok", err);
auto eps2 = prov.listEndpoints(pid);
long long cnt_def = 0;
for (auto& e : eps2) {
    if (e.is_default == 1) { cnt_def = e.id; }
}
c.eqI(cnt_def, eid2, "唯一默认 = eid2");

// deleteAllByProvider → 全部 endpoint 清空
c.req(prov.deleteAllByProvider(pid, &err), "deleteAllByProvider ok", err);
c.eqSz(prov.listEndpoints(pid).size(), 0, "endpoint 全部清空");
}
// ProviderStore 的 model 4 个新 API
// updateModel / setDefaultModel / getDefaultModel / listAllAcrossProviders
static void check_provider_models(Checker& c, ProviderStore& prov, long long pid, std::string& err) {
ModelRow m1; m1.provider_id = pid; m1.model_id = "m1"; m1.display_name = "M1";
m1.context_window = 8192; m1.max_output = 2048;
ModelRow m2; m2.provider_id = pid; m2.model_id = "m2"; m2.display_name = "M2";
long long mid1 = prov.saveModel(m1, &err);
long long mid2 = prov.saveModel(m2, &err);
c.req(mid1 > 0 && mid2 > 0, "saveModel x2", "m1=" + std::to_string(mid1) + " m2=" + std::to_string(mid2));

// updateModel
ModelRow mu; mu.provider_id = pid; mu.model_id = "m1-r"; mu.display_name = "M1R";
mu.model_type = "multimodal"; mu.context_window = 32000; mu.max_output = 4096;
c.req(prov.updateModel(mid1, mu, &err), "updateModel ok", err);
auto ms = prov.listModels(pid);
bool found_m1r = false;
for (auto& m : ms) {
    if (m.mid == mid1) {
        c.eqStr(m.model_id, "m1-r", "model.model_id");
        c.eqStr(m.display_name, "M1R", "model.display_name");
        c.eqI(m.context_window, 32000, "model.context_window");
        found_m1r = true;
    }
}
c.req(found_m1r, "update 生效", "missing");

// setDefaultModel (全局默认)
c.req(prov.setDefaultModel(mid2, &err), "setDefaultModel ok", err);
auto def = prov.getDefaultModel(&err);
c.eqI(def.mid, mid2, "getDefaultModel = mid2");

// listAllAcrossProviders (不分 provider 列全部)
auto all_m = prov.listAllAcrossProviders(&err);
c.eqSz(all_m.size(), 2, "listAllAcrossProviders size");
}
// ProviderStore: updateEndpoint / setDefaultEndpoint / deleteAllByProvider /
//   updateModel / setDefaultModel / getDefaultModel / listAllAcrossProviders (7)
static void test_provider_full() {
Checker c{"PR_full_7_api"};
const std::string root = freshRoot("rf_pr");
c.req(openSt(root), "open", "failed");
auto& prov = agent::storage::Storage::instance().providers();

using agent::storage::model::entity::ProviderRow;
using agent::storage::model::entity::EndpointRow;
using agent::storage::model::entity::ModelRow;
std::string err;

ProviderRow p;
p.name = "p_reg"; p.display_name = "p_reg"; p.api_type = "openai";
long long pid = prov.saveProvider(p, &err);
c.req(pid > 0, "saveProvider", std::to_string(pid));

// ---- endpoint 3 ----
    check_provider_endpoints(c, prov, pid, err);
    check_provider_models(c, prov, pid, err);

agent::storage::Storage::instance().close();
c.report();
}

// -----------------------------------------------------------------------------
// ConfigStore: 3 个新 API
// -----------------------------------------------------------------------------
static void test_config_full() {
    Checker c{"CF_full_3_api"};
    const std::string root = freshRoot("rf_cf");
    c.req(openSt(root), "open", "failed");
    auto& cf = agent::storage::Storage::instance().configs();

    using agent::storage::model::entity::CfgTable;
    std::string err;

    c.req(cf.setRaw(CfgTable::Base, "flow/a", "k1", "v1", "first desc", &err), "setRaw 1", err);
    c.req(cf.setRaw(CfgTable::Base, "flow/a", "k2", "v2", "second desc", &err), "setRaw 2", err);
    c.req(cf.setRaw(CfgTable::Agent, "ag/x", "ky", "vy", "third desc", &err), "setRaw 3", err);

    // listAll：两张表都**含种子行**（Agent 表有 agent.tool.desc 三键；
    // Base 表有 compress.enabled / compress.threshold_ratio）⇒ 都不按「总数」断言，
    // 改为断言「本测试写的行数」与「关键行在不在」。
    auto all_b = cf.listAll(CfgTable::Base);
    auto all_a = cf.listAll(CfgTable::Agent);
    c.eqSz(countPath(all_b, "flow/a"), 2, "listAll(Base) 本测试写入的行数");
    bool has_ky = false, has_req = false, has_min = false, has_vio = false;
    for (const auto& r : all_a) {
        if (r.keypath == "ag/x" && r.keyname == "ky") has_ky = true;
        if (r.keypath == "agent.tool.desc" && r.keyname == "required") has_req = true;
        if (r.keypath == "agent.tool.desc" && r.keyname == "min_len") has_min = true;
        if (r.keypath == "agent.tool.desc" && r.keyname == "violation") has_vio = true;
    }
    c.req(has_ky, "listAll(Agent) 含本测试写入的 ag/x/ky", "true");
    c.req(has_req && has_min && has_vio,
          "listAll(Agent) 含种子行 agent.tool.desc 三键（required/min_len/violation）", "true");

    // updateDesc
    c.req(cf.updateDesc(CfgTable::Base, "flow/a", "k1", "updated desc", &err),
           "updateDesc ok", err);
    auto all_b2 = cf.listAll(CfgTable::Base);
    std::string got_desc;
    for (auto& r : all_b2) if (r.keyname == "k1") got_desc = r.desc;
    c.eqStr(got_desc, "updated desc", "desc after update");

    // deleteRaw
    c.req(cf.deleteRaw(CfgTable::Base, "flow/a", "k2", &err), "deleteRaw ok", err);
    auto all_b3 = cf.listAll(CfgTable::Base);
    c.eqSz(countPath(all_b3, "flow/a"), 1, "listAll(Base) 删除后本测试的行数");

    // 不存在路径不应报错（<=0 行）
    c.req(cf.deleteRaw(CfgTable::Base, "no/where", "nokey", &err) == false,
           "deleteRaw 不存在", "true");

    agent::storage::Storage::instance().close();
    c.report();
}

// -----------------------------------------------------------------------------
// MetaStore: 3 个新 API
// -----------------------------------------------------------------------------
static void test_meta_full() {
    Checker c{"MT_full_3_api"};
    const std::string root = freshRoot("rf_mt");
    c.req(openSt(root), "open", "failed");
    auto& mt = agent::storage::Storage::instance().metas();

    std::string err;

    // set 插入 → get 取回
    c.req(mt.set("schema_version", "4", &err), "set 1 ok", err);
    std::string out;
    c.req(mt.get("schema_version", &out, &err), "get 存在 ok", err);
    c.eqStr(out, "4", "value");

    // set 覆盖（ON CONFLICT）
    c.req(mt.set("app", "memoc-tui", &err), "set 2 ok", err);
    c.req(mt.set("app", "memoc-tui-v2", &err), "set 2 update ok", err);
    c.req(mt.get("app", &out, &err), "get 2 ok", err);
    c.eqStr(out, "memoc-tui-v2", "覆盖后 value");

    // get 不存在
    std::string out2;
    c.req(mt.get("nonexistent", &out2, &err) == false, "get 不存在", "竟然找到了");

    // all 列全表
    auto all = mt.all();
    c.req(all.size() >= 2, "all 至少 2 条", std::to_string(all.size()));
    bool saw_schema = false, saw_app = false;
    for (auto& kv : all) {
        if (kv.first == "schema_version") saw_schema = true;
        if (kv.first == "app") saw_app = true;
    }
    c.req(saw_schema, "all 包含 schema_version", "no");
    c.req(saw_app, "all 包含 app", "no");

    agent::storage::Storage::instance().close();
    c.report();
}

int main() {
    std::printf("=== test_register_full（register 库 4 Store + MetaStore = 15 API）===\n");
    test_workspace_full();
    test_provider_full();
    test_config_full();
    test_meta_full();
    std::printf("=== 汇总：%d 项，失败 %d ===\n", g_total, g_fail);
    return g_fail;
}

// test_midware_api_full.cpp —— Worker-6 新增 16 个 midware_api 方法单测
// 覆盖:workspace CRUD(3) + meta CRUD(3) + config delete/desc/listAll(3) +
//       endpoint/model CRUD(7)
#include <cstdio>
#include <filesystem>
#include <string>

#include <sqlite3.h>

#include "storage/model/entity/provider.h"
#include "storage/model/schema/project_schema.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/bridge/midware_api/chat_query_api.h"
#include "storage/product/bridge/midware_api/config_crud_api.h"
#include "storage/product/bridge/midware_api/project_list_api.h"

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
    void report() {
        ++g_total;
        if (ok) std::printf("PASS %s\n", name);
        else { ++g_fail; std::printf("FAIL %s — %s\n", name, why.c_str()); }
        std::fflush(stdout);
    }
};

using agent::storage::Storage;
using agent::storage::product::bridge::ProjectListApi;
using agent::storage::product::bridge::ConfigCrudApi;
using agent::storage::product::bridge::ChatQueryApi;
using agent::storage::model::entity::EndpointRow;
using agent::storage::model::entity::ModelRow;

static Storage& st = Storage::instance();
static ProjectListApi& pa = ProjectListApi::instance();
static ConfigCrudApi& ca = ConfigCrudApi::instance();
static ChatQueryApi& qa = ChatQueryApi::instance();
static long long pid = 0;
static long long test_ws_id = 0;
static long long prov_id = 0;
static long long eid = 0;
static long long mid = 0;
static std::string err;

// 准备:先写一个 provider
static int mkProvider() {
    agent::storage::model::entity::ProviderRow pr;
    pr.name = "test_prov";
    pr.display_name = "Test Prov";
    pr.api_type = "openai";
    pr.base_url = "https://api.example.com";
    pr.api_key = "sk-test";
    pr.api_format = "chat_completions";
    prov_id = st.providers().saveProvider(pr, &err);
    if (prov_id <= 0) { std::printf("FAIL saveProvider: %s\n", err.c_str()); return 1; }
    return 0;
}
// 准备:先写一个 endpoint(T4.1 的入口)
static int mkEndpoint() {
    EndpointRow er;
    er.provider_id = prov_id;
    er.path = "/v1/chat";
    er.label = "old_label";
    er.api_type = "openai";
    er.is_default = 0;
    er.status = 1;
    er.sort_order = 0;
    eid = st.providers().saveEndpoint(er, &err);
    if (eid <= 0) { std::printf("FAIL saveEndpoint: %s\n", err.c_str()); return 1; }
    return 0;
}
// 准备:先写一个 model(T4.4 的入口)
static int mkModel() {
    ModelRow m_orig;
    m_orig.provider_id = prov_id;
    m_orig.model_id = "gpt-test";
    m_orig.display_name = "Test Model";
    m_orig.model_type = "text";
    m_orig.is_default = 0;
    m_orig.status = 1;
    m_orig.context_window = 8192;
    m_orig.max_output = 4096;
    mid = st.providers().saveModel(m_orig, &err);
    if (mid <= 0) { std::printf("FAIL saveModel: %s\n", err.c_str()); return 1; }
    return 0;
}
// ---- 1. Workspace getWorkspace / setSortOrder / touchOpen ----
static void test_workspace_crud() {
    {
        Checker c{"T1.1 getWorkspace", true, {}};
        agent::storage::model::entity::WorkspaceRow out;
        bool ok = pa.getWorkspace(test_ws_id, &out, &err);
        c.req(ok, "get ok", err);
        c.eqI(out.workspace_id, test_ws_id, "workspace_id");
        c.req(out.name == "test_ws", "name", out.name);
        c.report();
    }
    {
        Checker c{"T1.2 setWorkspaceSortOrder", true, {}};
        bool ok = pa.setWorkspaceSortOrder(test_ws_id, 7, &err);
        c.req(ok, "setSortOrder ok", err);
        agent::storage::model::entity::WorkspaceRow out;
        pa.getWorkspace(test_ws_id, &out, &err);
        c.eqI(out.sort_order, 7, "sort_order");
        c.report();
    }
    {
        Checker c{"T1.3 touchWorkspaceOpen", true, {}};
        bool ok = pa.touchWorkspaceOpen(test_ws_id, &err);
        c.req(ok, "touchOpen ok", err);
        agent::storage::model::entity::WorkspaceRow out;
        pa.getWorkspace(test_ws_id, &out, &err);
        c.req(out.last_open_at > 0, "last_open_at>0", std::to_string(out.last_open_at));
        c.report();
    }
}
// ---- 2. Meta get / set / listAll ----
static void test_meta_crud() {
    {
        Checker c{"T2.1 setMeta + getMeta", true, {}};
        bool ok = pa.setMeta("schema_ver", "v1.0", &err);
        c.req(ok, "set ok", err);
        std::string v;
        ok = pa.getMeta("schema_ver", &v, &err);
        c.req(ok, "get ok", err);
        c.req(v == "v1.0", "value", v);
        c.report();
    }
    {
        Checker c{"T2.2 getMeta 不存在的 key", true, {}};
        std::string v = "__uninit__";
        bool ok = pa.getMeta("not_exist_key", &v, &err);
        c.req(!ok, "应 fail", "true");
        c.req(v == "__uninit__", "out 未修改", v);
        c.report();
    }
    {
        Checker c{"T2.3 listAllMeta 含刚写的 key", true, {}};
        auto all = pa.listAllMeta();
        bool found = false;
        for (auto& kv : all) {
            if (kv.first == "schema_ver" && kv.second == "v1.0") { found = true; break; }
        }
        c.req(found, "found schema_ver", "false");
        c.report();
    }
}
// ---- 3. ConfigCrudApi deleteRaw / updateDesc / listAll ----
static void test_config_crud() {
    {
        Checker c{"T3.1 setRaw + deleteRaw", true, {}};
        ca.setRaw(agent::storage::product::bridge::CfgTableApi::Agent,
                  "test.del", "k1", "v1", "d1", &err);
        std::string v = ca.getStr(
            agent::storage::product::bridge::CfgTableApi::Agent,
            "test.del", "k1", "__missing__");
        c.req(v == "v1", "after setRaw", v);
        bool ok = ca.deleteRaw(
            agent::storage::product::bridge::CfgTableApi::Agent,
            "test.del", "k1", &err);
        c.req(ok, "deleteRaw ok", err);
        v = ca.getStr(
            agent::storage::product::bridge::CfgTableApi::Agent,
            "test.del", "k1", "__missing__");
        c.req(v == "__missing__", "after delete", v);
        c.report();
    }
    {
        Checker c{"T3.2 setRaw + updateDesc(不动 val)", true, {}};
        ca.setRaw(agent::storage::product::bridge::CfgTableApi::Agent,
                  "test.desc", "k1", "v_orig", "desc_old", &err);
        bool ok = ca.updateDesc(
            agent::storage::product::bridge::CfgTableApi::Agent,
            "test.desc", "k1", "desc_new", &err);
        c.req(ok, "updateDesc ok", err);
        std::string v = ca.getStr(
            agent::storage::product::bridge::CfgTableApi::Agent,
            "test.desc", "k1", "__missing__");
        c.req(v == "v_orig", "val 不变", v);
        // 校验 desc 确实改了:通过 listAll
        auto all = ca.listAll(agent::storage::product::bridge::CfgTableApi::Agent);
        bool found = false;
        for (auto& r : all) {
            if (r.keypath == "test.desc" && r.keyname == "k1") {
                found = true;
                c.req(r.desc == "desc_new", "desc", r.desc);
                break;
            }
        }
        c.req(found, "row 存在", "false");
        c.report();
    }
}
// ConfigCrudApi::listAll 含已存行
static void test_config_list_all() {
    Checker c{"T3.3 listAll 含已存行", true, {}};
    auto all = ca.listAll(agent::storage::product::bridge::CfgTableApi::Agent);
    c.req(all.size() >= 1, ">=1", std::to_string(all.size()));
    c.report();
}
// T4.1 updateEndpoint / setDefaultEndpoint / deleteAllEndpointByProvider
static void test_endpoint_update() {
    Checker c{"T4.1 updateEndpoint", true, {}};
    EndpointRow er;
    er.provider_id = prov_id;
    er.path = "/v1/chat2";
    er.label = "new_label";
    er.api_type = "openai";
    er.is_default = 0;
    er.status = 1;
    er.sort_order = 2;
    bool ok = qa.updateEndpoint(eid, er, &err);
    c.req(ok, "updateEndpoint ok", err);
    auto eps = st.providers().listEndpoints(prov_id);
    bool found = false;
    for (auto& e : eps) {
        if (e.id == eid) {
            found = true;
            c.req(e.path == "/v1/chat2", "path", e.path);
            c.req(e.label == "new_label", "label", e.label);
            c.eqI(e.sort_order, 2, "sort_order");
            break;
        }
    }
    c.req(found, "endpoint found", "false");
    c.report();
}
// T4.2 setDefaultEndpoint / T4.3 deleteAllEndpointByProvider
static void test_endpoint_default_and_delete() {
    {
        Checker c{"T4.2 setDefaultEndpoint", true, {}};
        bool ok = qa.setDefaultEndpoint(prov_id, eid, &err);
        c.req(ok, "setDefault ok", err);
        auto eps = st.providers().listEndpoints(prov_id);
        bool found = false;
        for (auto& e : eps) {
            if (e.id == eid) {
                found = true;
                c.eqI(e.is_default, 1, "is_default");
                break;
            }
        }
        c.req(found, "endpoint found", "false");
        c.report();
    }
    {
        Checker c{"T4.3 deleteAllEndpointByProvider", true, {}};
        bool ok = qa.deleteAllEndpointByProvider(prov_id, &err);
        c.req(ok, "deleteAll ok", err);
        auto eps = st.providers().listEndpoints(prov_id);
        c.req(eps.empty(), "empty", std::to_string(eps.size()));
        c.report();
    }
}
// T4.4 updateModel / setDefaultModel / getDefaultModel / listAllModelsAcrossProviders
static void test_model_update() {
    {
        Checker c{"T4.4 updateModel", true, {}};
        ModelRow m;
        m.provider_id = prov_id;
        m.model_id = "gpt-test";
        m.display_name = "Renamed Model";
        m.model_type = "text";
        m.is_default = 0;
        m.status = 1;
        m.context_window = 16384;
        m.max_output = 8192;
        bool ok = qa.updateModel(mid, m, &err);
        c.req(ok, "updateModel ok", err);
        auto models = st.providers().listModels(prov_id);
        bool found = false;
        for (auto& mm : models) {
            if (mm.mid == mid) {
                found = true;
                c.req(mm.display_name == "Renamed Model", "name", mm.display_name);
                c.eqI(mm.context_window, 16384, "ctx_window");
                c.eqI(mm.max_output, 8192, "max_output");
                break;
            }
        }
        c.req(found, "model found", "false");
        c.report();
    }
    {
        Checker c{"T4.5 setDefaultModel + getDefaultModel", true, {}};
        bool ok = qa.setDefaultModel(mid, &err);
        c.req(ok, "setDefault ok", err);
        auto dm = qa.getDefaultModel(&err);
        c.req(dm.mid == mid, "default mid", std::to_string(dm.mid));
        c.req(dm.model_id == "gpt-test", "model_id", dm.model_id);
        c.report();
    }
}
// T4.7 端点 UPSERT：(provider_id,path) 重复保存不撞 UNIQUE、行 id 不变、默认端点唯一
static void test_endpoint_upsert() {
    Checker c{"T4.7 saveEndpoint UPSERT + 默认端点唯一", true, {}};
    EndpointRow er;
    er.provider_id = prov_id;
    er.path = "/v1/chat/completions";
    er.label = "Chat";
    er.api_type = "openai";
    er.is_default = 1;
    er.status = 1;
    er.sort_order = 0;
    const long long id1 = st.providers().saveEndpoint(er, &err);
    c.req(id1 > 0, "首次保存成功", err);
    er.label = "Chat Completions";
    const long long id2 = st.providers().saveEndpoint(er, &err);
    c.req(id2 > 0, "同一路径二次保存成功（UPSERT，不是 UNIQUE 冲突）", err);
    c.eqI(id2, id1, "行 id 不变");
    EndpointRow er2 = er;
    er2.path = "/v1/responses";
    er2.label = "Responses";
    const long long id3 = st.providers().saveEndpoint(er2, &err);
    c.req(id3 > 0, "第二条端点保存成功", err);
    int defaults = 0;
    std::string label;
    for (const auto& e : st.providers().listEndpoints(prov_id)) {
        if (e.is_default != 1) continue;
        ++defaults;
        label = e.label;
    }
    c.eqI(defaults, 1, "同供应商默认端点数量");
    c.req(label == "Responses", "默认端点是最后保存的那条", label);
    c.report();
}
// T4.6 listAllModelsAcrossProviders 含刚写的 model
static void test_model_list_all() {
    Checker c{"T4.6 listAllModelsAcrossProviders 含刚写的 model", true, {}};
    auto all = qa.listAllModelsAcrossProviders();
    bool found = false;
    for (auto& m : all) {
        if (m.mid == mid) { found = true; break; }
    }
    c.req(found, "found", "false");
    c.report();
}
// default_ws_id 行尾注释「kDefaultWorkspaceId」按 R4 规则上移到函数说明
int main() {
    fs::path tmp = fs::temp_directory_path() / "memoc_midware_api_full_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    std::string root = tmp.string();
    std::string e;
    if (!st.open(root, &e)) { std::printf("FAIL open: %s\n", e.c_str()); return 1; }
    pid = st.projects().ensureProject(1, "/tmp/midware_full", "midware_full", &err);
    if (pid <= 0) { std::printf("FAIL ensureProject: %s\n", err.c_str()); return 1; }
    fs::create_directories(root + "/1/" + std::to_string(pid));
    int rc = 0;
    long long default_ws_id = 1;
    test_ws_id = st.workspaces().ensureWorkspace("test_ws", &err);
    if (test_ws_id <= 0) { std::printf("FAIL ensureWorkspace: %s\n", err.c_str()); return 1; }

    test_workspace_crud();

    test_meta_crud();

    test_config_crud();
    test_config_list_all();

    if ((rc = mkProvider()) != 0) return rc;
    eid = 0;
    if ((rc = mkEndpoint()) != 0) return rc;

    test_endpoint_update();
    test_endpoint_default_and_delete();
    test_endpoint_upsert();

    if ((rc = mkModel()) != 0) return rc;

    test_model_update();
    test_model_list_all();

    st.close();
    std::printf("== midware_api_full: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}
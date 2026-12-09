// test_midware_api.cpp —— ProjectListApi / ConfigCrudApi / ChatQueryApi 单测
#include <cstdio>
#include <filesystem>
#include <string>

#include <sqlite3.h>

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

// ---- ProjectListApi ----
static void test_project_list_get(long long pid, std::string& err) {
    Checker c{"ProjectListApi getProject", true, {}};
    agent::storage::product::bridge::ProjectInfo info;
    bool ok = ProjectListApi::instance().getProject(pid, &info, &err);
    c.req(ok, "get ok", err);
    c.eqI(info.project_id, pid, "pid");
    c.req(info.display_name == "midware_api", "name", info.display_name);
    c.report();
}
// ProjectListApi::listProjectsInWorkspace 按工作区列项目
static void test_project_list_in_workspace(std::string& err) {
    Checker c{"ProjectListApi listProjectsInWorkspace", true, {}};
    auto list = ProjectListApi::instance().listProjectsInWorkspace(1, &err);
    c.req(list.size() >= 1, ">=1", std::to_string(list.size()));
    c.report();
}
// ---- ConfigCrudApi ----
static void test_config_crud_str(std::string& err) {
    Checker c{"ConfigCrudApi getStr+setRaw", true, {}};
    // 默认值
    std::string v = ConfigCrudApi::instance().getStr(
        agent::storage::product::bridge::CfgTableApi::Agent,
        "test.cfg", "key1", "default_v");
    c.req(v == "default_v", "default", v);
    // setRaw + getStr
    bool ok = ConfigCrudApi::instance().setRaw(
        agent::storage::product::bridge::CfgTableApi::Agent,
        "test.cfg", "key1", "value1", "desc1", &err);
    c.req(ok, "setRaw ok", err);
    std::string v2 = ConfigCrudApi::instance().getStr(
        agent::storage::product::bridge::CfgTableApi::Agent,
        "test.cfg", "key1", "default_v");
    c.req(v2 == "value1", "after setRaw", v2);
    c.report();
}
// ConfigCrudApi::getInt 读取整型配置
static void test_config_crud_int(std::string& err) {
    Checker c{"ConfigCrudApi getInt", true, {}};
    ConfigCrudApi::instance().setRaw(
        agent::storage::product::bridge::CfgTableApi::Agent,
        "test.int", "key1", "42", "desc2", &err);
    int v = ConfigCrudApi::instance().getInt(
        agent::storage::product::bridge::CfgTableApi::Agent,
        "test.int", "key1", 0);
    c.req(v == 42, "int=42", std::to_string(v));
    c.report();
}
// ConfigCrudApi::listPrefix 按 keypath 前缀列配置
static void test_config_crud_list_prefix() {
    Checker c{"ConfigCrudApi listPrefix", true, {}};
    auto list = ConfigCrudApi::instance().listPrefix(
        agent::storage::product::bridge::CfgTableApi::Agent, "test.");
    c.req(list.size() >= 2, ">=2 (key1+key1)", std::to_string(list.size()));
    c.report();
}
// ---- ChatQueryApi ----
static void test_chat_query_list_empty(long long pid, std::string& err) {
    Checker c{"ChatQueryApi listMessages empty", true, {}};
    auto msgs = ChatQueryApi::instance().listMessages(pid, 0, 10, true, &err);
    c.req(msgs.empty(), "empty (no rows convId=0 in listBy)", msgs.size() == 0 ? "true" : "false");
    c.report();
}
int main() {

    fs::path tmp = fs::temp_directory_path() / "memoc_midware_api_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    std::string root = tmp.string();
    Storage& st = Storage::instance();
    std::string e;
    if (!st.open(root, &e)) { std::printf("FAIL open: %s\n", e.c_str()); return 1; }
    std::string err;
    long long pid = st.projects().ensureProject(1, "/tmp/midware_api", "midware_api", &err);
    if (pid <= 0) { std::printf("FAIL ensureProject: %s\n", err.c_str()); return 1; }
    fs::create_directories(root + "/1/" + std::to_string(pid));
    test_project_list_get(pid, err);
    test_project_list_in_workspace(err);
    test_config_crud_str(err);
    test_config_crud_int(err);
    test_config_crud_list_prefix();
    test_chat_query_list_empty(pid, err);

    st.close();
    std::printf("== midware_api: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}

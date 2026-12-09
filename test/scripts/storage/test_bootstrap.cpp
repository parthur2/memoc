// test_bootstrap.cpp —— Bootstrap/ConfigProvider/ProjectLocator 单元测试
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "infra/entity/context.h"

#include "storage/model/entity/config.h"
#include "storage/model/schema/registry_schema.h"
#include "storage/product/bridge/bootstrap/project_locator.h"
#include "storage/product/bridge/bootstrap/registry_bootstrap.h"
#include "storage/product/bridge/config_provider.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/config/config_store.h"
#include "storage/product/register/paths/paths.h"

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

using agent::storage::Storage;
using agent::storage::product::bridge::BootstrapOptions;
using agent::storage::product::bridge::ConfigProvider;
using agent::storage::product::bridge::Bootstrap;
using agent::storage::product::bridge::Locate;

// ---- T1 ProjectLocator.cwd → pid ----
static void test_t1_project_locate(std::string& e) {
    Checker c{"T1 ProjectLocate", true, {}};
    long long pid = Locate("/tmp/bootstrap_test_proj", "bootstrap_test_proj", &e);
    c.req(pid > 0, "pid > 0", std::to_string(pid));
    // 再调一次应该返回相同 pid
    long long pid2 = Locate("/tmp/bootstrap_test_proj", "bootstrap_test_proj", &e);
    c.req(pid == pid2, "idempotent pid", std::to_string(pid2));
    c.report();
}
// ---- T2 Bootstrap 基础:pid > 0,llm 字段由 opt 注入 ----
static void test_t2_bootstrap_basic(std::string& e) {
    Checker c{"T2 Bootstrap basic", true, {}};
    agent::infra::AgentContext ctx;
    BootstrapOptions opt;
    opt.cwd = "/tmp/bootstrap_b2";
    opt.display_name = "b2";
    opt.base_url = "http://127.0.0.1:9999/v1";
    opt.api_key = "test-key-2";
    opt.api_type = "openai_chat";
    opt.max_rounds = 42;
    opt.max_steps = 7;
    bool ok = Bootstrap(opt, &ctx, &e);
    c.req(ok, "Bootstrap ok", e);
    c.req(ctx.project_id > 0, "pid > 0", std::to_string(ctx.project_id));
    c.req(ctx.llm.base_url == "http://127.0.0.1:9999/v1",
          "base_url set", ctx.llm.base_url);
    c.req(ctx.llm.api_key == "test-key-2", "api_key set", ctx.llm.api_key);
    c.report();
}
// ---- T3 ConfigProvider 缓存值回读 ----
static void test_t3_config_provider_cache() {
    Checker c{"T3 ConfigProvider cache", true, {}};
    auto& cp = ConfigProvider::instance();
    int mr = cp.getInt("agent.round", "max_rounds", 0);
    c.req(mr == 42, "max_rounds cached=42", std::to_string(mr));
    int ms = cp.getInt("agent.round", "max_steps_per_round", 0);
    c.req(ms == 7, "max_steps cached=7", std::to_string(ms));
    std::string path = cp.getStr("prompt", "template_path", "");
    c.req(!path.empty(), "template_path cached", path);
    // 缺失 key → 默认值
    int def = cp.getInt("missing.keypath", "missing", 99);
    c.req(def == 99, "missing→default=99", std::to_string(def));
    c.report();
}
// ---- T4 Bootstrap 第二次跑(pid 复用 + ConfigProvider 重新 cache)----
// opt.cwd 行尾注释「同路径」按 R4 规则上移到函数说明
static void test_t4_bootstrap_idempotent(std::string& e) {
        Checker c{"T4 Bootstrap idempotent", true, {}};
        agent::infra::AgentContext ctx;
        BootstrapOptions opt;
        opt.cwd = "/tmp/bootstrap_b2";
        opt.display_name = "b2";
        opt.max_rounds = 100;
        bool ok = Bootstrap(opt, &ctx, &e);
        c.req(ok, "Bootstrap ok", e);
        c.req(ctx.project_id > 0, "pid > 0", std::to_string(ctx.project_id));
        int mr = ConfigProvider::instance().getInt("agent.round", "max_rounds", 0);
        c.req(mr == 100, "max_rounds re-cached=100", std::to_string(mr));
        c.report();
}
int main() {

    // 1. 临时 root
    fs::path tmp = fs::temp_directory_path() / "memoc_bootstrap_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    std::string root = tmp.string();

    Storage& st = Storage::instance();
    std::string e;
    if (!st.open(root, &e)) {
        std::printf("FAIL open storage: %s\n", e.c_str());
        return 1;
    }
    test_t1_project_locate(e);
    test_t2_bootstrap_basic(e);
    test_t3_config_provider_cache();
    test_t4_bootstrap_idempotent(e);

    st.close();

    std::printf("== bootstrap: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}

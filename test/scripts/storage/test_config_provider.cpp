// test_config_provider.cpp —— ConfigProvider 单例缓存测试
#include <cstdio>
#include <string>

#include "storage/product/bridge/bootstrap/bootstrap_options.h"
#include "storage/product/bridge/config_provider.h"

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

using agent::storage::product::bridge::BootstrapOptions;
using agent::storage::product::bridge::ConfigProvider;

// T1 默认值:无 cache 时,getInt/getBool/getStr 返 def
static void test_t1_defaults() {
auto& cp = ConfigProvider::instance();
    Checker c{"T1 defaults on empty", true, {}};
    int i = cp.getInt("never.set", "key", 7);
    c.req(i == 7, "getInt def=7", std::to_string(i));
    bool b = cp.getBool("never.set", "k", true);
    c.req(b, "getBool def=true", std::to_string(b));
    std::string s = cp.getStr("never.set", "k", "def");
    c.req(s == "def", "getStr def=def", s);
    c.report();
}
// T2 reset 后 cache 清空
static void test_t2_reset_clears_cache() {
auto& cp = ConfigProvider::instance();
    Checker c{"T2 reset clears cache", true, {}};
    BootstrapOptions opt;
    opt.max_rounds = 11;
    cp.reset(opt);
    cp.cacheInt("a.b", "c", 99);
    int got = cp.getInt("a.b", "c", 0);
    c.req(got == 99, "cache hit", std::to_string(got));
    cp.reset(opt);
    int def = cp.getInt("a.b", "c", -1);
    c.req(def == -1, "reset → default=-1", std::to_string(def));
    c.report();
}
// T3 cacheInt / cacheBool / cacheStr 各自独立 key 空间
static void test_t3_multi_type_cache() {
auto& cp = ConfigProvider::instance();
    Checker c{"T3 multi-type cache", true, {}};
    BootstrapOptions opt;
    cp.reset(opt);
    cp.cacheInt("k", "i", 100);
    cp.cacheBool("k", "b", true);
    cp.cacheStr("k", "s", "value");
    c.req(cp.getInt("k", "i", 0) == 100, "int", std::to_string(cp.getInt("k", "i", 0)));
    c.req(cp.getBool("k", "b", false) == true, "bool", "true");
    c.req(cp.getStr("k", "s", "") == "value", "str", cp.getStr("k", "s", ""));
    c.report();
}
// T4 同名 keypath 不同 keyname 互不干扰
static void test_t4_keyname_isolation() {
auto& cp = ConfigProvider::instance();
    Checker c{"T4 keyname isolation", true, {}};
    BootstrapOptions opt;
    cp.reset(opt);
    cp.cacheInt("llm", "timeout", 30);
    cp.cacheInt("llm", "max_rounds", 20);
    c.req(cp.getInt("llm", "timeout", 0) == 30, "timeout=30",
          std::to_string(cp.getInt("llm", "timeout", 0)));
    c.req(cp.getInt("llm", "max_rounds", 0) == 20, "max_rounds=20",
          std::to_string(cp.getInt("llm", "max_rounds", 0)));
    c.report();
}
// T5 options() 暴露 BootstrapOptions 快照
static void test_t5_options_snapshot() {
auto& cp = ConfigProvider::instance();
    Checker c{"T5 options snapshot", true, {}};
    BootstrapOptions opt;
    opt.workspace_name = "ws_test";
    opt.max_rounds = 17;
    cp.reset(opt);
    const auto& snap = cp.options();
    c.req(snap.workspace_name == "ws_test", "workspace_name", snap.workspace_name);
    c.req(snap.max_rounds == 17, "max_rounds=17", std::to_string(snap.max_rounds));
    c.report();
}
int main() {

    test_t1_defaults();
    test_t2_reset_clears_cache();
    test_t3_multi_type_cache();
    test_t4_keyname_isolation();
    test_t5_options_snapshot();

    std::printf("== config_provider: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}

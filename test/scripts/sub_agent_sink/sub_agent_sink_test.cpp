// sub_agent_sink_test —— 「子 Agent 实时流路由表」的独立验证。
// 起因：路由表曾只有「登记/无条件摘除」两个手工配对的调用 ⇒ 异常路径漏摘 ⇒ 表里留着已销毁的 handler 指针。
// 本测试锁：登记可查 / 按归属摘除 / 归属不符不摘 / RAII 守卫必摘 / 守卫不抢新一轮的登记。
#include "sub_agent_sink.h"

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(const char* name, bool cond) {
    if (cond) {
        ++g_pass;
        std::printf("  PASS  %s\n", name);
    } else {
        ++g_fail;
        std::printf("  FAIL  %s\n", name);
    }
}

// 造几个互不相同的 handler 指针（只比地址，从不解引用）。
midware::AgentEventHandler* fakeHandler(int n) {
    return reinterpret_cast<midware::AgentEventHandler*>(
        static_cast<std::uintptr_t>(0x1000 + static_cast<std::uintptr_t>(n)));
}

}  // namespace

// 登记 → 可查；按归属摘除 → 摘得掉；归属不符 → 不摘。
static void testRegisterAndUnregister() {
    using namespace midware;

    AgentEventHandler* h1 = fakeHandler(1);
    AgentEventHandler* h2 = fakeHandler(2);

    registerSubAgentSink("sid-A", h1);
    check("登记/登记后能查到 handler", findSubAgentSink("sid-A") == h1);

    check("摘除/归属不符时返回 false", !unregisterSubAgentSinkIf("sid-A", h2));
    check("摘除/归属不符时登记仍在", findSubAgentSink("sid-A") == h1);

    check("摘除/归属相符时返回 true", unregisterSubAgentSinkIf("sid-A", h1));
    check("摘除/摘掉后查不到", findSubAgentSink("sid-A") == nullptr);
    check("摘除/重复摘除返回 false", !unregisterSubAgentSinkIf("sid-A", h1));
}

// RAII 守卫：作用域退出 / 异常展开都要摘掉登记。
static void testScopedSink() {
    using namespace midware;

    AgentEventHandler* h1 = fakeHandler(1);
    {
        ScopedSubAgentSink guard("sid-B", h1);
        check("守卫/作用域内已登记", findSubAgentSink("sid-B") == h1);
    }
    check("守卫/作用域退出后已摘除", findSubAgentSink("sid-B") == nullptr);

    AgentEventHandler* h2 = fakeHandler(2);
    bool caught = false;
    try {
        ScopedSubAgentSink guard("sid-C", h2);
        throw std::runtime_error("boom");
    } catch (const std::exception&) {
        caught = true;
    }
    check("守卫/异常路径也摘除（不留野指针）", caught && findSubAgentSink("sid-C") == nullptr);
}

// 关键场景：上一轮守卫析构时新一轮已登记 ⇒ 不能把新一轮的登记抢走。
static void testGuardDoesNotStealNextRound() {
    using namespace midware;

    AgentEventHandler* oldH = fakeHandler(1);
    AgentEventHandler* newH = fakeHandler(2);
    {
        ScopedSubAgentSink guard("sid-D", oldH);
        registerSubAgentSink("sid-D", newH);
    }
    check("守卫/旧轮析构不抢新一轮的登记", findSubAgentSink("sid-D") == newH);
    unregisterSubAgentSinkIf("sid-D", newH);
}

// reset() 后析构不得再动别人的登记（收口已显式摘过 ⇒ 析构是空操作）。
static void testResetThenGuardExit() {
    using namespace midware;

    AgentEventHandler* mine = fakeHandler(1);
    AgentEventHandler* other = fakeHandler(2);
    {
        ScopedSubAgentSink guard("sid-E", mine);
        guard.reset();
        check("守卫/reset 后已摘除", findSubAgentSink("sid-E") == nullptr);
        registerSubAgentSink("sid-E", other);
    }
    check("守卫/reset 后析构不摘别人的登记", findSubAgentSink("sid-E") == other);
    unregisterSubAgentSinkIf("sid-E", other);
}

int main() {
    testRegisterAndUnregister();
    testScopedSink();
    testGuardDoesNotStealNextRound();
    testResetThenGuardExit();

    std::printf("%s %d passed, %d failed\n", g_fail ? "FAILED" : "OK", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

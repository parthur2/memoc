// test_sub_agent_registry.cpp —— 验证在飞子 Agent 注册表(登记/注销/在飞数/级联取消/等待)
// 只测进程级注册表:不连真 LLM、不连真库。
#include "product/subagent/sub_agent_registry.h"

#include <chrono>
#include <iostream>
#include <string>
#include <thread>

using namespace agent::product::subagent;

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    if (ok) {
        ++g_pass;
        std::cout << "  [PASS] " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "  [FAIL] " << name << (detail.empty() ? "" : "  " + detail) << "\n";
    }
}

// 造一个在飞条目。
SubAgentEntry makeEntry(long long subid, const std::string& parent, const std::string& title) {
    SubAgentEntry e;
    e.subid = subid;
    e.parent_sid = parent;
    e.child_sid = parent + "#sub" + std::to_string(subid);
    e.title = title;
    e.status = "running";
    return e;
}

// ---- 1. 登记/注销/在飞数 ----
void test_register() {
    std::cout << "[1] 登记/注销/在飞数\n";
    auto& reg = SubAgentRegistry::instance();
    const int before = reg.runningCount();
    reg.registerAgent(makeEntry(9001, "sid-A", "任务一"));
    reg.registerAgent(makeEntry(9002, "sid-A", "任务二"));
    check(reg.runningCount() == before + 2, "在飞数 +2", std::to_string(reg.runningCount()));
    check(reg.statusOf(9001) == "running", "能查到在飞状态");
    check(reg.statusOf(9999).empty(), "不在飞的 subid 返回空状态");
    check(reg.runningByParent("sid-A").size() == 2, "按父 sid 列出在飞子 Agent");
    check(reg.runningByParent("sid-B").empty(), "别的父 sid 没有在飞子 Agent");
    reg.unregisterAgent(9001);
    reg.unregisterAgent(9002);
    check(reg.runningCount() == before, "注销后在飞数复原");
}

// ---- 2. 级联取消 ----
void test_cancel() {
    std::cout << "[2] 级联取消\n";
    auto& reg = SubAgentRegistry::instance();
    int cancelled_hook = 0;
    auto e1 = makeEntry(9101, "sid-C", "任务一");
    e1.cancel_hook = [&cancelled_hook]() { ++cancelled_hook; };
    auto e2 = makeEntry(9102, "sid-C", "任务二");
    auto e3 = makeEntry(9103, "sid-D", "别的会话");
    reg.registerAgent(e1);
    reg.registerAgent(e2);
    reg.registerAgent(e3);
    check(reg.cancelByParent("sid-C") == 2, "只取消同一父会话下的 2 个");
    check(cancelled_hook == 1, "取消钩子被调用");
    check(reg.isCancelRequested(9101), "9101 标记为已请求取消");
    check(!reg.isCancelRequested(9103), "别的父会话的未被取消");
    check(reg.requestCancel(9103), "能单独请求取消");
    reg.unregisterAgent(9101);
    reg.unregisterAgent(9102);
    reg.unregisterAgent(9103);
}

// ---- 3. 等待终态 ----
void test_wait() {
    std::cout << "[3] 等待终态\n";
    auto& reg = SubAgentRegistry::instance();
    reg.registerAgent(makeEntry(9201, "sid-E", "任务"));
    check(reg.waitFor({9201}, false, 0) == false, "仍在飞 ⇒ 等待超时");
    reg.unregisterAgent(9201);
    check(reg.waitFor({9201}, false, 0), "已注销(终态)⇒ 立即返回");
    reg.registerAgent(makeEntry(9202, "sid-E", "任务"));
    std::thread worker([&reg]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        reg.unregisterAgent(9202);
    });
    const bool woke = reg.waitFor({9202}, false, 3);
    worker.join();
    check(woke, "等待被状态变化唤醒");
    check(reg.runningCount() == 0, "测试结束后没有残留");
}

}  // namespace

int main() {
    std::cout << "==== sub_agent_registry_test ====\n";
    test_register();
    test_cancel();
    test_wait();
    std::cout << "================================\n";
    std::cout << "PASS=" << g_pass << "  FAIL=" << g_fail << "\n";
    return g_fail == 0 ? 0 : 1;
}

// tool_agent_cancel.cpp —— agent_cancel 的行为闸门：取消在飞的子 Agent + 会话归属校验。
#include "tool_test_util.h"

#include "infra/tool/toolsmanager/tools_manager.h"
#include "product/subagent/sub_agent_registry.h"
#include "product/subagent/sub_agent_tools.h"

#include <string>

namespace {

using agent::product::subagent::kCancelByRequest;
using agent::product::subagent::SubAgentEntry;
using agent::product::subagent::SubAgentRegistry;
using builtin_tools_test::check;
using builtin_tools_test::contains;
using builtin_tools_test::makeCall;
using builtin_tools_test::makeCtx;

/// 登记一个在飞的子 Agent（带取消钩子）。
void addRunningAgent(const std::string& parent_sid, long long subid, bool* hook_called) {
    SubAgentEntry e;
    e.subid = subid;
    e.parent_sid = parent_sid;
    e.child_sid = parent_sid + "#sub" + std::to_string(subid);
    e.title = "test";
    e.status = "running";
    e.cancel_hook = [hook_called]() { *hook_called = true; };
    SubAgentRegistry::instance().registerAgent(e);
}

/// 注销一个在飞的子 Agent（收尾用）。
void dropAgent(long long subid) {
    SubAgentRegistry::instance().unregisterAgent(subid);
}

/// 给会话装上产品层工具基线（否则产品层工具过不了会话闸）。
void setupSession(const agent::infra::AgentContext& ctx) {
    agent::infra::ToolsManager::instance().setBaseline(ctx.session_id,
                                                       agent::product::subagent::toolDefs(),
                                                       {});
}

/// agent_cancel：点名取消 ⇒ 钩子被调、原因写对、没点名的没动。
void testAgentCancelNamed(const agent::infra::AgentContext& ctx) {
    setupSession(ctx);
    bool hook1 = false;
    bool hook2 = false;
    addRunningAgent(ctx.session_id, 9001, &hook1);
    addRunningAgent(ctx.session_id, 9002, &hook2);
    const agent::infra::ToolResult r = agent::infra::ToolsManager::instance().call(
        ctx, "agent_cancel", makeCall("agent_cancel", "{\"subids\":\"9001\"}"));
    check(r.ok, "agent_cancel 执行成功", r.error);
    check(contains(r.output, "\"cancelled\":[9001]"), "回执列出已取消的 subid", r.output);
    check(contains(r.output, "\"count\":1"), "回执给出取消数量", r.output);
    check(hook1, "被点名的子 Agent 的取消钩子被调");
    check(!hook2, "没点名的子 Agent 没被取消");
    check(SubAgentRegistry::instance().isCancelRequested(9001), "注册表标记了取消请求");
    check(SubAgentRegistry::instance().cancelReason(9001) == kCancelByRequest,
          "取消原因是「调度侧显式请求」");
    dropAgent(9001);
    dropAgent(9002);
}

/// agent_cancel：不传 subids ⇒ 取消本会话全部在飞的。
void testAgentCancelAll(const agent::infra::AgentContext& ctx) {
    setupSession(ctx);
    bool hook1 = false;
    bool hook2 = false;
    bool other = false;
    addRunningAgent(ctx.session_id, 9101, &hook1);
    addRunningAgent(ctx.session_id, 9102, &hook2);
    addRunningAgent("other_session", 9103, &other);
    const agent::infra::ToolResult r =
        agent::infra::ToolsManager::instance().call(ctx, "agent_cancel", makeCall("agent_cancel", "{}"));
    check(r.ok, "agent_cancel 不带参数执行成功", r.error);
    check(contains(r.output, "\"count\":2"), "取消了两个本会话在飞的", r.output);
    check(hook1 && hook2, "本会话的两个子 Agent 都被取消");
    check(!other, "别的会话的子 Agent 没被取消");
    dropAgent(9101);
    dropAgent(9102);
    dropAgent(9103);
}

/// agent_cancel：别的会话的 / 不在飞的 ⇒ 进 not_running，不误伤。
void testAgentCancelNotRunning(const agent::infra::AgentContext& ctx) {
    setupSession(ctx);
    bool other = false;
    addRunningAgent("other_session", 9201, &other);
    const agent::infra::ToolResult r = agent::infra::ToolsManager::instance().call(
        ctx, "agent_cancel", makeCall("agent_cancel", "{\"subids\":\"9201,9999\"}"));
    check(r.ok, "agent_cancel 对不可取消目标仍返回成功信封", r.error);
    check(contains(r.output, "\"cancelled\":[]"), "没取消任何子 Agent", r.output);
    check(contains(r.output, "\"not_running\":[9201,9999]"), "不可取消的目标进了 not_running", r.output);
    check(!other, "别的会话的子 Agent 没被取消");
    dropAgent(9201);
}

}  // namespace

namespace builtin_tools_test {

/// 跑「agent_cancel 行为」这一组。
void runAgentCancelSuite() {
    agent::infra::AgentContext ctx = makeCtx(std::filesystem::temp_directory_path().string());
    ctx.session_id = "agent_cancel_test";
    testAgentCancelNamed(ctx);
    testAgentCancelAll(ctx);
    testAgentCancelNotRunning(ctx);
    agent::infra::ToolsManager::instance().clearSession(ctx.session_id);
}

}  // namespace builtin_tools_test

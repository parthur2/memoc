// product/subagent/sub_agent_cancel.cpp —— agent_cancel 工具的实现：按 subid 取消在飞的子 Agent。
#include "product/subagent/sub_agent_cancel.h"

#include "product/subagent/sub_agent_registry.h"
#include "product/subagent/sub_agent_tools.h"

#include <algorithm>
#include <string>
#include <vector>

namespace agent::product::subagent {

namespace {

// 目标集合：给了 subids 就用它；没给 = 本会话全部在飞的。
std::vector<long long> pickTargets(const json_mini::Value& args, const std::string& parent_sid,
                                   std::string* err) {
    std::vector<long long> targets;
    const json_mini::Value* ids = args.get("subids");
    if (ids) {
        targets = parseSubIdList(*ids, err);
        if (!err->empty()) return targets;
    }
    if (!targets.empty()) return targets;
    return SubAgentRegistry::instance().runningByParent(parent_sid);
}

}  // namespace

agent::infra::ToolDef cancelToolDef() {
    return {"agent_cancel",
            "取消在飞的子 Agent：取消在跑的子 Agent（不等它做完）。"
            "参数:subids(可选,逗号分隔;不传=取消本会话全部在飞的)。"
            "只能取消本会话派出去的子 Agent;取消后子 Agent 状态变成 interrupted。"
            "返回 {ok:true,cancelled,not_running,count}。",
            R"({"type":"object","properties":{"subids":{"type":"string"}}})"};
}

agent::infra::ToolResult runAgentCancel(const agent::infra::AgentContext& ctx,
                                         const agent::infra::ToolCall& tc) {
    json_mini::Value args;
    std::string err;
    if (!parseArgs(tc.arguments_json, &args, &err)) return failTool(err);
    const std::vector<long long> mine =
        SubAgentRegistry::instance().runningByParent(ctx.session_id);
    const std::vector<long long> targets = pickTargets(args, ctx.session_id, &err);
    if (!err.empty()) return failTool(err);
    json_mini::Value cancelled = json_mini::Value::makeArray();
    json_mini::Value not_running = json_mini::Value::makeArray();
    for (long long id : targets) {
        const bool owns = std::find(mine.begin(), mine.end(), id) != mine.end();
        const bool done = owns && SubAgentRegistry::instance().requestCancel(id, kCancelByRequest);
        json_mini::Value& bucket = done ? cancelled : not_running;
        bucket.arr.push_back(json_mini::Value::makeNumber((double)id));
    }
    const int count = (int)cancelled.arr.size();
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["ok"] = json_mini::Value::makeBool(true);
    o.obj["cancelled"] = std::move(cancelled);
    o.obj["not_running"] = std::move(not_running);
    o.obj["count"] = json_mini::Value::makeNumber((double)count);
    return okTool(o);
}

}  // namespace agent::product::subagent

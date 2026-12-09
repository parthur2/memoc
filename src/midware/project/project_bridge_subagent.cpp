// project_bridge_subagent.cpp —— 会话历史里的子 Agent 对话（调度工具卡里那段「子 Agent 做了什么」）。
#include "project_bridge_internal.h"
#include "project_bridge_subagent.h"
#include "../_util/subagent_link.h"
#include "../_util/tool_meta.h"

#include "agent/product/subagent/sub_agent_types.h"
#include "storage/model/entity/round.h"
#include "storage/model/entity/session.h"
#include "storage/model/entity/tool_call.h"
#include "storage/product/bridge/facade/storage.h"
#include "utils/support/fail_cost.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace midware {

using agent::storage::model::entity::RoundRow;
using agent::storage::model::entity::SubAgentRow;
using agent::storage::model::entity::ToolCallRow;

namespace {

// 轮次 → 回包对象（正文 / 思考 / 错误 / usage 原文 / 该轮工具调用 / token 与速度）。
// 参数：r = 轮次行；tools = 该轮工具调用（已转回包对象）。返回：回包对象。
Value subRoundValue(const RoundRow& r, const std::vector<Value>& tools) {
    Value o = obj();
    o.obj["round_no"] = num(roundNoOf(r));
    o.obj["think"] = str(r.think);
    o.obj["content"] = str(r.content);
    o.obj["error"] = str(r.error);
    o.obj["usage"] = str(r.usage);
    o.obj["usage_tokens"] = num(r.usage_tokens);
    o.obj["performtk"] = Value::makeNumber(r.performtk);
    o.obj["usermsg"] = str(r.usermsg);
    o.obj["systemmsg"] = str(r.systemmsg);
    o.obj["tools"] = arrOf(tools);
    return o;
}

// 「有工具调用但还没有轮次行」的那一轮 —— 正在跑的那一轮（轮次行轮末才建）⇒ 补一个空正文轮。
// 🔴 不补的话：刷新后子 Agent 的最后一轮工具调用整轮丢失（切到子 Agent 看历史就是「少一段」）。
// 参数：no = 轮号；tools = 该轮工具调用。返回：回包对象。
Value emptyRoundValue(long long no, const std::vector<Value>& tools) {
    Value o = obj();
    o.obj["round_no"] = num(no);
    o.obj["think"] = str("");
    o.obj["content"] = str("");
    o.obj["error"] = str("");
    o.obj["usage"] = str("");
    o.obj["usage_tokens"] = num(0);
    o.obj["performtk"] = Value::makeNumber(0);
    o.obj["usermsg"] = str("");
    o.obj["systemmsg"] = str("");
    o.obj["tools"] = arrOf(tools);
    return o;
}

// 子 Agent 的轮次列表 = 库里的轮次行 + 「有工具调用但还没有轮次行」的轮（正在跑的那一轮）⇒ 按轮号升序。
// 参数：rounds = 它的普通轮；callsByRound = 它的工具调用（按轮号分组）。返回：回包对象数组。
std::vector<Value> subAgentRoundValues(const std::vector<RoundRow>& rounds,
                                       const std::map<long long, std::vector<Value>>& callsByRound) {
    std::vector<std::pair<long long, Value>> pairs;
    std::set<long long> seen;
    const std::vector<Value> none;
    for (const auto& r : rounds) {
        const long long no = roundNoOf(r);
        auto it = callsByRound.find(no);
        pairs.push_back({no, subRoundValue(r, it == callsByRound.end() ? none : it->second)});
        seen.insert(no);
    }
    for (const auto& kv : callsByRound) {
        if (seen.count(kv.first)) continue;
        pairs.push_back({kv.first, emptyRoundValue(kv.first, kv.second)});
    }
    std::sort(pairs.begin(), pairs.end(),
              [](const std::pair<long long, Value>& a, const std::pair<long long, Value>& b) {
                  return a.first < b.first;
              });
    std::vector<Value> out;
    out.reserve(pairs.size());
    for (const auto& p : pairs) out.push_back(p.second);
    return out;
}

// 子 Agent → 回包对象（标题 / 状态 / 任务书 / 逐轮正文与工具调用 / 父调用 / 告警）。
// 参数：row = 子 Agent 行；rounds = 它的普通轮；callsByRound = 它的工具调用（按轮号分组）；
//       parent = 父调度调用（可空）；alert = 是否告警。返回：回包对象。
Value subAgentValue(const SubAgentRow& row, const std::vector<RoundRow>& rounds,
                    const std::map<long long, std::vector<Value>>& callsByRound,
                    const ParentLink& parent, bool alert) {
    Value o = obj();
    o.obj["subid"] = num(row.subid);
    o.obj["title"] = str(row.title);
    o.obj["runstatus"] = num(row.runstatus);
    o.obj["status_text"] = str(agent::product::subagent::runStatusText(row.runstatus));
    o.obj["errormsg"] = str(memoc::util::failcost::humanText(row.errormsg));
    o.obj["usage_tokens"] = num(row.usage_tokens);
    o.obj["performtk"] = Value::makeNumber(row.performtk);
    o.obj["tasksteps"] = str(row.tasksteps);
    const SubAgentCost cost = costOf(row);
    if (cost.valid) o.obj["cost"] = subAgentCostValue(cost);
    o.obj["message"] = str(row.message);
    o.obj["result_summary"] = str(row.result_summary);
    o.obj["file_changes"] = str(row.file_changes);
    o.obj["createtime"] = num(row.createtime);
    o.obj["lastupdate"] = num(row.lastupdate);
    o.obj["duration_ms"] = num(row.lastupdate > row.createtime ? row.lastupdate - row.createtime : 0);
    o.obj["alert"] = boolean(alert);
    // 派生出它的**父消息行号**（= subagentlist.msg_id）：不依赖父调用关联 ⇒ 父调用还在跑也认得出。
    o.obj["message_id"] = num(row.msg_id);
    o.obj["parent_toolcall_id"] = num(parent.found ? parent.toolcall_id : 0);
    o.obj["parent_tool_name"] = str(parent.tool_name);
    o.obj["parent_message_id"] = num(parent.msg_id);
    o.obj["parent_round"] = num(parent.round);
    o.obj["rounds"] = arrOf(subAgentRoundValues(rounds, callsByRound));
    return o;
}

}  // namespace

// 失败成本 → 回包对象（token / 耗时 / 轮次；界面直接展示「烧了多少才失败」）。
// 参数：cost = 子 Agent 的失败成本。返回：回包对象。
Value subAgentCostValue(const SubAgentCost& cost) {
    Value o = obj();
    o.obj["usage_tokens"] = num(cost.usage_tokens);
    o.obj["performtk"] = Value::makeNumber(cost.performtk);
    o.obj["duration_ms"] = num(cost.duration_ms);
    o.obj["rounds"] = num(cost.rounds);
    o.obj["failed_rounds"] = num(cost.failed_rounds);
    return o;
}

// 子 Agent 的一次工具调用 → 回包对象（字段名与 toolcalls 表一致）。
// 参数：t = 工具调用行；defs = 工具定义表。返回：回包对象。
Value buildToolValue(const ToolCallRow& t, const ToolDefMap& defs) {
    Value o = obj();
    o.obj["toolcall_id"] = num(t.toolcall_id);
    o.obj["tool_name"] = str(t.tool_name);
    o.obj["round_no"] = num(t.roundid);
    o.obj["target"] = str(toolTargetValue(defs, t.tool_name, t.input));
    o.obj["input"] = str(t.input);
    o.obj["output"] = str(t.output);
    o.obj["status"] = str(t.status);
    o.obj["errormsg"] = str(t.errormsg);
    o.obj["durations_ms"] = num(t.durations_ms);
    return o;
}

// 一个子 Agent → 回包对象（含它的轮次与工具调用；父调用由 parentCallOf 判定）。
// 参数：store = 存储门面；pid/conv_id = 项目与会话；id = 子 Agent 号；calls = 会话全部工具调用；
//       defs = 工具定义表；row = 子 Agent 行。返回：回包对象。
Value buildSubAgentValue(agent::storage::Storage& store, long long pid, long long conv_id,
                         long long id, const std::vector<ToolCallRow>& calls, const ToolDefMap& defs,
                         const SubAgentRow& row) {
    std::string e;
    auto rounds = store.rounds(pid).listBySub(pid, conv_id, id, &e);
    std::map<long long, std::vector<Value>> byRound;
    std::vector<ToolCallRow> own;
    for (const auto& t : calls) {
        if (t.subid != id) continue;
        byRound[t.roundid].push_back(buildToolValue(t, defs));
        own.push_back(t);
    }
    // 🔴 带上子 Agent 自己的父消息行号与创建时刻 ⇒ 父调用**还在跑**（出参空）时也能按时序认领。
    const ParentLink parent = parentCallOf(calls, defs, id, row.msg_id, row.createtime);
    return subAgentValue(row, rounds, byRound, parent, agentHasAlert(row, rounds, own));
}

// load_session_subagents { project_id, conversation_id }
// → { project_id, conversation_id, agents: [ { subid, title, runstatus, ..., parent_toolcall_id, rounds } ] }
// 唯一真源 = agents[]：每个子 Agent 自带「谁派生了它」⇒ 前端按它挂到对应工具卡与轮次下。
std::string cmdLoadSessionSubagents(const Value& a, int reqId) {
    const long long pid = getLL(a, "project_id");
    const std::string cid = getStr(a, "conversation_id");
    if (pid < 0 || cid.empty())
        return errRes("load_session_subagents: 缺 project_id / conversation_id", reqId);
    auto& store = agent::storage::Storage::instance();
    agent::storage::model::entity::ConversationRow conv;
    std::string e;
    if (!store.sessions(pid).findByConversation(pid, cid, &conv, &e))
        return errRes(e.empty() ? "该 conversation_id 在本项目下不存在" : e, reqId, "not_found");
    auto calls = store.toolcalls(pid).listBy(pid, conv.conv_id, &e);
    auto subs = store.subagents(pid).listBy(pid, conv.conv_id, &e);
    const ToolDefMap defs = builtinToolDefs();
    std::vector<Value> agentVals;
    for (const auto& s : subs) {
        agentVals.push_back(buildSubAgentValue(store, pid, conv.conv_id, s.subid, calls, defs, s));
    }
    Value o = obj();
    o.obj["project_id"] = num(pid);
    o.obj["conversation_id"] = str(cid);
    o.obj["agents"] = arrOf(agentVals);
    return okRes(std::move(o), reqId);
}

}  // namespace midware

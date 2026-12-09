// subagent_link.cpp —— 子 Agent 与父调度调用的关联判定（纯逻辑，可单测）。
#include "subagent_link.h"

#include "utils/support/json_mini.h"
#include "utils/support/fail_cost.h"

namespace midware {

using agent::storage::model::entity::RoundRow;
using agent::storage::model::entity::SubAgentRow;
using agent::storage::model::entity::ToolCallRow;

// 工具输出 JSON → 它派生的子 Agent id 列表（通用规则：出参里有 subid / subids）。
// 参数：output = 工具输出 JSON 原文。返回：子 Agent id 列表（没有 ⇒ 空）。
std::vector<long long> subIdsOfOutput(const std::string& output) {
    std::vector<long long> ids;
    if (output.empty()) return ids;
    json_mini::Value v;
    try {
        v = json_mini::parse(output);
    } catch (...) {
        return ids;
    }
    const json_mini::Value* one = v.get("subid");
    if (one && one->type == json_mini::Value::Number) ids.push_back((long long)one->num);
    const json_mini::Value* many = v.get("subids");
    if (many && many->type == json_mini::Value::Arr) {
        for (const auto& e : many->arr) {
            if (e.type == json_mini::Value::Number) ids.push_back((long long)e.num);
        }
    }
    return ids;
}

// 轮号归一：round_no 为 0 的老行退回「会话内行序」。
// 参数：r = 轮次行。返回：归一后的轮号。
long long roundNoOf(const RoundRow& r) { return r.round_no > 0 ? r.round_no : r.conv_round; }

// 工具调用是否失败（toolcalls.status == error）。
// 参数：t = 工具调用行。返回：true = 失败。
bool toolFailed(const ToolCallRow& t) { return t.status == "error"; }

// 子 Agent 是否算「告警」（失败状态 / 失败原因 / 轮次报错 / 工具失败，任一命中）。
// 参数：row = 子 Agent 行；rounds = 它的普通轮；calls = 它的全部工具调用。返回：是否告警。
bool agentHasAlert(const SubAgentRow& row, const std::vector<RoundRow>& rounds,
                   const std::vector<ToolCallRow>& calls) {
    if (row.runstatus == 3 || row.runstatus == 4) return true;
    if (!row.errormsg.empty()) return true;
    for (const auto& r : rounds) {
        if (!r.error.empty()) return true;
    }
    for (const auto& t : calls) {
        if (toolFailed(t)) return true;
    }
    return false;
}

// 子 Agent 行的 errormsg → 失败成本（结构化段）。
// 参数：row = 子 Agent 行。返回：成本（valid = false = 没有结构化成本）。
SubAgentCost costOf(const SubAgentRow& row) {
    SubAgentCost c;
    memoc::util::failcost::Cost raw;
    if (!memoc::util::failcost::decode(row.errormsg, &raw)) return c;
    c.valid = true;
    c.usage_tokens = raw.usage_tokens;
    c.performtk = raw.performtk;
    c.duration_ms = raw.duration_ms;
    c.rounds = raw.rounds;
    c.failed_rounds = raw.failed_rounds;
    return c;
}

// 父调用候选：派生类工具 + 归属主会话（subid=0）+ 同一条父消息 + 不晚于子 Agent 创建时刻。
// 参数：c = 工具调用行；defs = 工具定义表；msg_id = 父消息行号（0 = 不过滤）；created_at = 子 Agent 创建时刻（0 = 不过滤）。
// 返回：是否可能是父调用。
static bool parentCandidate(const ToolCallRow& c, const ToolDefMap& defs, long long msg_id,
                            long long created_at) {
    if (c.subid != 0) return false;
    if (!toolSpawnsSubagent(defs, c.tool_name)) return false;
    if (msg_id > 0 && c.msg_id != msg_id) return false;
    if (created_at > 0 && c.createtime > created_at) return false;
    return true;
}

// 子 Agent 的父调度调用：只认**声明了 spawns_subagent** 的工具（查询类工具出参也带 subid，但不是它派生的）。
// 参数：calls = 会话全部工具调用；defs = 工具定义表；id = 子 Agent 号；msg_id/created_at = 见头文件。
// 返回：父调用（没有 ⇒ found=false）。
ParentLink parentCallOf(const std::vector<ToolCallRow>& calls, const ToolDefMap& defs, long long id,
                        long long msg_id, long long created_at) {
    ParentLink link;
    for (const auto& c : calls) {
        if (c.subid != 0) continue;
        if (!toolSpawnsSubagent(defs, c.tool_name)) continue;
        for (long long got : subIdsOfOutput(c.output)) {
            if (got != id) continue;
            link.found = true;
            link.toolcall_id = c.toolcall_id;
            link.tool_name = c.tool_name;
            link.msg_id = c.msg_id;
            link.round = c.roundid;
            return link;
        }
    }
    // 回退：父调用还在跑（出参空）⇒ 按时序认领（父调用行先落库、子 Agent 行紧接着建）。
    // 🔴 出参非空却没本子 Agent 的 id ⇒ 那是别的子 Agent（或被拒的 spawn）⇒ 不认。
    const ToolCallRow* best = nullptr;
    for (const auto& c : calls) {
        if (!parentCandidate(c, defs, msg_id, created_at)) continue;
        if (!c.output.empty()) continue;
        if (!best || c.createtime > best->createtime
            || (c.createtime == best->createtime && c.toolcall_id > best->toolcall_id)) {
            best = &c;
        }
    }
    if (best) {
        link.found = true;
        link.toolcall_id = best->toolcall_id;
        link.tool_name = best->tool_name;
        link.msg_id = best->msg_id;
        link.round = best->roundid;
    }
    return link;
}

}  // namespace midware

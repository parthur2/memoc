// product/subagent/sub_agent_reopen.h —— 「重开」失败/中断的并行子 Agent（不复活原 subid，另起新的）。
#pragma once

#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "product/subagent/sub_agent_types.h"

namespace agent::product::subagent {

// 一次「重开」的请求项。
struct ReopenRequest {
    long long   from_subid = 0;   // 被重开的旧子 Agent
    std::string instruction;      // 本次续跑要求（可空）
};

// 一次「重开」的结果项。
struct ReopenOutcome {
    long long   from_subid = 0;   // 旧子 Agent
    long long   new_subid = 0;    // 新起的子 Agent（0 = 没起来）
    bool        ok = false;       // 是否成功重开
    std::string error;             // 失败/被拒的原因
};

// 把「失败/中断的并行子 Agent」重开成**新的**子 Agent（旧的行一个字不动）。
// 参数：parent_ctx = 父会话上下文；reqs = 要重开的旧子 Agent + 各自的续跑要求；
//       timeout_sec = 每个新子 Agent 的超时秒数（<=0 = 用默认）；parent_tool_call_id =
//       父会话里那次 agent_resume 调用的 id（新子 Agent 的实时流靠它定位到那张卡）。
// 返回：逐项结果（顺序与 reqs 一致）。
std::vector<ReopenOutcome> reopenSubAgents(const agent::infra::AgentContext& parent_ctx,
                                            const std::vector<ReopenRequest>& reqs, int timeout_sec,
                                            const std::string& parent_tool_call_id);

// 当前这条消息里**可以重开**的子 Agent（失败/中断 + 并行派生 + 没被重开过 + 深度够）。
// 参数：parent_ctx = 父会话上下文；err = 出错原因（可空）。返回：可重开的旧 subid 列表。
std::vector<long long> reopenableSubAgents(const agent::infra::AgentContext& parent_ctx,
                                           std::string* err);

}  // namespace agent::product::subagent

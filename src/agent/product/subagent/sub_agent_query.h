// product/subagent/sub_agent_query.h —— 子 Agent 调度工具的读类实现(6 个)
// 读类工具只查库不改状态:子 Agent 清单 / 结果 / 历史 + 会话 / 消息 / 轮次。
#pragma once

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_result.h"

namespace agent::product::subagent::query {

// agent_list:子 Agent 清单(状态/字数/轮数/工具数/改动文件)。
agent::infra::ToolResult runAgentList(const agent::infra::AgentContext& ctx,
                                       const agent::infra::ToolCall& tc);
// agent_result:取指定子 Agent 的结果(只读不等待)。
agent::infra::ToolResult runAgentResult(const agent::infra::AgentContext& ctx,
                                         const agent::infra::ToolCall& tc);
// agent_history:取子 Agent 的轮次清单(stype=0)或某一轮明细(stype=1)。
agent::infra::ToolResult runAgentHistory(const agent::infra::AgentContext& ctx,
                                          const agent::infra::ToolCall& tc);
// conv_list:会话列表。
agent::infra::ToolResult runConvList(const agent::infra::AgentContext& ctx,
                                     const agent::infra::ToolCall& tc);
// conv_messages:指定会话的消息列表。
agent::infra::ToolResult runConvMessages(const agent::infra::AgentContext& ctx,
                                          const agent::infra::ToolCall& tc);
// conv_roundlist:指定消息 / 子 Agent 的轮次列表。
agent::infra::ToolResult runConvRoundlist(const agent::infra::AgentContext& ctx,
                                           const agent::infra::ToolCall& tc);

}  // namespace agent::product::subagent::query

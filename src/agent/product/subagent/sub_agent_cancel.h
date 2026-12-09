// product/subagent/sub_agent_cancel.h —— agent_cancel 工具：显式取消在飞的子 Agent。
#pragma once

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"

namespace agent::product::subagent {

// agent_cancel 的 ToolDef（进程级基线，所有 session 共享）。
agent::infra::ToolDef cancelToolDef();

// 执行 agent_cancel：取消本会话在飞的子 Agent（可指定 subids；不传 = 全部）。
agent::infra::ToolResult runAgentCancel(const agent::infra::AgentContext& ctx,
                                         const agent::infra::ToolCall& tc);

}  // namespace agent::product::subagent

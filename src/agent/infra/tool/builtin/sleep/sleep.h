// builtin/sleep/sleep.h —— 内置工具 sleep：等待 N 秒（上限 60 秒，防卡死）。
#pragma once

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"

namespace agent::infra::builtin::sleep {

// 本工具的 ToolDef（进程级基线，所有 session 共享）。
ToolDef def();

// 执行本工具：睡 seconds 秒；失败时 ok=false。
ToolResult run(const AgentContext& ctx, const ToolCall& tc);

}  // namespace agent::infra::builtin::sleep

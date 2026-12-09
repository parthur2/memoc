// builtin/shell/shell.h —— 内置工具 shell：执行一条会结束的命令（走 proc_* 的统一子进程通道）。
#pragma once

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"

namespace agent::infra::builtin::shell {

// 本工具的 ToolDef（进程级基线，所有 session 共享）。
ToolDef def();

// 执行本工具：同步等命令结束并捕获 stdout+stderr；失败时 ok=false。
ToolResult run(const AgentContext& ctx, const ToolCall& tc);

}  // namespace agent::infra::builtin::shell

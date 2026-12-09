// builtin/file_move/file_move.h —— 内置工具 file_move：移动 / 重命名文件或目录。
#pragma once

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"

namespace agent::infra::builtin::file_move {

// 本工具的 ToolDef（进程级基线，所有 session 共享）。
ToolDef def();

// 执行本工具：把 path 移到 to（to 是相对项目目录的最终路径）；失败时 ok=false。
ToolResult run(const AgentContext& ctx, const ToolCall& tc);

}  // namespace agent::infra::builtin::file_move

// builtin/file_dir/file_dir.h —— 内置工具 file_dir：按 dir 兼容格式列目录 / 按通配符找文件。
#pragma once

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"

namespace agent::infra::builtin::file_dir {

// 本工具的 ToolDef（进程级基线，所有 session 共享）。
ToolDef def();

// 执行本工具：列目录（可通配符 / 可递归）；失败时 ok=false。
ToolResult run(const AgentContext& ctx, const ToolCall& tc);

}  // namespace agent::infra::builtin::file_dir

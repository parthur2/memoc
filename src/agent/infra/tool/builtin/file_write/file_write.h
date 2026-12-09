// builtin/file_write/file_write.h —— 内置工具 file_write：把内容写进项目目录下的文件。
#pragma once

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"

namespace agent::infra::builtin::file_write {

// 本工具的 ToolDef（进程级基线，所有 session 共享）。
ToolDef def();

// 执行本工具：写入文件并回执字节数/字符数；失败时 ok=false。
ToolResult run(const AgentContext& ctx, const ToolCall& tc);

}  // namespace agent::infra::builtin::file_write

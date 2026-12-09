// builtin/grep_read/grep_read.h —— 内置工具 grep_read：读回 grep_search 的结果缓存（分段读）。
#pragma once

#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"

namespace agent::infra::builtin::grep_read {

// 本工具的 ToolDef（进程级基线，所有 session 共享）。
std::vector<ToolDef> defs();

// 执行本工具：按 cache_id + offset/limit 读回一段；失败时 ok=false。
ToolResult run(const AgentContext& ctx, const ToolCall& tc);

}  // namespace agent::infra::builtin::grep_read

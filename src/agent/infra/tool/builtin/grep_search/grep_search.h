// builtin/grep_search/grep_search.h —— 内置工具 grep_search：按内容检索项目文件。
#pragma once

#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"

namespace agent::infra::builtin::grep_search {

// 引擎 DLL 是否已就绪（未就绪时工具调用会返回带修复指引的错误）。
bool available();

// 本工具的 ToolDef（进程级基线，所有 session 共享）。
std::vector<ToolDef> defs();

// 执行本工具：检索并把超限结果落缓存；失败时 ok=false。
ToolResult run(const AgentContext& ctx, const ToolCall& tc);

}  // namespace agent::infra::builtin::grep_search

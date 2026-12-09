// builtin/web_search/web_search.h —— 内置网络工具（web_search：搜索 + 抓取网页）
// 引擎清单与调用规则全部来自配置（agent.tool.web.*），本模块不含任何写死的引擎。
#pragma once

#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"

namespace agent::infra::builtin::web_search {

/// 内置网络工具的 ToolDef（进程级基线，所有 session 共享）。
std::vector<ToolDef> defs();

/// 统一执行入口：按 tc.name 派发。未知工具名返回 ok=false。
ToolResult run(const AgentContext& ctx, const ToolCall& tc);

}  // namespace agent::infra::builtin::web_search

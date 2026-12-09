// builtin/skill/skill.h —— 内置技能工具（skill）：按名字加载 SKILL.md 全文
#pragma once

#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"

namespace agent::infra::builtin::skill {

/// 内置 skill 工具的 ToolDef（进程级基线，所有 session 共享）。
std::vector<ToolDef> defs();

/// 统一执行入口：按 tc.name 派发。未知工具名返回 ok=false。
ToolResult run(const AgentContext& ctx, const ToolCall& tc);

}  // namespace agent::infra::skill_tools

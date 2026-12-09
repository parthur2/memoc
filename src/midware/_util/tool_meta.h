// tool_meta.h —— 工具元信息（进程级定义表 + 入参取值）：卡头摘要 / 悬浮正文的唯一口径。
#pragma once

#include <string>
#include <unordered_map>

#include "agent/infra/entity/tool_def.h"

namespace midware {

// 工具定义表（名字 → 定义）。
using ToolDefMap = std::unordered_map<std::string, agent::infra::ToolDef>;

// 进程级工具定义表（含产品层注册的调度工具；每次调用现取，避免注册时机早于首次取表）。
ToolDefMap builtinToolDefs();

// 卡头摘要值：工具入参里取工具自己声明的 target_path 字段。
// 参数：defs = 工具定义表；tool_name = 工具名；tool_input = 入参 JSON。
// 返回：命中的值；工具未登记 / 字段未命中 ⇒ 空串。
std::string toolTargetValue(const ToolDefMap& defs, const std::string& tool_name,
                             const std::string& tool_input);

// 悬浮正文值：工具入参里取工具自己声明的 note_path 字段（调度工具 = 任务书）。
// 参数：defs = 工具定义表；tool_name = 工具名；tool_input = 入参 JSON。
// 返回：命中的值；工具未登记 / 字段未命中 ⇒ 空串。
std::string toolNoteValue(const ToolDefMap& defs, const std::string& tool_name,
                          const std::string& tool_input);

// 本工具会不会派生子 Agent（工具自己在 ToolDef 里声明 spawns_subagent）。
// 参数：defs = 工具定义表；tool_name = 工具名。返回：true = 它的出参里的 subid/subids 是它派生的。
bool toolSpawnsSubagent(const ToolDefMap& defs, const std::string& tool_name);

}  // namespace midware

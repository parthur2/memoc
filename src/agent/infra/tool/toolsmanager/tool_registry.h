// tool/toolsmanager/tool_registry.h —— 进程级工具注册表：工具名 → 定义 + 执行器。
#pragma once

#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"

namespace agent::infra::tool_registry {

// 工具执行器签名：拿会话上下文与一次调用，返回执行结果。
using Executor = ToolResult (*)(const AgentContext&, const ToolCall&);

// 注册表里的一条：工具定义 + 它的执行器（exec 为空 = 只有定义没有实现）。
struct Entry {
    ToolDef def;
    Executor exec = nullptr;
    // true = 内置工具（进程级基线，执行不受会话成员资格限制）；
    // false = 产品层注册的工具（子 Agent 调度等）⇒ 必须属于本会话才允许执行（防递归第一道闸）。
    bool builtin = false;
};

// 取全部注册（副本；调用方拿到的列表与内部状态解耦）。
std::vector<Entry> all();

// 按名字查一条；命中返回 true 并写 *out（未命中不改）。
bool find(const std::string& name, Entry* out);

// 追加或合并一条（同名合并：def 非空则覆盖定义，exec 非空则覆盖执行器）。
void upsert(const ToolDef& def, Executor exec);

}  // namespace agent::infra::tool_registry

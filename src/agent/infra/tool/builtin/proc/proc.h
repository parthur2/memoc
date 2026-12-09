// builtin/proc/proc.h —— 内置子程序工具（proc_run / proc_kill / proc_status / proc_list）
// 底层复用 utils/process 的 proc::Start（Job 统一管理 + 管道 + 监控线程），
// 本模块只做「工具语义」：参数解析、等待/超时、输出收集、进程列表归一。
#pragma once

#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/defaults.h"
#include "infra/entity/proc_info.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"

namespace agent::infra::builtin::proc {

// 4 个子程序工具的 ToolDef（进程级基线，所有 session 共享）。
std::vector<ToolDef> defs();

// 统一执行入口：按 tc.name 派发。未知工具名返回 ok=false。
ToolResult run(const AgentContext& ctx, const ToolCall& tc);

// builtin shell 工具的底层实现：走同一套 proc::Start 通道（Job 保护 + 后台抽管）。
// 语义：同步等结束、捕获 stdout+stderr、退出码非 0 视为失败。
// timeout_ms：等待上限（<=0 = 无限等，默认 60 秒）。超时**终止该命令及其所有子进程**。
ToolResult runShell(const AgentContext& ctx, const std::string& cmd,
                     long long timeout_ms = kShellDefaultTimeoutMs);

// 收集 tag 对应会话里仍在运行的子程序（供 prompt 的 processlist_block 渲染）。
std::vector<ProcInfo> collectRunning(const std::string& tag);

// 进程工具总开关：关闭后所有 proc_* 工具不可用（由 yaml/配置驱动）。
bool enabled();

}  // namespace agent::infra::proc_tools

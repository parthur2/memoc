// product/subagent/sub_agent_history.h —— 从 roundlist 解析整轮工具调用
// LLM 无状态:每轮都要重发历史 ⇒ 子 Agent 的历史由它自己的轮次行拼出来。
#pragma once

#include <string>
#include <vector>

#include "infra/entity/tool_call.h"

namespace agent::product::subagent {

// 解析整轮工具调用 JSON 数组(roundlist.toolcalls)→ 工具调用列表。
// 参数:tool_calls_json = 整轮工具调用 JSON 原文(空串 = 无工具调用)。
std::vector<agent::infra::ToolCall> parseToolCalls(const std::string& tool_calls_json);

}  // namespace agent::product::subagent

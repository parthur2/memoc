// tool/toolsmanager/tool_prompt.h —— 工具相关的 system prompt 渲染（toolsmanager 唯一出口）。
// 只拼「调用方式 + 通用规约 + 注意事项」；工具的描述与参数说明在原生 tools 结构里，不在这里重复。
#pragma once

#include <string>

#include "infra/entity/prompt_types.h"

namespace agent::infra::tool_prompt {

// {tools}：调用方式 + 通用规约 + 本次真下发工具的注意事项。
std::string renderToolPrompt(const PromptInput& in);

// {processlist_block}：当前会话正在运行的子程序列表（无运行中程序 → 整段隐藏）。
std::string renderProcessList(const PromptInput& in);

// {agentlist_block}：可派的 Agent 清单（标出哪些可作子 Agent）。
std::string renderAgentList(const PromptInput& in);

// {msg_agentlist}：本会话已派出的子 Agent 清单（含未完成的）。
std::string renderMsgAgentList(const PromptInput& in);

// {subagent_block}：还在跑的子 Agent。
std::string renderSubAgentList(const PromptInput& in);

}  // namespace agent::infra::tool_prompt

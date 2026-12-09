// product/prompt/prompt.h —— prompt 组装业务(系统提示 + 历史裁剪 + 工具注入)
// 新架构:build 接 prompts / title_prompt 参数,由 Session 注入。
//   - prompts: agent/*.yaml 里的 prompt 段,按序追加到 system message
//   - title_prompt: 自动标题指令(对话无标题时注入)
#pragma once

#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/message.h"
#include "infra/entity/request.h"
#include "infra/entity/tool_def.h"

namespace agent::product {

class Prompt {
public:
    // 组装完整 LLM 请求
    //   prompts:      agent YAML 里的 prompt 段(midware 装配期由 Session.setAgentPrompts 注入)
    //   title_prompt: 自动标题指令(对话无标题时由 Session.setTitlePrompt 注入)
    agent::infra::Request build(const agent::infra::AgentContext& ctx,
                                const std::vector<agent::infra::Message>& history,
                                const std::vector<agent::infra::ToolDef>& tools,
                                const std::vector<std::string>& prompts = {},
                                const std::string& title_prompt = "");

public:
    Prompt() = default;
};

}  // namespace agent::product

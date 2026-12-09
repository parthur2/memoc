// prompt/prompt.h —— prompt 拼接模块（分类 + 追加）
#pragma once
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "infra/entity/prompt_types.h"

namespace agent {

// 渲染数据结构下沉到 infra/entity/prompt_types.h（namespace agent::infra），
// 此处导出别名，保持 agent::PromptInput 等历史引用可用。
using infra::PromptInput;
using infra::PromptStep;

// prompt 拼接器：agent 专用可多段追加；system = agent专用 + 通用 + tool专用
class PromptBuilder {
public:
    // 追加一段 agent 专用 prompt（来自 agent/*.yaml；可多次调用，按追加顺序拼接）
    void addAgentPrompt(const std::string& text);
    const std::vector<std::string>& agentPrompts() const { return agent_; }

    // 组合 system prompt（agent 专用在前，通用与 tool 专用在后）
    std::string buildSystem(const PromptInput& in) const;
    // 组合 user prompt（closing 轮请求总结；正常轮含 guard 警告置顶/任务/进度/截断/历史）
    std::string buildUser(const PromptInput& in) const;

private:
    std::vector<std::string> agent_;   // agent 专用 prompt 段
};

}  // namespace agent

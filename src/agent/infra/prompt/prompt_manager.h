// infra/prompt/prompt_manager.h —— PromptManager
#pragma once

#include <string>
#include <vector>

#include "infra/prompt/prompt.h"
#include "infra/entity/message.h"

namespace agent::infra {

class PromptManager {
public:
    PromptManager() = default;
    ~PromptManager() = default;
    PromptManager(const PromptManager&) = delete;
    PromptManager& operator=(const PromptManager&) = delete;

    static PromptManager& instance();

    // 渲染 system prompt：agent/*.yaml 的 prompt 段（按序）+ 通用段 + tool 段
    //   in:           渲染输入（工具清单 / 轮数 / 模型名 等）
    //   agent_prompts: agent YAML 里的 prompt 段，按追加顺序拼接
    std::string buildSystem(const PromptInput& in,
                            const std::vector<std::string>& agent_prompts) const;

    // messages → 上下文文本（"[role]\n内容\n\n" 分段；跳过 system；**不截断**）。
    // 落库用：roundlist.usermsg（未压缩）与 roundlist.compressed_ctx（压缩后）共用这一份口径。
    std::string buildContextText(const std::vector<Message>& msgs) const;
};

}  // namespace agent::infra

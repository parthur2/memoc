// infra/prompt/prompt_manager.cpp —— PromptManager 实现
#include "infra/prompt/prompt_manager.h"

#include "infra/prompt/message_text.h"

namespace agent::infra {

PromptManager& PromptManager::instance() {
    static PromptManager s;
    return s;
}

std::string PromptManager::buildSystem(const PromptInput& in,
                                       const std::vector<std::string>& agent_prompts) const {
    PromptBuilder builder;
    for (const auto& p : agent_prompts) builder.addAgentPrompt(p);
    return builder.buildSystem(in);
}

std::string PromptManager::buildContextText(const std::vector<Message>& msgs) const {
    return agent::infra::buildContextText(msgs);
}

}  // namespace agent::infra

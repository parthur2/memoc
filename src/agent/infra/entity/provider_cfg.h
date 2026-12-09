// infra/entity/provider_cfg.h —— Provider 配置(OpenAI 兼容 / Ollama / 自定义)
#pragma once

#include <string>

namespace agent::infra {

struct ProviderCfg {
    std::string name;          // provider 名
    std::string base_url;      // base url(OpenAI 兼容:https://api.openai.com/v1)
    std::string api_key;       // API key(本地 provider 可空)
    std::string default_model; // 默认模型
    int         timeout_ms = 60000;
};

}  // namespace agent::infra
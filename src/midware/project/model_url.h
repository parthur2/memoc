// midware/model_url.h —— 聊天端点 URL → models 端点 URL 的推断（纯函数，header-only）
// 🔴 规则逐字对齐 uipc/model_cmd.h 的 llm_fetch_models 与 memochat bridge.rs::models_endpoint。
#pragma once

#include <string>

namespace midware {

// 入参 endpoint = **完整聊天端点 URL**（base_url + 端点路径），不是 base_url。
    // 1. 含 /v1/ → 截到 /v1 之后拼 /models
inline std::string modelsEndpointOf(const std::string& endpoint) {
    const auto v1 = endpoint.find("/v1/");
    if (v1 != std::string::npos) return endpoint.substr(0, v1 + 3) + "/models";

    const auto v3 = endpoint.find("/v3/");
    if (v3 != std::string::npos) return endpoint.substr(0, v3 + 3) + "/models";

    const auto cc = endpoint.rfind("/chat/completions");
    if (cc != std::string::npos) {
        std::string base = endpoint.substr(0, cc);
        while (!base.empty() && base.back() == '/') base.pop_back();
        return base + "/v1/models";
    }

    const auto slash = endpoint.rfind('/');
    std::string base = (slash == std::string::npos) ? endpoint : endpoint.substr(0, slash);
    while (!base.empty() && base.back() == '/') base.pop_back();
    return base + "/models";
}

} // namespace midware

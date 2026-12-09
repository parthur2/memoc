// infra/llm/tool_protocol.h —— 模型名 → 工具调用输出格式（**兼容层**；真源见 model_profile/）。
#pragma once

#include "infra/llm/model_profile/model_profile.h"

#include <string_view>

namespace agent::infra::llm {

// 模型名 → 协议。转发到模型档案（登记表见 model_profile/profile_registry.h）。
inline ToolCallProtocol toolCallProtocolFor(std::string_view model) {
    return modelProfileFor(model).tool_protocol;
}

inline const char* toolProtocolKey(ToolCallProtocol p) {
    return p == ToolCallProtocol::JsonCompat ? "json" : "xml";
}

}  // namespace agent::infra::llm

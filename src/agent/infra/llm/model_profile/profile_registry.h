// infra/llm/model_profile/profile_registry.h —— 模型行为档案登记表（**纯数据**，无逻辑）。
// 加模型 = 加一行；匹配按「匹配子串长度」降序 ⇒ 版本粒度（mimo-v2.6 胜过 mimo）天然支持。
#pragma once

#include "infra/llm/model_profile/model_profile.h"

#include <cstddef>

namespace agent::infra::llm {

// 登记表的一行。
struct ProfileRow {
    const char* match;            // 模型名子串（大小写不敏感）
    ToolCallProtocol protocol;    // 正文工具调用协议
    bool native_tools;            // 是否下发原生 tools 数组
    const char* note;             // 依据（诊断用）
};

// 登记表（**顺序即优先级**：更长的匹配子串排在前面）。
inline constexpr ProfileRow kProfileRows[] = {
    {"minimax",   ToolCallProtocol::JsonCompat,   true, "minimax 系原生 tool_calls 即 JSON"},
    {"mimo-v2.6", ToolCallProtocol::JsonCompat,   true, "mimo v2.6（含 flash）：正文改 JSON，与原生通道同形"},
    {"mimo",      ToolCallProtocol::JsonCompat,   true, "mimo 兜底行（不带版本号）"},
    {"deepseek",  ToolCallProtocol::XmlToolCall,  true, "deepseek 系走 XML 正文协议稳定"},
    {"qwen",      ToolCallProtocol::XmlToolCall,  true, "qwen 系显式登记，防默认漂移"},
};

inline constexpr std::size_t kProfileRowCount = sizeof(kProfileRows) / sizeof(kProfileRows[0]);

// 未命中任何登记行时的默认档案（保守：XML + 下发原生 tools）。
inline constexpr ToolCallProtocol kDefaultProtocol = ToolCallProtocol::XmlToolCall;
inline constexpr bool kDefaultNativeTools = true;

}  // namespace agent::infra::llm

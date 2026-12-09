// infra/llm/model_profile/model_profile.h —— 按模型登记的 LLM 行为档案（唯一真源）。
// 档案 = 纯数据登记行（profile_registry.h）+ 最长子串优先的匹配（model_profile.cpp）。
// 预留扩展位（本轮不接逻辑）：section 形态 / trim_think / max_output_bytes / retry_budget。
#pragma once

#include <string>
#include <string_view>

namespace agent::infra::llm {

// 模型正文里的工具调用协议形态。
enum class ToolCallProtocol {
    XmlToolCall,   // <tool_call><function=名>…</function></tool_call>
    JsonCompat,    // {"name":…,"arguments":{…}}
};

// 一个模型的行为档案：命中哪一行登记 + 该模型的行为开关。
struct ModelProfile {
    std::string matched;                  // 命中的登记键（诊断日志用；空 = 走默认档案）
    ToolCallProtocol tool_protocol = ToolCallProtocol::XmlToolCall;  // 正文工具调用协议
    bool native_tools = true;             // 请求体是否下发原生 tools 数组
};

// 查某个模型的档案：按「匹配子串长度」降序命中（版本粒度天然支持），未命中返回默认档案。
// 参数：model = 模型名（大小写不敏感）。返回：档案副本（无共享可变状态，线程安全）。
ModelProfile modelProfileFor(std::string_view model);

}  // namespace agent::infra::llm

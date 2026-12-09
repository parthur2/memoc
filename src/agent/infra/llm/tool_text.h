// infra/llm/tool_text.h —— 正文协议文本 → 工具调用（prompt 引导的 JSON/XML 协议）
// 模型并不总是用 SSE 原生 tool_calls 字段，而 prompt 教它把调用写在正文里；
// 只认原生字段 ⇒ 模型写的调用没人执行（表现为「什么都没干就宣布完成」）。
#pragma once

#include <string>
#include <vector>

#include "infra/entity/tool_call.h"
#include "infra/llm/tool_protocol.h"

namespace agent::infra::llm {

// 从助手正文里解析工具调用（JSON/XML 双兼容，协议由 model 决定）。
// content: 正文原文；model: 实际模型名；解析不出返回空列表（不抛异常）。
std::vector<ToolCall> parseToolCallsFromText(const std::string& content,
                                              const std::string& model);

// 按**指定协议**解析正文里的工具调用（不按模型名猜）。
// 参数：content = 正文原文；proto = 首选协议（首选扫不出时自动回退另一种）。
// 用途：参数修复链路要读正文兜底，但那里拿不到模型名 ⇒ 不能用上面的按名入口。
std::vector<ToolCall> parseToolCallsWithProtocol(const std::string& content,
                                                  ToolCallProtocol proto);

// 剥掉正文里的工具协议文本，只留人读正文（没解析出协议时原样返回）。
std::string stripToolCallText(const std::string& content, const std::string& model);

}  // namespace agent::infra::llm

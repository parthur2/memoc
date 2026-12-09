// infra/entity/tool_call.h —— 工具调用记录(LLM 返回 + 执行结果)
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace agent::infra {

struct ToolCall {
    std::string id;              // LLM 分配的 tool_call.id
    // 🔴 本地生成的短唯一标签（去重键）：实时事件与 toolcalls 落库用**同一个**标签
    //    ⇒ 前端按标签去重（一次工具调用只出一张卡）。执行前生成，不依赖任何落库回包。
    std::string label;
    std::string name;            // tool 名(builtin / mcp_xxx)
    std::string arguments_json;  // 原始 JSON 字符串(流式拼接)
    int         index       = -1;  // OpenAI 流式 tool_calls[].index(分片归并键;-1 = 无)
    long long    duration_ms = 0;
    bool         ok           = true;
    std::string  result;        // 执行结果原文(成功时)
    std::string  error;         // 错误文本(失败时)
    // 工具层给「发给 LLM 的信封」用的结构化元信息(键值对,保序);不进落库 output。
    std::vector<std::pair<std::string, std::string>> meta;
};

}  // namespace agent::infra
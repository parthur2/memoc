// infra/llm/tool_arg_repair.h —— 工具调用参数的回喂前校验与修复（header-only）。
// 服务端会截断原生 tool_calls 的 arguments 流 ⇒ 拼出来的不是合法 JSON ⇒ 回喂即 400。
// 修复顺序：原生合法 → 正文协议那份（完整）兜底 → 置空参 `{}`。
#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "infra/entity/message.h"
#include "infra/entity/tool_call.h"
#include "infra/llm/tool_text.h"
#include "support/json_mini.h"

namespace agent::infra::llm {

// 一次参数修复的结果（用于日志/诊断）。
struct ToolArgRepair {
    int repaired = 0;      // 实际被修复的 tool_call 数
    int from_text = 0;     // 其中「用正文协议兜底」的
    int to_empty = 0;      // 其中「置空参数」的
};

// 参数是不是可用的工具入参：必须是合法 JSON 对象。
// 空串 = 无参调用（交工具自己判必填项）；解析成字符串/数组/数字同样不可用
// （历史重建链路会把非法参数二次转义成合法 JSON 字符串，看着合法其实不是对象）。
inline bool isUsableToolArgs(const std::string& arguments_json) {
    if (arguments_json.empty()) return true;
    try {
        json_mini::Value v = json_mini::parse(arguments_json);
        return v.isObject();
    } catch (...) {
        return false;
    }
}

// 在正文里找同名工具的第 ordinal 个调用，取其参数（正文协议那份通常是完整的）。
// 参数：content = 助手正文；tool_name = 工具名；ordinal = 同名调用里的第几个（0 起）。
// 返回：找到返回参数 JSON 原文；没找到返回空串。
inline std::string findTextProtocolArgs(const std::string& content,
                                        const std::string& tool_name,
                                        int ordinal) {
    if (content.empty() || tool_name.empty()) return std::string();
    const ToolCallProtocol protos[2] = {ToolCallProtocol::XmlToolCall,
                                         ToolCallProtocol::JsonCompat};
    for (int pass = 0; pass < 2; ++pass) {
        const std::vector<ToolCall> calls = parseToolCallsWithProtocol(content, protos[pass]);
        int seen = 0;
        for (const auto& tc : calls) {
            if (tc.name != tool_name) continue;
            if (seen == ordinal) {
                if (isUsableToolArgs(tc.arguments_json)) return tc.arguments_json;
                return std::string();
            }
            ++seen;
        }
        if (seen > 0) return std::string();
    }
    return std::string();
}

// 修复一批工具调用的参数（就地改 arguments_json）。
// 参数：calls = 本轮工具调用；content = 本轮助手正文（兜底来源）。
// 返回：修复统计。
inline ToolArgRepair repairToolCallArgs(std::vector<ToolCall>* calls,
                                        const std::string& content) {
    ToolArgRepair st;
    if (!calls) return st;
    std::vector<std::string> names;
    std::vector<int> ordinals;
    for (const auto& tc : *calls) {
        int n = 0;
        for (const auto& prev : names) {
            if (prev == tc.name) ++n;
        }
        names.push_back(tc.name);
        ordinals.push_back(n);
    }
    for (size_t i = 0; i < calls->size(); ++i) {
        auto& tc = (*calls)[i];
        if (isUsableToolArgs(tc.arguments_json)) continue;
        const std::string from_text = findTextProtocolArgs(content, tc.name, ordinals[i]);
        if (!from_text.empty()) {
            tc.arguments_json = from_text;
            ++st.repaired;
            ++st.from_text;
            continue;
        }
        tc.arguments_json = "{}";
        ++st.repaired;
        ++st.to_empty;
    }
    return st;
}

// 剥掉历史里参数非法的 assistant.tool_call（**连带剥掉孤儿 tool 消息**：服务端要求每个 tool
// 消息都有对应的 tool_call，否则报 "tool result's tool id not found" ⇒ 只剥一半照样被拒）。
// 参数：messages = 本轮要发的消息列表（就地改）。返回：被剥掉的 tool_call 数。
inline int stripInvalidToolCalls(std::vector<Message>* messages) {
    if (!messages) return 0;
    std::vector<std::string> dropped_ids;
    int stripped = 0;
    for (auto& m : *messages) {
        if (m.role != MessageRole::Assistant || m.tool_calls.empty()) continue;
        std::vector<ToolCall> keep;
        for (const auto& tc : m.tool_calls) {
            if (isUsableToolArgs(tc.arguments_json)) {
                keep.push_back(tc);
            } else {
                ++stripped;
                if (!tc.id.empty()) dropped_ids.push_back(tc.id);
            }
        }
        if (keep.size() != m.tool_calls.size()) m.tool_calls = std::move(keep);
    }
    if (dropped_ids.empty()) return stripped;
    std::vector<Message> kept;
    kept.reserve(messages->size());
    for (const auto& m : *messages) {
        if (m.role == MessageRole::Tool &&
            std::find(dropped_ids.begin(), dropped_ids.end(), m.tool_call_id) !=
                dropped_ids.end()) {
            continue;
        }
        kept.push_back(m);
    }
    messages->swap(kept);
    return stripped;
}

}  // namespace agent::infra::llm

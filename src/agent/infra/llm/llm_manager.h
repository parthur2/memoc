// infra/llm/llm_manager.h —— LlmManager 模块入口(多 provider inline 实现)
#pragma once

#include <cstdio>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/llm_retry_policy.h"
#include "infra/entity/message.h"
#include "infra/entity/request.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/chunk.h"  // LlmChunk 在 entity 层(product 可用,共用变更)
#include "infra/llm/llm_types.h"  // 向后兼容 shim(实际定义在 entity/chunk.h)
#include "infra/llm/tool_arg_repair.h"  // ToolArgRepair + 参数修复实现
#include "support/json_mini.h"

namespace agent::infra {

namespace llm_detail {

// JSON 字符串转义
inline std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if ((unsigned char)c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned char)c);
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

}  // namespace llm_detail

class LlmManager {
public:
    using StreamCallback = std::function<void(const LlmChunk&)>;

    LlmManager() = default;
    ~LlmManager() = default;
    LlmManager(const LlmManager&) = delete;
    LlmManager& operator=(const LlmManager&) = delete;

    static LlmManager& instance();

    void streamChat(const AgentContext& ctx,
                    const Request& req,
                    StreamCallback cb,
                    std::string* err);

    std::string callOnce(const AgentContext& ctx,
                         const Request& req,
                         std::string* err);

    // 工具调用日志：写 llm_tool.jsonl 一行。
    // product 层不能直接 include infra/llm/llm_log.h（边界规则），
    // 所以经 Infra 总入口转发到这里。
    // ctx/round/index: 会话、轮次、序号；tc: 工具调用（名称/参数/结果/错误/成败/耗时）；
    // start_ms: 本次执行的起始毫秒时间戳。
    void logToolCall(const AgentContext& ctx, int round, int index,
                     const ToolCall& tc, long long start_ms);

    // 正文协议文本 → 工具调用：原生 SSE tool_calls 字段为空时的兜底
    // （prompt 引导模型把调用写在正文里，minimax 系=JSON / 其余=XML）。
    // content: 助手正文原文；解析不出返回空列表。
    std::vector<ToolCall> parseTextToolCalls(const AgentContext& ctx,
                                              const std::string& content);

    // 剥掉正文里的工具协议文本，只留人读正文（没协议时原样返回）。
    std::string stripTextToolCalls(const AgentContext& ctx, const std::string& content);

    // 回喂前**校验并修复**工具调用参数（防止把非法 JSON 发给服务端）。
    // 🔴 背景：服务端会截断原生 tool_calls 的 arguments 流（长字符串参数值处停发），
    //    本地不校验就回喂 ⇒ 服务端 400「Invalid request parameters」。
    //    修复顺序：原生合法 → 用正文协议那份（完整）兜底 → 置空参 `{}`。
    // calls: 本轮工具调用（就地改 arguments_json）；content: 本轮助手正文（兜底来源）。
    // 返回：修复统计（repaired / from_text / to_empty）。
    llm::ToolArgRepair repairToolCallArgs(const AgentContext& ctx,
                                           std::vector<ToolCall>* calls,
                                           const std::string& content);

    // 剥掉请求体里**参数非法**的 assistant.tool_call（tool 结果消息保留）。
    // 用途：服务端 400「Invalid request parameters」时，剥掉后重发同一轮就不会再被拒。
    // messages: 本轮要发的消息列表（就地改）。返回：被剥掉的 tool_call 数。
    int stripInvalidToolCalls(std::vector<Message>* messages);

    // 这条服务端错误是不是**请求格式类**（可修复：剥掉坏 tool_call 后重发有意义）。
    // 参数：err = 服务端错误文案。返回 true = 格式类。
    static bool isRequestFormatError(const std::string& err);

    // 错误原文 → **原因分类**（超时 / 4xx / 5xx / 网络 / 配置 / 错误）。
    // product 层不能直接 include infra/llm/llm_error_cause.h（边界规则），所以经这里转发。
    // err: 错误原文（HTTP 4xx/5xx 文案 / 超时文案 / 流内服务端错误文案）。
    static std::string classifyErrorCause(const std::string& err);

    // LLM 调用失败后的处置策略（语义分类 + 两级预算 + 退避 + 文案）。
    // product 层不能直接 include infra/llm/llm_error_policy.h（边界规则），所以经这里转发。
    // policy: 重试预算；err: 本次调用的错误文案；retries_in_round: 本轮已重试次数。
    static bool shouldRetryLlm(const LlmRetryPolicy& policy, std::string_view err, int retries_in_round);

    // 消息级预算是否已超限（已用满 ⇒ 中断当前 agent 会话）。
    static bool llmMsgBudgetExceeded(const LlmRetryPolicy& policy, int retries_in_round);

    // 第 n 次重试前该等多久（毫秒）：base * n（第一次 5s、第二次 10s、第三次 15s）。
    static long long llmRetryBackoffMs(int retry_index, long long base_ms);

    // 消息级预算超限的中断文案（用户看到的就是这条）。
    static std::string llmRetryBudgetExceededText(int limit, int used);

    // 工具结果 → 发给 LLM 的那条 tool 消息（信封形态：轮号 + 本轮序号 + 工具名 + 参数
    // + 状态 + 耗时 + 原文；失败时给可执行的下一步）。
    // product 层不能直接 include infra/llm/tool_envelope.h（边界规则），所以经这里转发。
    // tc: 工具调用；round_no: 会话累计轮号；seq: 本轮内序号（1 起）；total: 本轮工具总数。
    // 🔴 只改**发给 LLM 的这份**；落库的 toolcalls.output 仍是干净原文。
    Message buildToolMessage(const AgentContext& ctx, const ToolCall& tc,
                              int round_no, int seq, int total);
};

}  // namespace agent::infra
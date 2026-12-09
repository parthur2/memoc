// infra/llm/llm_log.h —— LLM 日志落盘（按参考格式写 6 个文件）
// 格式真源 = build/debug/logs：llm_request/llm_trace/llm_response/llm_tool 四个
// .jsonl 每行一个 JSON 对象；llm_content/llm_msg 两个 .log 是分段文本块。
#pragma once

#include <string>

#include "infra/entity/context.h"

namespace agent::infra::llm_log {

// 一次 LLM 交换的完整信息（llm_request / llm_trace / llm_content 三处共用）。
struct Exchange {
    int         round = 0;            // 轮次序号
    std::string url;                  // 实际请求地址
    std::string model;                // 实际请求模型名
    bool        ok = false;           // 本次交换是否成功
    int         http_status = 0;      // HTTP 状态码
    long long   latency_ms = 0;       // 整次请求耗时
    long long   first_token_ms = -1;  // 首 token 耗时（-1 = 没等到）
    std::string request_prompt;        // 渲染后的 system prompt
    std::string request_body;          // 实际发出的请求体
    std::string response_body;         // 响应原文（流式 = 累积的 SSE 原文）
    std::string response_stream_raw;   // SSE 原文累积
    std::string response_meta;         // usage / finish_reason 固化后的 JSON
    std::string parsed_content;        // 人读正文
    std::string parsed_think;          // 思考文本
    std::string parsed_toolcalls;      // 工具调用渲染文本
    std::string error;                 // 失败原因（空 = 无错）
};

// 请求发起：写 llm_request(phase=request) + llm_msg 请求消息块。
// ex: 本次交换的描述（url/model/request_body/request_prompt 必填）。
void appendRequest(const AgentContext& ctx, const Exchange& ex);

// 一条响应事件：写 llm_response 一行。
// ctx: 会话上下文（决定落盘路径）；round/index: 轮次与事件序号；
// type: 事件类型（other/think/content/tool_call）；text: 事件文本；tps: 每秒 token 数。
void appendResponseEvent(const AgentContext& ctx, int round, int index,
                          const std::string& type, const std::string& text, double tps);

// 交换收口：写 llm_request(phase=result) + llm_trace 完整一行 + llm_content 分段块。
// ex: 本次交换的最终描述（含耗时、解析结果）。
void appendExchange(const AgentContext& ctx, const Exchange& ex);

// 一次工具调用：写 llm_tool 一行（失败时 error 单列成字段，output 留空）。
struct ToolCallLog {
    std::string action;            // 工具名
    std::string params;            // 参数 JSON 原文（落盘时拆成参数值数组）
    std::string output;            // 结果原文
    std::string error;             // 错误原文（空 = 无错）
    bool        ok = true;         // 是否成功
    long long   duration_ms = 0;   // 执行耗时
    long long   start_ms = 0;      // 起始毫秒时间戳
};

// ctx/round/index: 会话、轮次、序号；t: 本次工具调用的内容。
void appendToolCall(const AgentContext& ctx, int round, int index, const ToolCallLog& t);

}  // namespace agent::infra::llm_log

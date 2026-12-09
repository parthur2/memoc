// infra/llm/llm_error_policy.h —— LLM 调用失败后的处置策略（分类 / 预算 / 退避 / 文案）
#pragma once

#include <string>
#include <string_view>

#include "infra/entity/llm_retry_policy.h"

namespace agent::infra {

// 🔴 **为什么错误处置要单独一个文件**（2026-10-28 MiMo 真 LLM 实测）：
//   服务端在**流里**报错时 HTTP 状态仍是 200（llama.cpp 的上下文超限就是
//   `data: {"error":{"code":500,"message":"Context size has been exceeded."}}`），
//   所以 postStream 给的 err 是空的 ⇒ 必须把流里的错误**提出来**，
//   否则这一轮以「content 空 / tool_calls 空」收尾，看起来像「模型什么都没干」。
//   文案要带模型名：同一个错误在不同模型下的处置完全不同（上下文超限要调大
//   context window 或调小 max_output，鉴权失败要换 key）。
//
// 🔴 **流内 error 不等于「永久拒绝」**（2026-10-28 MiMo 真 LLM 实测）：
//   MiMo（网关 Server: MiFE）在**上游模型服务真的挂了一下**时，
//   同样返回 HTTP 200 + 流内 `{"error":{"message":"Upstream Response Error"}}`。
//   那种是**瞬时**的 ⇒ 原样重发就成功（实测连测 37/37 通过，
//   失败那次只跑 654ms 就被上游拒了）。
//   ⇒ 必须按**语义**分类（llm_error_classify.h），不能一律当「明确拒绝」。
//   （原判据见 llm_error_classify.h 头注释：把两类错误混为一谈，
//     导致 MiMo 偶发上游抖动时整个子 Agent 直接判失败。）
//
// 🔴 **两级预算**（2026-10-28 用户要求）：
//   ① 轮内：同一 round 最多重试 N 次（默认 3 ⇒ 最多发 4 次请求）；
//   ② 消息级：同一 msg_id 跨轮累计最多 M 次（默认 20）⇒ 超了**中断当前 agent 会话**。
//   退避 = base * 第几次（5s / 10s / 15s …），基数见 LlmRetryPolicy::backoff_base_ms。

// 第 n 次重试前该等多久（毫秒）：base * n（第一次 5s、第二次 10s、第三次 15s）。
// 参数：retry_index = 第几次重试（1 起）；base_ms = 退避基数（<=0 = 不等待）。
long long llmRetryBackoffMs(int retry_index, long long base_ms);

// 消息级预算是否已超限（已用满 ⇒ 中断当前 agent 会话）。
// 参数：policy = 预算；retries_in_round = 本轮已重试次数。
bool llmMsgBudgetExceeded(const LlmRetryPolicy& policy, int retries_in_round);

// 这条错误该不该**原样重发**（语义分类 + 两级预算判定）。
// 参数：policy = 预算；err = 本次调用的错误文案；retries_in_round = 本轮已重试次数。
// 返回：true = 该重试；false = 不该重试（永久拒绝 / 轮级用尽 / 消息级预算超限）。
bool shouldRetryLlm(const LlmRetryPolicy& policy, std::string_view err, int retries_in_round);

// 服务端错误文案（带分类前缀 + 模型名）。
// 参数：model = 模型名；server_msg = 服务端原文。返回带前缀的完整文案。
std::string llmErrorText(const std::string& model, const std::string& server_msg);

// 消息级预算超限的中断文案（用户看到的就是这条）。
// 参数：limit = 上限；used = 已用次数。返回中文文案。
std::string llmRetryBudgetExceededText(int limit, int used);

}  // namespace agent::infra

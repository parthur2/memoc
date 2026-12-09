// product/round/round_exec.h —— Round 单轮执行:共享状态 + 跨文件入口(round*.cpp 内部共用)。
#pragma once

#include <chrono>
#include <string>
#include <vector>

#include "infra/entity/chunk.h"
#include "infra/entity/context.h"
#include "infra/entity/message.h"
#include "infra/entity/request.h"
#include "infra/entity/round.h"
#include "infra/entity/tool_call.h"
#include "internal/internal.h"
#include "product/event/agent_event.h"
#include "product/event/agent_event_bus.h"
#include "product/round/round_usage.h"

namespace agent::product {
namespace rounddetail {

// 本轮的 chunk 累加状态(chunk_index / token 估算 / 计时点)。
// thread_local:每个线程一份,避免并发会话互相污染计数。
struct ChunkEmitState {
    int    text_index    = 0;
    int    reason_index  = 0;
    double gen_tokens    = 0;   // 已生成 token 估算(按字符估)
    long long t0_ms      = 0;   // 轮开始时刻
    long long t_first_ms = 0;   // 首个 delta 到达时刻(0 = 还没到)
    long long t_last_ms  = 0;   // 最近一个 delta 到达时刻
};

// 本线程的 chunk 累加状态。
ChunkEmitState& emitState();

// 一轮执行的可变状态:各阶段函数共用同一份。
struct RoundState {
    agent::infra::Request req;               // 本轮发给 LLM 的请求
    std::string raw_ctx_text;                // 压缩前的完整输入上下文(落 usermsg)
    std::string compressed_ctx;              // 压缩后的完整上下文(没压=空)
    std::vector<agent::infra::Message> compressed_messages;  // 压缩后的历史(回填会话)
    agent::internal::compress::Result comp_result;          // 压缩结果(含收发原文)
    size_t hist_prefix = 0;                  // req.messages 里构建期前缀长度
    std::string assistant_text;              // 本轮正文
    std::string assistant_think;             // 本轮思考
    std::vector<agent::infra::ToolCall> tool_calls;  // 本轮工具调用
    roundusage::UsageAcc usage;              // 本轮 token 用量
    bool stopped_by_cancel = false;          // 流式期间命中 cancel
    int  llm_retries = 0;                    // 本轮实际重试次数（口径=重试次数，不含首次请求）
    bool failed = false;                    // 本轮异常收尾(LLM 调用失败 / 连续无完成信号 / guard 中断)
    bool completed = false;                 // 本轮给出了显式完成信号 ⇒ 任务完成
    bool needs_closing = false;             // 本轮判定为异常收尾 ⇒ 下一轮起收尾轮（只交总结 + 摘要）
    std::string error;                      // 本轮错误信息(原始错误文本 / 诊断说明)
    std::chrono::steady_clock::time_point llm_t0;  // 流式开始时刻
    long long llm_t0_ms = 0;                 // 流式开始时刻(ms,算 TTFT)
    long long latency_ms = 0;                // 本轮 LLM 耗时
    long long ttft_ms = 0;                   // 首字延迟
    long long decode_ms = 0;                 // 解码时长
    // 「思考超长」判定的起算时刻(ms)：**只吐思考**的第一片到达时。
    // 🔴 一旦本轮出现正文或工具调用就作废(= 模型在正常干活，不该按思考超时掐)。
    long long think_only_since_ms = 0;       // 只吐思考的起始时刻(0 = 未进入思考段)
    bool think_timeout = false;              // 思考段超时 ⇒ 本轮判空转(可重试)
};
// 事件总线目标:按**事件自己的** ctx.session_id 定位会话的 bus。
// 🔴 不能用「当前 active session」(共享槽 ⇒ 并发会话互相抢，界面串台)。
AgentEventBus& busOf(const agent::infra::AgentContext& ctx);

// 轮次日志落 oplogs(每轮一条起止记录)；level: info | warn | error 写进 oplogs.logtype。
void sinkLog(const agent::infra::AgentContext& ctx, const std::string& msg,
             const std::string& level = "info");

// ---- 发布层(round_publish.cpp)----
void publishChunk(const agent::infra::AgentContext& ctx, const agent::infra::LlmChunk& c,
                  bool last_in_round);
void publishCompressEvent(const agent::infra::AgentContext& ctx, bool compressing);

// ---- 请求/压缩/流式阶段(round_exec.cpp)----
void startRound(const agent::infra::AgentContext& ctx, std::string* err);
void buildRequest(const agent::infra::AgentContext& ctx,
                  const std::vector<agent::infra::Message>& messages_in, RoundState* state,
                  std::string* err);
void applyCompress(const agent::infra::AgentContext& ctx, RoundState* state,
                   long long last_prompt_tokens, long long last_completion_tokens,
                   long long last_msg_tokens);
void streamRound(const agent::infra::AgentContext& ctx, RoundState* state, std::string* err);
void normalizeToolCalls(const agent::infra::AgentContext& ctx, RoundState* state);
// 重发前清掉上一次尝试攒下的正文/思考/工具分片/用量(请求本身不变)。
void resetStreamAcc(RoundState* state);

// ---- 工具/输出阶段(round_tool.cpp)----
void execTools(const agent::infra::AgentContext& ctx, RoundState* state, std::string* err);
void fillRoundOutput(const agent::infra::AgentContext& ctx, RoundState* state,
                     agent::infra::Round* round_out);
void fillMessagesOut(const agent::infra::AgentContext& ctx, RoundState* state,
                     const std::vector<agent::infra::Message>& messages_in,
                     agent::infra::Round* round_out,
                     std::vector<agent::infra::Message>* messages_out);
void logRoundEnd(const agent::infra::AgentContext& ctx, agent::infra::Round* round_out);
void publishRoundEnd(const agent::infra::AgentContext& ctx, agent::infra::Round* round_out);

}  // namespace rounddetail
}  // namespace agent::product

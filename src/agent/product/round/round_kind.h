// product/round/round_kind.h —— LLM chunk 类型 → 业务事件类型的映射(可单测的纯函数)
// 单独成函数的原因:chunk 类型漏处理会落到 AgentEvent 的默认 kind(RoundStart),
// 而 RoundStart 在 midware 侧会清空本轮正文 ⇒ 表现为「助手回复落库为空」。
#pragma once

#include "infra/entity/chunk.h"
#include "product/event/agent_event.h"

namespace agent::product {

// chunk 类型 → 业务事件类型。返回 false = 该 chunk 不产生业务事件。
// Done(流结束)/ Usage(token 消耗,只随 RoundEnd 的 round 数据上行)/ 未知类型 → false。
inline bool chunkEventKind(agent::infra::LlmChunk::Kind k, AgentEventKind* out) {
    if (!out) return false;
    switch (k) {
        case agent::infra::LlmChunk::Kind::ReasoningDelta:
            *out = AgentEventKind::ReasoningDelta;
            return true;
        case agent::infra::LlmChunk::Kind::TextDelta:
            *out = AgentEventKind::TextDelta;
            return true;
        case agent::infra::LlmChunk::Kind::ToolCallDelta:
            *out = AgentEventKind::ToolCallDelta;
            return true;
        case agent::infra::LlmChunk::Kind::ToolCallComplete:
            *out = AgentEventKind::ToolCallStart;
            return true;
        case agent::infra::LlmChunk::Kind::Error:
            *out = AgentEventKind::GuardAbort;
            return true;
        case agent::infra::LlmChunk::Kind::Done:
        case agent::infra::LlmChunk::Kind::Usage:
        default:
            return false;
    }
}

}  // namespace agent::product

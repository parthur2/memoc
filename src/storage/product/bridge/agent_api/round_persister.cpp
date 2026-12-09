// product/bridge/agent_api/round_persister.cpp —— 一轮落库封装
// 实现细节:走 StorageEventSink(event_to_store.yaml 路由),
// 单测可对 persistRound 做 mock + stub,无需关心事件总线订阅。
#include "storage/product/bridge/agent_api/round_persister.h"

#include "storage/product/bridge/event_sink/storage_event.h"
#include "storage/product/bridge/event_sink/storage_event_sink.h"

namespace agent::storage::product::bridge {

namespace {

using bridge::StorageEvent;
using bridge::StorageEventKind;
using bridge::StorageEventSink;

// RoundEnvelope(round 信封)
// Worker-6:不再 hardcode 0;主会话 caller 传 0,子 agent 传 subid
void emitEnvelope(StorageEventSink& sink, const agent::infra::AgentContext& ctx,
                  const RoundSnapshot& snap, int subid, std::string* err) {
        StorageEvent ev;
        ev.kind = StorageEventKind::RoundEnvelope;
        ev.ctx = ctx;
        ev.model_id = ctx.llm.model.empty() ? snap.model_id : ctx.llm.model;
        ev.systemmsg = snap.system_msg;
        ev.usermsg = snap.user_msg;
        ev.subid = subid;
        sink.consume(ev, err);
}

// ReasoningDelta(整段 think)
// ContentDelta(整段 content;流式时调用方应自行分片;这里兜底整段)
void emitAssistantText(StorageEventSink& sink, const agent::infra::AgentContext& ctx,
                       const RoundSnapshot& snap, int subid, std::string* err) {
    if (!snap.assistant.thinking.empty()) {
        StorageEvent ev;
        ev.kind = StorageEventKind::ReasoningDelta;
        ev.ctx = ctx;
        ev.text = snap.assistant.thinking;
        ev.subid = subid;
        sink.consume(ev, err);
    }
    if (!snap.assistant.content.empty()) {
        StorageEvent ev;
        ev.kind = StorageEventKind::ContentDelta;
        ev.ctx = ctx;
        ev.text = snap.assistant.content;
        ev.subid = subid;
        sink.consume(ev, err);
    }
}

// 每个 tool_call:ToolCallReported + ToolResultReported
void emitToolCalls(StorageEventSink& sink, const agent::infra::AgentContext& ctx,
                   const RoundSnapshot& snap, int subid, std::string* err) {
    for (const auto& tc : snap.tool_calls) {
        {
            StorageEvent ev;
            ev.kind = StorageEventKind::ToolCallReported;
            ev.ctx = ctx;
            ev.tool_call_id = tc.id;
            ev.tool_tag = tc.label;
            ev.tool_name = tc.name;
            ev.tool_input = tc.arguments_json;
            ev.subid = subid;
            sink.consume(ev, err);
        }
        {
            StorageEvent ev;
            ev.kind = StorageEventKind::ToolResultReported;
            ev.ctx = ctx;
            ev.tool_call_id = tc.id;
            ev.tool_tag = tc.label;
            ev.tool_name = tc.name;
            ev.tool_input = tc.arguments_json;
            ev.tool_output = tc.result;
            ev.tool_duration_ms = tc.duration_ms;
            ev.tool_ok = tc.ok;
            ev.tool_error = tc.error;
            ev.subid = subid;
            sink.consume(ev, err);
        }
    }
}

// RoundLLMFinished(回写 usage/systemmsg/usermsg)
void emitRoundUsage(StorageEventSink& sink, const agent::infra::AgentContext& ctx,
                    const RoundSnapshot& snap, int subid, std::string* err) {
        StorageEvent ev;
        ev.kind = StorageEventKind::RoundLLMFinished;
        ev.ctx = ctx;
        ev.systemmsg = snap.system_msg;
        ev.usermsg = snap.user_msg;
        ev.usage_tokens = snap.usage_tokens;
        ev.performtk = snap.performtk;
        ev.subid = subid;
        sink.consume(ev, err);
}

// RoundToolCallsReported(整轮工具调用的完整内容 → roundlist.toolcalls)
// RoundSectionReported(整轮 section 协议块 → roundlist.section)
void emitRoundArtifacts(StorageEventSink& sink, const agent::infra::AgentContext& ctx,
                        const RoundSnapshot& snap, int subid, std::string* err) {
    if (!snap.toolcalls_json.empty()) {
        StorageEvent ev;
        ev.kind = StorageEventKind::RoundToolCallsReported;
        ev.ctx = ctx;
        ev.round_toolcalls = snap.toolcalls_json;
        ev.subid = subid;
        sink.consume(ev, err);
    }
    if (!snap.section_xml.empty()) {
        StorageEvent ev;
        ev.kind = StorageEventKind::RoundSectionReported;
        ev.ctx = ctx;
        ev.round_section = snap.section_xml;
        ev.subid = subid;
        sink.consume(ev, err);
    }
}

// RoundUsageReported(整轮 token 用量明细 → roundlist.usage)
// RoundCompressedCtxReported(压缩后实际发给模型的上下文 → roundlist.compressed_ctx)
void emitRoundStats(StorageEventSink& sink, const agent::infra::AgentContext& ctx,
                     const RoundSnapshot& snap, int subid, std::string* err) {
    if (!snap.usage_json.empty()) {
        StorageEvent ev;
        ev.kind = StorageEventKind::RoundUsageReported;
        ev.ctx = ctx;
        ev.round_usage = snap.usage_json;
        ev.subid = subid;
        sink.consume(ev, err);
    }
    if (!snap.compressed_ctx.empty()) {
        StorageEvent ev;
        ev.kind = StorageEventKind::RoundCompressedCtxReported;
        ev.ctx = ctx;
        ev.round_compressed_ctx = snap.compressed_ctx;
        ev.subid = subid;
        sink.consume(ev, err);
    }
}

// RoundErrorReported(本轮错误信息 → roundlist.error)：**只在本轮异常时发**。
// 🔴 空串 = 本轮正常 ⇒ 不发事件（正常轮不写这一列，老库补的默认空串口径不变）。
void emitRoundError(StorageEventSink& sink, const agent::infra::AgentContext& ctx,
                     const RoundSnapshot& snap, int subid, std::string* err) {
    if (snap.error.empty()) return;
    StorageEvent ev;
    ev.kind = StorageEventKind::RoundErrorReported;
    ev.ctx = ctx;
    ev.round_error = snap.error;
    ev.subid = subid;
    sink.consume(ev, err);
}

// RoundCompressReported(压缩标签行 → roundlist 且 rtype=1)
// 🔴 这一行承载**内部压缩那次 LLM 调用**的收发原文（system/usermsg = 发出去的，
//    content/think = 收回来的）⇒ 「压缩生效了但看不到发了什么」由此可查。
void emitCompressRound(StorageEventSink& sink, const agent::infra::AgentContext& ctx,
                       const RoundSnapshot& snap, int subid, std::string* err) {
    if (snap.compress.valid) {
        StorageEvent ev;
        ev.kind = StorageEventKind::RoundCompressReported;
        ev.ctx = ctx;
        ev.model_id = snap.compress.model_id;
        ev.systemmsg = snap.compress.systemmsg;
        ev.usermsg = snap.compress.usermsg;
        ev.round_compress_think = snap.compress.think;
        ev.round_compress_content = snap.compress.content;
        ev.round_usage = snap.compress.usage_json;
        ev.usage_tokens = snap.compress.usage_tokens;
        ev.performtk = snap.compress.performtk;
        ev.subid = subid;
        sink.consume(ev, err);
    }
}

// RoundFinished(写 assistant message)—— 调用方已按「每轮 1 行」落库时跳过:
// 助手正文由调用方回写那一行(messagelist.user 行),这里再插一行就成了重复数据。
void emitAssistantMessage(StorageEventSink& sink, const agent::infra::AgentContext& ctx,
                          const RoundSnapshot& snap, std::string* err) {
    if (!ctx.turn_row_persisted) {
        StorageEvent ev;
        ev.kind = StorageEventKind::RoundFinished;
        ev.ctx = ctx;
        ev.role = "assistant";
        ev.round_content = snap.assistant.content;
        ev.result_summary.clear();
        ev.model_id = snap.model_id;
        sink.consume(ev, err);
    }
}

// Worker-6:messageId 显式覆盖 ctx.message_id(非 0 时),不再让 caller 单独 patch ctx
// event order: envelope -> text -> toolcalls -> round usage -> artifacts -> stats -> compress -> assistant message
bool persistRoundImpl(const agent::infra::AgentContext& ctx,
                       const RoundSnapshot& snap,
                       int subid,
                       long long messageId,
                       std::string* err) {
    auto& sink = StorageEventSink::instance();
    sink.init(err);

    agent::infra::AgentContext ctx_local = ctx;
    if (messageId > 0) ctx_local.message_id = messageId;

    emitEnvelope(sink, ctx_local, snap, subid, err);
    emitAssistantText(sink, ctx_local, snap, subid, err);
    emitToolCalls(sink, ctx_local, snap, subid, err);
    emitRoundUsage(sink, ctx_local, snap, subid, err);
    emitRoundArtifacts(sink, ctx_local, snap, subid, err);
    emitRoundStats(sink, ctx_local, snap, subid, err);
    emitRoundError(sink, ctx_local, snap, subid, err);
    emitCompressRound(sink, ctx_local, snap, subid, err);
    emitAssistantMessage(sink, ctx_local, snap, err);
    return true;
}


}  // namespace

// 兼容版:subid 恒 0(主会话);messageId 走 ctx
bool RoundPersister::persistRound(const agent::infra::AgentContext& ctx,
                                   const RoundSnapshot& snap,
                                   std::string* err) {
    return persistRoundImpl(ctx, snap, 0, 0, err);
}

bool RoundPersister::persistRound(const agent::infra::AgentContext& ctx,
                                   const RoundSnapshot& snap,
                                   int subid,
                                   long long messageId,
                                   std::string* err) {
    return persistRoundImpl(ctx, snap, subid, messageId, err);
}

}  // namespace agent::storage::product::bridge
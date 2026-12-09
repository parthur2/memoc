// product/round/round_publish.cpp —— chunk → AgentEvent 发布层(速率 / Token / oplogs 同在此层)。
#include "product/round/round_exec.h"

#include "infra/infra.h"
#include "product/agent.h"
#include "product/round/round_kind.h"
#include "storage/product/bridge/event_sink/storage_event.h"
#include "storage/product/bridge/event_sink/storage_event_sink.h"
#include "support/text_util.h"

#include <chrono>

namespace agent::product {
namespace rounddetail {

ChunkEmitState& emitState() {
    static thread_local ChunkEmitState s;
    return s;
}

AgentEventBus& busOf(const agent::infra::AgentContext& ctx) {
    if (!ctx.session_id.empty()) {
        if (auto* s = Agent::instance().getSession(ctx.session_id)) return s->events();
    }
    return Agent::instance().events();
}

void sinkLog(const agent::infra::AgentContext& ctx, const std::string& msg,
             const std::string& level) {
    using agent::storage::product::bridge::StorageEvent;
    using agent::storage::product::bridge::StorageEventKind;
    using agent::storage::product::bridge::StorageEventSink;
    StorageEvent ev;
    ev.kind = StorageEventKind::LogReported;
    ev.ctx = ctx;
    ev.log_level = level;
    ev.log_msg = msg;
    std::string e;
    StorageEventSink::instance().consume(ev, &e);
}

namespace {

// 本轮流式速率（token/s）= **已生成 token 估算 ÷ 首个 token 之后的解码时长**。
// 🔴 旧口径（已废）= 分片数 ÷ 墙钟(分子不是 token 数、分母含 TTFT ⇒ 读数偏低)；新口径按字符估
//    token(正文 + 思考)、分母从**首个 delta** 起算；工具 token 属输入侧(记 roundlist.usage)。
double calcTps(const ChunkEmitState& st) {
    // 还没吐出第一个 token ⇒ 无速率可言
    if (st.t_first_ms <= 0) return 0.0;
    const auto now = std::chrono::steady_clock::now();
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             now.time_since_epoch()).count() - st.t_first_ms;
    if (ms <= 0) return 0.0;
    return st.gen_tokens * 1000.0 / (double)ms;
}

// 文本流额外 publish 一条 Token 事件(给前端打字机效果;midware 可选订阅)。
void publishTokenEvent(const AgentEvent& src, const ChunkEmitState& st) {
    AgentEvent t = src;
    t.kind = AgentEventKind::Token;
    t.tps = calcTps(st);
    busOf(src.ctx).publish(t);
}

// chunk 专有字段:文本/思考分片填 text_delta + chunk_index;工具调用填 tool_call;error 算终止。
void fillChunkFields(const agent::infra::LlmChunk& c, AgentEvent* e, ChunkEmitState* st) {
    using Kind = agent::infra::LlmChunk::Kind;
    switch (c.kind) {
        case Kind::ReasoningDelta:
            e->text_delta = c.text;
            e->chunk_index = st->reason_index++;
            break;
        case Kind::TextDelta:
            e->text_delta = c.text;
            e->chunk_index = st->text_index++;
            break;
        case Kind::ToolCallDelta:
        case Kind::ToolCallComplete:
            e->tool_call = c.tool_call;
            break;
        case Kind::Error:
            e->guard_category = "llm_error";
            // 🔴 带上服务端给的**详情**（如 "Context size has been exceeded."）——
            //    只有分类的话，界面/CLI 只能说「LLM 出错了」，用户没法处置。
            e->guard_detail = c.error_msg;
            break;
        default:
            break;
    }
}

}  // namespace

// 内部机制（上下文压缩）进行中 ⇒ publish 一条 Compress 事件，界面据此显示居中提示。
void publishCompressEvent(const agent::infra::AgentContext& ctx, bool compressing) {
    AgentEvent e;
    e.kind = AgentEventKind::Compress;
    e.ctx = ctx;
    e.round_no = ctx.round_id;
    e.compress.state = compressing ? "start" : "end";
    e.compress.label = "正在压缩上下文";
    busOf(ctx).publish(e);
}

// 把 LlmChunk 翻译成 AgentEvent 并 publish
// 同时把 TextDelta/ReasoningDelta 单独 publish 一条 Token 事件(给前端打字机效果)
// round_no/chunk_index/tps/last 由 publishChunk 内部累加
void publishChunk(const agent::infra::AgentContext& ctx, const agent::infra::LlmChunk& c,
                  bool last_in_round) {
    using Kind = agent::infra::LlmChunk::Kind;
    auto& st = emitState();

    AgentEvent e;
    e.ctx = ctx;
    // 给所有 chunk 标 round_no(round 开头 publish RoundEvent 时会更新)
    e.round_no = ctx.round_id;
    e.last = last_in_round;
    // 事件类型由 chunkEventKind 定:Done / Usage / 未知 → 不发事件。
    // ⚠️ 不能靠 switch 兜底:AgentEvent 的默认 kind 是 RoundStart,
    //    漏处理 ⇒ 每轮流末尾发出一条幽灵 RoundStart ⇒ midware 清空本轮正文。
    if (!chunkEventKind(c.kind, &e.kind)) return;

    // chunk 专有字段
    fillChunkFields(c, &e, &st);
    // 🔴 生成速率的**真值口径**：token 估算累加 + 首/末 token 时刻。
    //   放在 switch 之后：text_index 已自增，但速率用的是 gen_tokens（与分片数无关）。
    //   首个 delta 到达 ⇒ 记 t_first_ms（解码起点）；此后每个 delta 更新 t_last_ms。
    if (e.kind == AgentEventKind::TextDelta || e.kind == AgentEventKind::ReasoningDelta) {
        const long long now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch()).count();
        if (st.t_first_ms <= 0) st.t_first_ms = now_ms;
        st.t_last_ms = now_ms;
        st.gen_tokens += memoc::util::estimateTokensFromChars(c.text);
    }
    // 🔴 tps 必须**挂在 delta 事件本身上**：前端「每秒 x token」取的是 content 事件的 tps
    //   (encodeContent 只在 tps>0 时才写该字段) ⇒ 以前只有独立 Token 事件带 tps，
    //   content 的 tps 恒为 0 ⇒ 前端永远收不到速率。
    if (e.kind == AgentEventKind::TextDelta || e.kind == AgentEventKind::ReasoningDelta) {
        e.tps = calcTps(st);
    }
    busOf(ctx).publish(e);

    if (c.kind == Kind::ReasoningDelta || c.kind == Kind::TextDelta) {
        publishTokenEvent(e, st);
    }
}

}  // namespace rounddetail
}  // namespace agent::product

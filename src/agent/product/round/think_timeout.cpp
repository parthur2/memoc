// product/round/think_timeout.cpp —— 「思考超长」判定的公共实现（落库/提示/文案）
#include "product/round/think_timeout.h"

#include "product/round/round_exec.h"
#include "storage/product/bridge/event_sink/storage_event_sink.h"

namespace agent::product {
namespace rounddetail {

namespace {

using agent::storage::product::bridge::StorageEvent;
using agent::storage::product::bridge::StorageEventKind;
using agent::storage::product::bridge::StorageEventSink;

// 写一段增量文本到 roundlist（think 走 ReasoningDelta，正文走 ContentDelta）。
// 这两条事件在 event_to_store.yaml 里路由到 round.appendThink / round.appendContent。
void appendDelta(StorageEventSink& sink, const agent::infra::AgentContext& ctx,
                 StorageEventKind kind, const std::string& text, int subid) {
    if (text.empty()) return;
    StorageEvent ev;
    ev.kind = kind;
    ev.ctx = ctx;
    ev.text = text;
    ev.subid = subid;
    std::string err;
    sink.consume(ev, &err);
}

// 先确保 roundlist 行存在（appendThink 是 UPDATE，行不存在就写不进去）。
// RoundEnvelope → round.ensure 是 find-or-insert ⇒ 幂等，重复发无害。
void ensureRoundRow(StorageEventSink& sink, const agent::infra::AgentContext& ctx, int subid) {
    StorageEvent ev;
    ev.kind = StorageEventKind::RoundEnvelope;
    ev.ctx = ctx;
    ev.model_id = ctx.llm.model;
    ev.subid = subid;
    std::string err;
    sink.consume(ev, &err);
}

}  // namespace

std::string thinkTimeoutHint(int minutes) {
    return "您的思维链过长导致超过" + std::to_string(minutes) +
           "分钟，可能陷入了死循环中，请尝试换种思路来处理用户需求";
}

bool isThinkTimeout(const RoundState* state) {
    return state && state->think_timeout;
}

bool persistPendingAttempt(const agent::infra::AgentContext& ctx, RoundState* state, int subid) {
    if (!state) return true;
    if (state->assistant_think.empty() && state->assistant_text.empty()) return true;
    std::string err;
    StorageEventSink::instance().init(&err);
    if (!err.empty()) return false;
    ensureRoundRow(StorageEventSink::instance(), ctx, subid);
    appendDelta(StorageEventSink::instance(), ctx, StorageEventKind::ReasoningDelta,
                state->assistant_think, subid);
    appendDelta(StorageEventSink::instance(), ctx, StorageEventKind::ContentDelta,
                state->assistant_text, subid);
    return true;
}

}  // namespace rounddetail
}  // namespace agent::product

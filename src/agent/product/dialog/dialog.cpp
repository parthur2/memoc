// product/dialog/dialog.cpp —— Dialog 真实实现:recordRound 走 RoundPersister
// Phase 14: 业务事件 → 落库桥;RoundPersister.persistRound 一把搞定。
#include "product/dialog/dialog.h"

#include "infra/entity/context.h"
#include "product/dialog/dialog_session.h"
#include "product/event/agent_event.h"

#include "storage/product/bridge/agent_api/round_persister.h"

#include <string>

namespace agent::product {

Dialog::Dialog() : session_(std::make_unique<DialogSession>()) {}

void Dialog::recordRound(const agent::infra::AgentContext& ctx,
                         const agent::infra::Round& round) {
    using agent::storage::product::bridge::RoundPersister;
    std::string err;
    RoundPersister persister;
    // 主会话 subid 恒 0;子 Agent 传自己的 subid ⇒ 轮次行按 (会话, subid) 空间隔离。
    // messageId 直接走 ctx(若 round.message_id 非 0 也覆盖,
    // 防止 caller 漏装 ctx.message_id)。
    long long msg_id = round.message_id > 0 ? round.message_id : ctx.message_id;
    persister.persistRound(ctx, round, /*subid*/ (int)ctx.sub_id, msg_id, &err);
}

// 事件消费说明:webview 渲染链路由 midware/chat/agent_event_handler 订阅同一批事件并推
// uipc frame;CLI 链路由 apps/agent_cli.cpp 自己订阅输出 stdout。
// 这里不再重复输出(否则同一事件被消费两遍:一份进 webview,一份刷控制台)。
void Dialog::onTextDelta(const AgentEvent&) {}
void Dialog::onToolCallStart(const AgentEvent&) {}
void Dialog::onToolResult(const AgentEvent&) {}
void Dialog::onRoundEnd(const AgentEvent&) {}

}  // namespace agent::product

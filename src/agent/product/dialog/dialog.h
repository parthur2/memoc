// product/dialog/dialog.h —— 对话管理(输入解析 + 落盘 + 渲染)
#pragma once

#include <memory>
#include <string>

#include "infra/entity/context.h"
#include "infra/entity/round.h"
#include "infra/entity/message.h"
#include "product/dialog/dialog_session.h"

namespace agent::product {

class Dialog {
public:
    Dialog();

    // 落盘一条 round(由 Core 内部调,业务方也可独立用)
    void recordRound(const agent::infra::AgentContext& ctx,
                     const agent::infra::Round& round);

    // 业务事件订阅回调(Round 发布的事件会触发这些)
    void onTextDelta(const struct AgentEvent& e);
    void onToolCallStart(const struct AgentEvent& e);
    void onToolResult(const struct AgentEvent& e);
    void onRoundEnd(const struct AgentEvent& e);

    // 会话持久化
    DialogSession& session() { return *session_; }

private:
    std::unique_ptr<DialogSession> session_;
};

}  // namespace agent::product
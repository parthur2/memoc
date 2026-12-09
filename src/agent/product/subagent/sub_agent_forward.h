// product/subagent/sub_agent_forward.h —— 子 Agent 事件 → 父会话实时流的转发器
// 子会话的 uipc 事件走不到父会话的通道（发射器按 sid 分槽）⇒ 这里显式翻译并交给 midware。
#pragma once

#include <string>
#include <vector>

#include "product/event/agent_event_bus.h"

namespace agent::product::subagent {

// 订阅子会话的事件，转成 SubAgentEvent 交给 midware 的父会话通道。
class SubAgentForwarder {
public:
    SubAgentForwarder(std::string parent_sid, std::string tool_call_id,
                       long long subid, std::string title);
    ~SubAgentForwarder();

    SubAgentForwarder(const SubAgentForwarder&) = delete;
    SubAgentForwarder& operator=(const SubAgentForwarder&) = delete;

    // 订阅子会话事件（同时发一条 begin 事件）。
    void attach(agent::product::AgentEventBus& bus);
    // 退订（收口时调）。
    void detach(agent::product::AgentEventBus& bus);
    // 子 Agent 收口：发一条 done 事件（status = 完成/失败/已中断）。
    void emitDone(const std::string& status);

private:
    void onText(const agent::product::AgentEvent& e, const char* kind);
    void onRoundEvent(const agent::product::AgentEvent& e);
    void onRoundEnd(const agent::product::AgentEvent& e);
    void onToolResult(const agent::product::AgentEvent& e);
    void send(const std::string& kind);

    std::string parent_sid_;
    std::string tool_call_id_;
    long long subid_ = 0;
    std::string title_;
    int step_counter_ = 0;
    std::vector<agent::product::AgentEventBus::Token> tokens_;
};

}  // namespace agent::product::subagent

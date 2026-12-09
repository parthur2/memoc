// sub_agent_bridge.cpp —— 子 Agent 实时流的路由桥实现（把 agent 层事件接到父会话 handler）。
#include "sub_agent_bridge.h"

#include "../agent/product/subagent/sub_agent_stream.h"
#include "agent_event_handler.h"

namespace midware {

void installSubAgentBridge() {
    agent::product::subagent::setSubAgentEventFn(
        [](const agent::product::subagent::SubAgentEvent& ev) {
            AgentEventHandler* handler = findSubAgentSink(ev.parent_sid);
            if (handler) handler->onSubAgentEvent(ev);
        });
}

}  // namespace midware

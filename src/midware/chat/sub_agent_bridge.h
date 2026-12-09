// sub_agent_bridge.h —— 子 Agent 实时流 → 父会话通道的桥
// 子 Agent 跑在子会话里，事件到不了父会话的通道；这里按 parent_sid 把它路由回父会话的 handler。
#pragma once

#include <string>

#include "sub_agent_sink.h"

namespace midware {

// 安装全局桥（进程级一次；幂等）。
void installSubAgentBridge();

}  // namespace midware

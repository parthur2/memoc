// midware/_util/session_teardown.cpp —— 会话级状态的统一回收实现（按层调用，逐层幂等）。
#include "session_teardown.h"

#include "../../agent/product/subagent/sub_agent_tracker.h"
#include "../chat/queue_pump.h"

namespace midware {

namespace {

// agent 层 = 文件改动收集器表；midware 层 = 队列泵的防死循环计数。
// utils 层的 WS 环形缓冲**不能整条删**：seq 计数器必须对同一 sid 保持单调
// （删掉后 seq 从 1 重来 ⇒ 复用同 sid 时客户端把序号当缺口），那条走 clearSessionStream。
void teardownByLayer(const std::string& sid) {
    agent::product::subagent::eraseTracker(sid);
    erasePumpState(sid);
}

}  // namespace

void teardownSessionScopedState(const std::string& sid) {
    if (sid.empty()) return;
    teardownByLayer(sid);
}

}  // namespace midware

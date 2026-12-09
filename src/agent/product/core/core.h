// product/core/core.h —— 多轮主循环 Core(任务入口)
#pragma once

#include <string>
#include <vector>

#include "product/event/agent_event_bus.h"

namespace agent::product {

class Session;

class Core {
public:
    // 一次完整任务 = N round + 落盘 + 守卫
    void runTask(const std::string& user_input);

    // 绑定所属 session(Session::init 时调一次)。
    // 🔴 Core 取 ctx / bus / dialog / round 一律走自己的 session,**不走** Agent 的 active session
    //    —— 那是线程级/进程级共享槽,并发会话互相抢 ⇒ 事件投到别人的总线(跨会话串台)。
    void bindSession(Session* s) { session_ = s; }
    // 所属 session(未绑定时为 nullptr ⇒ 走 Agent active session 兼容路径)
    Session* session() const { return session_; }

    // 协作式取消:置标志,下一轮开头检查并退出
    void cancel() { cancelled_ = true; }
    bool cancelled() const { return cancelled_; }
    void resetCancel() { cancelled_ = false; }

    int  currentRound() const { return current_round_; }
    bool isRunning()     const { return running_; }

public:
    Core() = default; ~Core() = default;
    int  current_round_ = 0;
    bool running_       = false;
    bool cancelled_     = false;
    // runTask 期间注册的订阅 token;收口时只清自己,不动 midware 的订阅
    std::vector<agent::product::AgentEventBus::Token> own_tokens_;

private:
    // 所属 session(未绑定时退回 Agent 的 active session 兼容旧路径)
    Session* session_ = nullptr;
};

}  // namespace agent::product
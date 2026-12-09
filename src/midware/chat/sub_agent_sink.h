// sub_agent_sink.h —— 子 Agent 实时流的「父会话 → handler」路由表（CEF 无关：只存指针）。
// 拆成独立模块是为了能脱离 CEF 单测：登记/摘除/归属判定是纯指针逻辑。
#pragma once

#include <string>
#include <utility>

namespace midware {

class AgentEventHandler;

// 登记某个 sid（= 父会话）的 handler，子 Agent 的实时流按 parent_sid 路由到它。
// 参数：sid = 父会话 id；handler = 接收端（nullptr = 摘掉登记）。
void registerSubAgentSink(const std::string& sid, AgentEventHandler* handler);

// 按归属摘掉某个 sid 的登记：只有当前登记仍是自己时才摘。
// 参数：sid = 父会话 id；handler = 本次登记的 handler。
// 返回：true = 摘掉了；false = 当前登记不是自己（或没有登记）⇒ 不动。
// 🔴 为什么要有归属判定：上一轮 run 收尾时若无条件摘，可能把**新一轮**刚登记的 handler 摘掉
//    ⇒ 新一轮的子 Agent 实时流全丢（路由到空）。
bool unregisterSubAgentSinkIf(const std::string& sid, AgentEventHandler* handler);

// 查某个 sid 当前登记的 handler。参数：sid = 父会话 id。返回：handler（没有 ⇒ nullptr）。
AgentEventHandler* findSubAgentSink(const std::string& sid);

// 路由守卫：析构时按归属摘掉自己的登记。
// 🔴 为什么必须 RAII：登记与摘除必须成对；早前是手工配对，异常路径漏摘 ⇒
//    路由表里留着**已销毁的 handler 指针** ⇒ 子 Agent 事件打到野指针。
class ScopedSubAgentSink {
public:
    ScopedSubAgentSink(std::string sid, AgentEventHandler* handler)
        : sid_(std::move(sid)), handler_(handler) {
        registerSubAgentSink(sid_, handler_);
    }
    ScopedSubAgentSink(ScopedSubAgentSink&& other) noexcept
        : sid_(std::move(other.sid_)), handler_(other.handler_), active_(other.active_) {
        other.active_ = false;
    }
    ScopedSubAgentSink(const ScopedSubAgentSink&) = delete;
    ScopedSubAgentSink& operator=(const ScopedSubAgentSink&) = delete;
    ~ScopedSubAgentSink() {
        if (active_) unregisterSubAgentSinkIf(sid_, handler_);
    }
    // 显式摘除（收口时用）：立刻按归属摘掉并放行析构。
    void reset() {
        if (!active_) return;
        unregisterSubAgentSinkIf(sid_, handler_);
        active_ = false;
    }

private:
    std::string sid_;
    AgentEventHandler* handler_ = nullptr;
    bool active_ = true;
};

}  // namespace midware

// product/event/agent_event_bus.h —— 业务事件总线(Agent 内部单例)
// Round 只 publish 不 subscribe;Dialog/Guard 只 subscribe 自己关心的 event kind。
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <unordered_map>

#include "product/event/agent_event.h"
#include "../../../utils/support/scope_guard.h"

namespace agent::product {

class AgentEventBus {
public:
    using Token = uint64_t;
    using Handler = std::function<void(const AgentEvent&)>;

    Token subscribe(AgentEventKind kind, Handler h);
    void  unsubscribe(Token t);
    void  publish(const AgentEvent& evt);
    void  clear();

public:
    AgentEventBus() = default;
    std::mutex mu_;
    std::unordered_multimap<AgentEventKind, std::pair<Token, Handler>> handlers_;
    std::atomic<Token> next_token_{1};
};

// 订阅守卫：析构时自动退订。
// 🔴 为什么必须 RAII：订阅与退订必须成对，而早前是「订阅 4 次 → 跑任务 → 退订 4 次」的手工配对
//    ⇒ 任务里抛异常就一路漏到底（总线里堆死 handler，handler 还抓着调用方的栈对象 ⇒ 悬垂指针）。
class EventBusSubGuard {
public:
    EventBusSubGuard(AgentEventBus& bus, AgentEventBus::Token token)
        : token_(token), guard_([&bus, token]() { bus.unsubscribe(token); }) {}
    EventBusSubGuard(EventBusSubGuard&&) noexcept = default;
    EventBusSubGuard(const EventBusSubGuard&) = delete;
    EventBusSubGuard& operator=(const EventBusSubGuard&) = delete;

    AgentEventBus::Token token() const { return token_; }

private:
    AgentEventBus::Token token_;
    memoc::util::ScopeGuard<std::function<void()>> guard_;
};

// 订阅并返回一个「析构自动退订」的守卫（guard 离开作用域就自动退订）。
inline EventBusSubGuard subscribeGuard(AgentEventBus& bus, AgentEventKind kind,
                                       AgentEventBus::Handler h) {
    return EventBusSubGuard(bus, bus.subscribe(kind, std::move(h)));
}

}  // namespace agent::product

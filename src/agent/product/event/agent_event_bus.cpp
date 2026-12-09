// product/event/agent_event_bus.cpp —— 业务事件总线实现
#include "product/event/agent_event_bus.h"

#include <algorithm>

namespace agent::product {

AgentEventBus::Token AgentEventBus::subscribe(AgentEventKind kind, Handler h) {
    Token t = next_token_.fetch_add(1);
    std::lock_guard<std::mutex> lk(mu_);
    handlers_.emplace(kind, std::make_pair(t, std::move(h)));
    return t;
}

void AgentEventBus::unsubscribe(Token t) {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto it = handlers_.begin(); it != handlers_.end(); ) {
        if (it->second.first == t) it = handlers_.erase(it);
        else ++it;
    }
}

void AgentEventBus::publish(const AgentEvent& evt) {
    // 拷贝 handlers 后释放锁再调用(防止回调里再次 subscribe/unsubscribe 死锁)
    std::vector<std::pair<Token, Handler>> snapshot;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto range = handlers_.equal_range(evt.kind);
        for (auto it = range.first; it != range.second; ++it) {
            snapshot.push_back(it->second);
        }
    }
    for (auto& [_, h] : snapshot) {
        if (h) h(evt);
    }
}

void AgentEventBus::clear() {
    std::lock_guard<std::mutex> lk(mu_);
    handlers_.clear();
}

}  // namespace agent::product
// product/subagent/sub_agent_stream.cpp —— 子 Agent 实时流出口的实现（进程级单槽）
#include "product/subagent/sub_agent_stream.h"

#include <mutex>
#include <utility>

namespace agent::product::subagent {

namespace {

std::mutex& slotMutex() {
    static std::mutex m;
    return m;
}

SubAgentEventFn& slotFn() {
    static SubAgentEventFn fn;
    return fn;
}

}  // namespace

void setSubAgentEventFn(SubAgentEventFn fn) {
    std::lock_guard<std::mutex> g(slotMutex());
    slotFn() = std::move(fn);
}

void emitSubAgentEvent(const SubAgentEvent& ev) {
    SubAgentEventFn fn;
    {
        std::lock_guard<std::mutex> g(slotMutex());
        fn = slotFn();
    }
    if (fn) fn(ev);
}

}  // namespace agent::product::subagent

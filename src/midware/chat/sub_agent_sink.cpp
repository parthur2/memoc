// sub_agent_sink.cpp —— 子 Agent 实时流路由表的实现（CEF 无关：只存 handler 指针）。
#include "sub_agent_sink.h"

#include <mutex>
#include <unordered_map>

namespace midware {
namespace {

std::mutex& sinkMutex() {
    static std::mutex m;
    return m;
}

std::unordered_map<std::string, AgentEventHandler*>& sinkTable() {
    static std::unordered_map<std::string, AgentEventHandler*> t;
    return t;
}

}  // namespace

void registerSubAgentSink(const std::string& sid, AgentEventHandler* handler) {
    std::lock_guard<std::mutex> g(sinkMutex());
    if (handler) sinkTable()[sid] = handler;
    else sinkTable().erase(sid);
}

bool unregisterSubAgentSinkIf(const std::string& sid, AgentEventHandler* handler) {
    std::lock_guard<std::mutex> g(sinkMutex());
    auto it = sinkTable().find(sid);
    if (it == sinkTable().end() || it->second != handler) return false;
    sinkTable().erase(it);
    return true;
}

AgentEventHandler* findSubAgentSink(const std::string& sid) {
    std::lock_guard<std::mutex> g(sinkMutex());
    auto it = sinkTable().find(sid);
    return it == sinkTable().end() ? nullptr : it->second;
}

}  // namespace midware

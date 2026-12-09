// midware/chat/agent_chat.cpp —— product 层接入 midware 的 chat 命令
// dispatchAgentChatCmd("agent_chat", sessionId, reqId, content) 由 bridge_chat_cmds.cpp 调用
// 数据流: Storage::instance() → Agent::instance() → AgentEventBus → JS bridge
#include "product/agent.h"
#include "product/core/core.h"
#include "product/event/agent_event.h"
#include "product/event/agent_event_bus.h"
#include "storage/product/bridge/facade/storage.h"

#include "../_util/util.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <mutex>
#include <vector>

namespace midware {

namespace {

// ---- Event 收集器：把 AgentEventBus 的事件转为 JS bridge JSON ----

struct StreamCollector {
    std::mutex mu;
    std::vector<std::string> chunks;     // TextDelta / ReasoningDelta
    std::vector<std::string> tool_calls; // ToolCallStart JSON
    std::vector<std::string> tool_results;
    bool aborted = false;
    std::string guard_reason;

    void onEvent(const agent::product::AgentEvent& e);
};

void StreamCollector::onEvent(const agent::product::AgentEvent& e) {
    std::lock_guard<std::mutex> l(mu);
    switch (e.kind) {
        case agent::product::AgentEventKind::TextDelta:
            if (!e.text_delta.empty()) chunks.push_back(e.text_delta);
            break;
        case agent::product::AgentEventKind::ToolCallStart:
            tool_calls.push_back(e.tool_call.name);
            break;
        case agent::product::AgentEventKind::ToolResult:
            tool_results.push_back(e.tool_result.ok ? "ok" : e.tool_result.error);
            break;
        case agent::product::AgentEventKind::GuardAbort:
            aborted = true;
            guard_reason = e.guard_category;
            break;
        default: break;
    }
}

static std::string buildAgentChatResult(const StreamCollector& col, int reqId, const std::string& sessionId) {
    std::string text;
    for (auto& c : col.chunks) text += c;

    std::string tools = "[";
    for (size_t i = 0; i < col.tool_calls.size(); ++i) {
        if (i > 0) tools += ",";
        tools += "\"" + col.tool_calls[i] + "\"";
    }
    tools += "]";

    std::string toolResults = "[";
    for (size_t i = 0; i < col.tool_results.size(); ++i) {
        if (i > 0) toolResults += ",";
        toolResults += "\"" + col.tool_results[i] + "\"";
    }
    toolResults += "]";

    std::string escaped = JsonEscape(text);
    return "{\"ok\":true,\"reqId\":" + std::to_string(reqId) +
           ",\"sessionId\":\"" + JsonEscape(sessionId) + "\"" +
           ",\"text\":\"" + escaped + "\"" +
           ",\"toolCalls\":" + tools +
           ",\"toolResults\":" + toolResults +
           ",\"aborted\":" + (col.aborted ? "true" : "false") +
           ",\"guardReason\":\"" + JsonEscape(col.guard_reason) + "\"}";
}

// ---- sessionId 解析: "<pid>_<cid>" 或纯 cid → project_id / conversation_id ----
static void parseSessionId(const std::string& sessionId, long long* outPid, long long* outCid) {
    *outPid = 0;
    *outCid = 1;
    if (sessionId.empty()) return;
    size_t us = sessionId.find('_');
    if (us != std::string::npos && us > 0) {
        *outPid = atoll(sessionId.substr(0, us).c_str());
        *outCid = atoll(sessionId.substr(us + 1).c_str());
    } else {
        *outCid = atoll(sessionId.c_str());
    }
}

// ---- ensureStorageAndAgent：初始化 Storage 与 Agent ----
// 失败时把可回包的错误描述写进 errMsg；返回 false 表示初始化失败。
static bool ensureStorageAndAgent(std::string* errMsg) {
    std::string storage_err;
    if (!agent::storage::Storage::instance().ok()) {
        if (!agent::storage::Storage::instance().open("", &storage_err)) {
            *errMsg = "storage open failed: " + JsonEscape(storage_err);
            return false;
        }
    }
    std::string agent_err;
    if (!agent::product::Agent::instance().ok()) {
        if (!agent::product::Agent::instance().init(&agent_err)) {
            *errMsg = "agent init failed: " + JsonEscape(agent_err);
            return false;
        }
    }
    return true;
}

// ---- runAgentChatTask：订阅 EventBus 跑一轮任务；content=用户输入，col=事件收集器 ----
// 🔴 退订走 RAII 守卫：早前是「订阅 4 次 → 跑任务 → 退订 4 次」的手工配对
//    ⇒ 任务里抛异常就一路漏到底（总线里堆死 handler，还抓着 col 这个栈对象 ⇒ 悬垂指针）。
static void runAgentChatTask(const std::string& content, StreamCollector* col) {
    auto& bus = agent::product::Agent::instance().events();
    std::vector<agent::product::EventBusSubGuard> subs;
    subs.push_back(agent::product::subscribeGuard(bus, agent::product::AgentEventKind::TextDelta,
        [&](const agent::product::AgentEvent& e) { col->onEvent(e); }));
    subs.push_back(agent::product::subscribeGuard(bus, agent::product::AgentEventKind::ToolCallStart,
        [&](const agent::product::AgentEvent& e) { col->onEvent(e); }));
    subs.push_back(agent::product::subscribeGuard(bus, agent::product::AgentEventKind::ToolResult,
        [&](const agent::product::AgentEvent& e) { col->onEvent(e); }));
    subs.push_back(agent::product::subscribeGuard(bus, agent::product::AgentEventKind::GuardAbort,
        [&](const agent::product::AgentEvent& e) { col->onEvent(e); }));

    agent::product::Agent::instance().core().runTask(content);
}

}  // namespace

// dispatchAgentChatCmd —— 新 Agent 架构 chat 命令入口（cmd = "agent_chat"）。
// 入参: sessionId = "<pid>_<cid>" | "<cid>" | "" ; content = user 输入文本。
// 真实实现: Storage open → Agent init → bindContext → subscribe EventBus → runTask。
bool dispatchAgentChatCmd(const std::string& cmd,
                          const std::string& sessionId,
                          int reqId,
                          const std::string& content,
                          std::string& result) {
    if (cmd != "agent_chat") return false;

    Log("[agent_chat] sid=%s reqId=%d content_len=%zu",
        sessionId.c_str(), reqId, content.size());

    // 1. 解析 context
    long long pid = 0, cid = 1;
    parseSessionId(sessionId, &pid, &cid);

    // 2. Storage init + 3. Agent init
    std::string init_err;
    if (!ensureStorageAndAgent(&init_err)) {
        result = "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
                 ",\"msg\":\"" + init_err + "\"}";
        return true;
    }

    // 4. bind context
    agent::infra::AgentContext ctx;
    ctx.project_id = pid;
    ctx.conversation_id = cid;
    ctx.message_id = 1;
    ctx.round_id = 0;
    agent::product::Agent::instance().bindContext(ctx);

    // 5. 订阅 EventBus + 6. runTask（同步等待完成）+ 7. 取消订阅
    StreamCollector col;
    runAgentChatTask(content, &col);

    // 8. 构造回包
    result = buildAgentChatResult(col, reqId, sessionId);
    return true;
}

}  // namespace midware

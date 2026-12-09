// midware/bridge_chat_cmds.cpp —— chat session 类 js_bridge 命令：chat_cancel / chat_status /
// create_session / destroy_session / list_sessions / 事件通道。返回 true = 已处理。
#include "../_util/midware.h"
#include "../_util/cef_utf8.h"           // P1:cefToUtf8 统一封装(防 Windows locale ANSI 转码)
#include "../config/agent_config.h"
#include "../http/http_events.h"    // F3：HttpEventsServer::instance().boundPort()
#include "../_util/midware_internal.h"  // dispatch*Cmd + InjectSessionId + FrameIdentifierAsString
#include "../../agent/product/agent.h"     // 新架构:Agent 注册表
#include "../../agent/product/session/session.h"  // Session::isRunning/cancel
#include "../../agent/product/subagent/sub_agent_registry.h"  // 子 Agent 级联取消

#include <cstdlib>
#include <string>

namespace midware {
// ---- chat session 类 cmd 入口拆 helper：每个 ≤50 行 ----
// handleChatStart     : chat_start（定义在 bridge_chat_start.cpp：装配 + 起 run 的主流程）
// handleChatCancel    : chat_cancel（仅 cancel，不 join、不移除）
// handleChatStatus    : chat_status（纯查询）
// handleCreateSession : create_session（可选 prefix → setSessionWindow）
// handleDestroySession: destroy_session（teardown + ok）
// handleListSessions  : list_sessions（按 started_at 升序）
// 协议参数索引（与 dispatch 主入口保持一致）：
//   [1]=cmd [2]=content/"" [3]="" [4]=reqId [5]=sessionId
//   create_session 的 [4] 在 sid 为空时也作为 fallback sessionId。
// 返回 true = 已处理；false = 该 cmd 不在本子分发器职责内。

// 前向声明: dispatchAgentChatCmd 定义在 agent_chat.cpp（编译在 agent_product lib）
bool dispatchAgentChatCmd(const std::string& cmd,
                          const std::string& sessionId,
                          int reqId,
                          const std::string& content,
                          std::string& result);

// ---- chat session 类 cmd：sid 前缀解析（<wid>_<local> → window_id）----
void tryParseWindowIdPrefix(const std::string& sid, int& outWid) {
    outWid = 0;
    size_t us = sid.find('_');
    if (us == std::string::npos || us == 0 || us + 1 >= sid.size()) return;
    int w = atoi(sid.substr(0, us).c_str());
    if (w > 0) outWid = w;
}

// handleChatCancel：R-⑦改动2 —— 仅 cancel，不 join、不移除 session。
// done 由 run() 主循环下轮开头检查取消位后自然收口（reason='cancelled'）。
static bool handleChatCancel(const std::string& sessionId, int reqId,
                             std::string& result) {
    auto entry = SessionRegistry::instance().getSession(sessionId);
    if (!entry) {
        result = "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
                 ",\"msg\":\"session not found\"}";
        return true;
    }
    entry->cancelled = true;
    if (auto* session = agent::product::Agent::instance().getSession(entry->registry_sid)) {
        session->cancel();
    }
    // 级联取消该父会话下在飞的子 Agent：它们收口时落 runstatus=4（已中断可恢复），
    // 用户说「继续」时调度者可用 agent_resume 接着跑。
    const int killed = agent::product::subagent::cancelSubAgentsOf(entry->registry_sid);
    Log("chat_cancel sid=%s reqId=%d registry_sid=%s subagents_cancelled=%d",
        sessionId.c_str(), reqId, entry->registry_sid.c_str(), killed);
    result = "{\"ok\":true,\"reqId\":" + std::to_string(reqId) +
             ",\"msg\":\"cancelling\"}";
    return true;
}

// handleChatStatus：F2 纯查询 session 状态（前端轮询用，无副作用）。
// status 三态：idle / running / cancelling（参 detail 见 BackfillHistoryOnce 注释）。
static bool handleChatStatus(const std::string& sessionId, int reqId,
                             std::string& result) {
    auto entry = SessionRegistry::instance().getSession(sessionId);
    if (!entry) {
        result = "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
                 ",\"msg\":\"session not found\"}";
        return true;
    }
    bool isRun = entry->round_active.load(std::memory_order_acquire);
    if (!isRun) {
        if (auto* session = agent::product::Agent::instance().getSession(entry->registry_sid)) {
            isRun = session->isRunning();
        }
    }
    const char* status = isRun ? (entry->cancelled ? "cancelling" : "running") : "idle";
    Log("chat_status sid=%s reqId=%d registry_sid=%s isRunning=%d status=%s",
        sessionId.c_str(), reqId, entry->registry_sid.c_str(), (int)isRun, status);
    result = "{\"ok\":true,\"reqId\":" + std::to_string(reqId) +
             ",\"sessionId\":\"" + JsonEscape(sessionId) +
             "\",\"status\":\"" + status +
             "\",\"current_task\":\"" + JsonEscape(entry->current_task) +
             "\",\"started_at_ms\":" + std::to_string(entry->started_at_ms) +
             ",\"isRunning\":" + (isRun ? "true" : "false") + "}";
    return true;
}

static bool handleCreateSession(CefRefPtr<CefProcessMessage> msg,
                                CefRefPtr<CefFrame> frame,
                                const std::string& sessionId,
                                int reqId,
                                std::string& result) {
    // handleCreateSession：创建 session + 回写 window_id。
    // sessionId 来源优先级：[5]=sessionId > [4]=reqId 占位 > frame identifier。
    // D66（2026-10-11 用户报 console "create_session 超时"）：reqId 必须贯通到回包。
    //   前端 bridgeCreateSession 用 reqId 登记 pending（bridge.js::registerPending），
    //   onCppResult 只在 `res.reqId != null && res.sessionId != null` 时才路由 resolve。
    auto args = msg->GetArgumentList();
    std::string newSid = sessionId;
    if (newSid.empty()) newSid = cefToUtf8(args->GetString(4));
    if (newSid.empty()) newSid = FrameIdentifierAsString(frame);
    std::string created = SessionRegistry::instance().createSession(newSid);
    if (created.empty()) {
        result = "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
                 ",\"msg\":\"create_session: empty sessionId\"}";
        return true;
    }
    int w = 0;
    tryParseWindowIdPrefix(created, w);
    if (w > 0) {
        SessionRegistry::instance().setSessionWindow(created, w);
        Log("create_session sid=%s wid=%d (prefix)",
            created.c_str(), w);
    }
    Log("create_session sid=%s", created.c_str());
    result = "{\"ok\":true,\"reqId\":" + std::to_string(reqId) +
             ",\"sessionId\":\"" + JsonEscape(created) + "\"}";
    return true;
}

// handleDestroySession：调 SessionRegistry::destroySession（内部走 TeardownEntry 后台线程）。
// D66：同 create_session —— reqId 贯通，否则前端 bridgeDestroySession 5s 超时。
static bool handleDestroySession(const std::string& sessionId,
                                 int reqId,
                                 std::string& result) {
    // 先取消在飞的子 Agent：父会话都没了，子 Agent 不该继续跑。
    agent::product::subagent::cancelSubAgentsOf(sessionId);
    bool ok = SessionRegistry::instance().destroySession(sessionId);
    Log("destroy_session sid=%s ok=%d", sessionId.c_str(), (int)ok);
    result = "{\"ok\":" + std::string(ok ? "true" : "false") +
             ",\"reqId\":" + std::to_string(reqId) +
             ",\"sessionId\":\"" + JsonEscape(sessionId) + "\"}";
    return true;
}

// handleListSessions：列所有 session（按 started_at 升序）。
// D66：同上 —— reqId 贯通。
static bool handleListSessions(int reqId, std::string& result) {
    auto list = SessionRegistry::instance().listSessions();
    std::string rows = "[";
    bool first = true;
    for (auto& e : list) {
        if (!first) rows += ",";
        first = false;
        rows += "{\"sessionId\":\"" + JsonEscape(e->session_id) +
                "\",\"task\":\"" + JsonEscape(e->current_task) +
                "\",\"started_at\":" + std::to_string(e->started_at_ms) + "}";
    }
    rows += "]";
    result = "{\"ok\":true,\"reqId\":" + std::to_string(reqId) +
             ",\"sessions\":" + rows + "}";
    return true;
}

// handleEventServerInfo：WS 事件通道的接入信息（端口 / 路径 / 开关 / 缓冲参数 / 握手令牌）。
// 前端启动时问一次拿端口（比注入全局变量更确定：服务器可能比渲染进程晚起）。
// ws_enabled=false ⇒ 前端退回 CEF JS 桥（老路径仍可用）。
static bool handleEventServerInfo(int reqId, std::string& result) {
    const auto& cfg = midware::AgentConfig::instance();
    const int port = HttpEventsServer::instance().boundPort();
    const bool wsOn = cfg.webview_ws_events && port > 0;
    result = "{\"ok\":true,\"reqId\":" + std::to_string(reqId) +
             ",\"port\":" + std::to_string(port) +
             ",\"ws_enabled\":" + (wsOn ? "true" : "false") +
             ",\"ws_path\":\"/ws\"" +
             ",\"ws_buffer_frames\":" + std::to_string(cfg.webview_ws_buffer_frames) +
             ",\"ws_buffer_bytes\":" + std::to_string(cfg.webview_ws_buffer_bytes) +
             ",\"ws_token\":\"" + JsonEscape(HttpEventsServer::instance().wsToken()) + "\"}";
    return true;
}

// handleSetEventChannel：前端切换事件通道（ws / cef）。
// 🔴 切换**立即生效**：事件出口每次分发时读当前模式 ⇒ 不必重启会话、不必断连。
// mode: "ws"（主通道，前端已连上 ws://）/ "cef"（兜底，走 window.onCppEvent 注入）。
static bool handleSetEventChannel(CefRefPtr<CefProcessMessage> msg, int reqId, std::string& result) {
    std::string argsJson;
    if (msg && msg->GetArgumentList() && msg->GetArgumentList()->GetSize() >= 3) {
        argsJson = cefToUtf8(msg->GetArgumentList()->GetString(2));
    }
    const std::string mode = midware::JsonGet(argsJson, "mode");
    auto& srv = HttpEventsServer::instance();
    if (mode == "ws") {
        srv.setEventChannel(HttpEventsServer::EventChannel::Ws);
    } else if (mode == "cef") {
        srv.setEventChannel(HttpEventsServer::EventChannel::Cef);
    } else {
        result = "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
                 ",\"msg\":\"set_event_channel: mode 必须是 ws 或 cef\"}";
        return true;
    }
    Log("set_event_channel mode=%s", mode.c_str());
    result = "{\"ok\":true,\"reqId\":" + std::to_string(reqId) +
             ",\"mode\":\"" + mode + "\"}";
    return true;
}

// 失败回包最小实现（不依赖 project_bridge.cpp 匿名 ns 的 errRes —— memc 主程序链不链 project_bridge）
//   形如 {"ok":false,"reqId":N,"msg":"...","reason":"..."} 与 project_bridge.cpp::errRes 同；
//   msg / reason 做 JSON 转义（仅 " 与 \ 与控制字符）；agent_chat 分支取 args[2] = content。
bool dispatchChatSessionCmd(const std::string& cmd,
                            CefRefPtr<CefProcessMessage> msg,
                            CefRefPtr<CefFrame> frame,
                            const std::string& sessionId,
                            int reqId,
                            std::string& result) {
    if (cmd == "chat_start")      return handleChatStart(msg, frame, sessionId, reqId, result);
    if (cmd == "chat_cancel")     return handleChatCancel(sessionId, reqId, result);
    if (cmd == "chat_status")     return handleChatStatus(sessionId, reqId, result);
    if (cmd == "create_session")  return handleCreateSession(msg, frame, sessionId, reqId, result);
    if (cmd == "destroy_session") return handleDestroySession(sessionId, reqId, result);
    if (cmd == "list_sessions")   return handleListSessions(reqId, result);
    if (cmd == "event_server_info") return handleEventServerInfo(reqId, result);
    if (cmd == "set_event_channel") return handleSetEventChannel(msg, reqId, result);
    if (cmd == "agent_chat") {
        std::string content;
        if (msg && msg->GetArgumentList() && msg->GetArgumentList()->GetSize() >= 3) {
            auto args = msg->GetArgumentList();
            content = cefToUtf8(args->GetString(2));
        }
        return ::midware::dispatchAgentChatCmd(cmd, sessionId, reqId, content, result);
    }
    return false;
}

// ==================== js_bridge 命令分发 ====================


} // namespace midware

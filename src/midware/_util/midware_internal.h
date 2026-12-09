// midware_internal.h —— src/midware 内部私有头(仅同目录 cpp 可见)
// Phase 9: 移除对 agent::LLMLoopPlanner / agent::IPlannerObserver 的依赖;
// ChatRunCtx 不再持有 planner / sink shared_ptr(由 Session 内部管)。
#pragma once

#include "midware.h"
#include "../config/agent_config.h"   // midware::LogPaths(mirrorFromMidware 入参)

#include "include/cef_frame.h"
#include "include/cef_task.h"
#include "include/cef_process_message.h"

#include <functional>
#include <memory>
#include <string>

namespace midware {

// ---- ExecResultTask ----
// 把 JS 字符串投递到 TID_UI 上 frame->ExecuteJavaScript。
// 一次性执行 / 长驻执行 / chat 事件回推共用。定义在 chat_assemble_run.cpp。
class ExecResultTask : public CefTask {
public:
    std::string js_;
    CefRefPtr<CefFrame> frame_;
    ExecResultTask(const std::string& js, CefRefPtr<CefFrame> f) : js_(js), frame_(f) {}
    virtual void Execute() override;
    IMPLEMENT_REFCOUNTING(ExecResultTask);
};

// ---- ChatRunCtx ----
// runSession 包装线程参数(新架构:不再持 planner/sink shared_ptr)。
// 由 Session 自己管事件订阅;midware 只持 frame + 任务文本 + 库 id 快照。
struct ChatRunCtx {
    std::string session_id;
    std::string registry_sid;
    std::string task_text;
    int req_id = 0;
    // 本轮的 messagelist 行 id(chat_start 装配期预插的 user 行);0 = 未接库/预插失败
    long long msg_id = 0;
    bool cancelled = false;
    // 收尾生成 <changelist> XML,供 BackfillHistoryOnce 写入 messagelist.file_changes;
    // 为空 = 本轮不写该列。Phase 9 后续 midware EventBus handler 聚合。
    std::function<std::string()> build_file_changes;
    CefRefPtr<CefFrame> frame_for_thread() { return frame_; }
    CefRefPtr<CefFrame> frame_;
};

// ---- PostJsToFrame ----
// 跨线程安全:把"推到 frame"封装到 std::function。
// 内部调 CefPostTask(TID_UI, new ExecResultTask(js, frame))。
void PostJsToFrame(CefRefPtr<CefFrame> frame, const std::string& sid,
                   const std::string& ev_json, const std::string& js);

// ---- RunAgentSessionAndPostDone ----
// 把"Session::runTask + done 回推 + history 回填"塞进 std::thread。
// 新架构:Session::runTask 走 EventBus 路径,midware 通过订阅 + onTextDelta 累积。
// 定义在 chat_assemble_run.cpp。
void RunAgentSessionAndPostDone(ChatRunCtx ctx, CefRefPtr<CefFrame> frame);

// ---- mirrorFromMidware / AssembleChatSession ----
// chat_start 主装配 helpers。定义在 chat_assemble.cpp。
agent::infra::AgentLogPaths mirrorFromMidware(const midware::LogPaths& lp);
// 装配 = 拿/建 Session + 灌 ctx(llm/log_paths/project_dir) + 启动 MCP + 订阅 EventBus。
// 失败时填 outResult 并返回非空 err。
std::string AssembleChatSession(const std::shared_ptr<SessionEntry>& entry,
                                AgentConfig& acfg, CefRefPtr<CefFrame> frame,
                                ChatRunCtx* ctxForSinkCarry);

// ---- InjectSessionId ----
// 把 innerJson(已是 JSON 片段,{...} 对象或 [...] 数组)包成携带 sessionId 的对象。
// 定义在 chat_assemble.cpp。
std::string InjectSessionId(const std::string& sid, const std::string& innerJson);

// 定义在 midware_util.cpp。
std::string sessionHistoryPath(const std::string& sid);
std::string sessionHistoryReadPath(const std::string& sid);

// sanitizeSidForFilename: 定义在 midware_util.cpp。
std::string sanitizeSidForFilename(const std::string& sid);
// tryParseWindowIdPrefix: 定义在 bridge_dispatch.cpp。
void tryParseWindowIdPrefix(const std::string& sid, int& outWid);

// ---- bridge_dispatch 内部子分发器 ----
class BridgeClient;
bool dispatchInterpreterCmd(const std::string& cmd,
                            CefRefPtr<CefProcessMessage> msg,
                            CefRefPtr<CefFrame> frame,
                            const std::string& sessionId,
                            std::string& result);
bool dispatchProcControlCmd(const std::string& cmd,
                            CefRefPtr<CefProcessMessage> msg,
                            CefRefPtr<CefFrame> frame,
                            const std::string& sessionId,
                            std::string& result);
bool dispatchChatSessionCmd(const std::string& cmd,
                            CefRefPtr<CefProcessMessage> msg,
                            CefRefPtr<CefFrame> frame,
                            const std::string& sessionId,
                            int reqId,
                            std::string& result);
// handleChatStart: 定义在 bridge_chat_start.cpp（chat_start 的装配 + 起 run 主流程）。
bool handleChatStart(CefRefPtr<CefProcessMessage> msg,
                     CefRefPtr<CefFrame> frame,
                     const std::string& sessionId,
                     int reqId,
                     std::string& result);
bool dispatchProjectCmd(const std::string& cmd,
                        CefRefPtr<CefProcessMessage> msg,
                        const std::string& sessionId,
                        int reqId,
                        std::string& result);
std::string FrameIdentifierAsString(CefRefPtr<CefFrame> frame);

} // namespace midware

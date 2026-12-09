// chat_round_launcher.cpp —— 起一轮 run 的装配链（chat_start 与后端队列续跑共用）。
// 从 bridge_chat_start.cpp 抽出：后端自动续跑与前端 chat_start 必须走**同一条**起轮路径，
// 否则两边的预检/预插/删队列行为会各自漂移（队列行删不掉、user 行没预插等）。
#include "chat_round_launcher.h"

#include "../_util/midware_internal.h"  // ChatRunCtx / AssembleChatSession / RunAgentSessionAndPostDone
#include "../config/session_store.h"     // 预插 user 行 / 读 tasksteps / 删已消费队列行

#include "../../agent/product/agent.h"     // Agent 注册表（busy 预检）
#include "../../agent/product/session/session.h"  // Session::isRunning
#include "../../utils/support/thread_guard.h"       // 线程体统一防崩护栏

#include <cstdlib>
#include <string>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#endif

namespace midware {

// 用户「插入」的补充信息在 prompt 里的分隔标记（并入本轮上下文，不进 messagelist 的 user 行）。
inline constexpr const char* kInsertMsgMarker = "【用户插入的补充信息】\n";

static bool precheckChatStartBusy(const std::shared_ptr<SessionEntry>& entry,
                                  int reqId, const std::string& content,
                                  std::string& outResult) {
    // chat_start busy 前置检查（A-2 修复）：
    //   在 entry 已是 running 状态时，立即回 {ok:true, started:true, busy:true}。
    //   不写 pending_task / req_id —— 不发起新 run，避免污染 session。
    //   本轮带过来的队列消费信息一并丢弃（没起 run ⇒ 没消费 ⇒ 不能删队列行）。
    //   outResult 由调用方负责 InjectSessionId 后推 frame。
    // 返回 true 表示前置 busy 命中（outResult 已填，调用方应直接 return true）。
    // 🔴 忙的判据 = midware 级 round_active **或** agent 的 Session::isRunning()：
    //    round_active 在「起轮决定」那一刻就置位 ⇒ 不会出现「决定起轮了但状态还没亮」的窗口
    //    （那个窗口会让队列续跑把同一个队首起两轮）。
    bool busy = entry->round_active.load(std::memory_order_acquire);
    if (!busy) {
        auto* session = agent::product::Agent::instance().getSession(entry->registry_sid);
        busy = session && session->isRunning();
    }
    if (!busy) return false;
    Log("[midware] chat_start sid=%s reqId=%d task_len=%zu assemble=busy(pre-check)",
        entry->session_id.c_str(), reqId, content.size());
    entry->queue_ids.clear();
    entry->insert_msg.clear();
    outResult = "{\"ok\":true,\"reqId\":" + std::to_string(reqId) +
                ",\"started\":true,\"busy\":true,\"msg\":\"session is busy\"}";
    return true;
}

static bool tryAssembleChatSession(const std::shared_ptr<SessionEntry>& entry,
                                   AgentConfig& acfg, CefRefPtr<CefFrame> frame,
                                   int reqId, const std::string& content,
                                   ChatRunCtx* ctxForSinkCarry,
                                   std::string& outResult) {
    // chat_start assemble 段：调 AssembleChatSession；失败时 outResult 已填。
    // 返回 true = assemble ok；false = assemble 失败（outResult 已填 error JSON）。
    // ctxForSinkCarry：PR 7.1.3 保活位 —— 装配期构造的 PlannerSink 存进该 ctx（本函数不接管生命周期，
    // 由 LaunchChatRound 再把它 move 进 worker 线程）。装配本身不需要它，只是顺路带出去。
    std::string asmErr = AssembleChatSession(entry, acfg, frame, ctxForSinkCarry);
    if (asmErr.empty()) return true;
    Log("[midware] chat_start sid=%s reqId=%d task_len=%zu assemble=error msg=%s",
        entry->session_id.c_str(), reqId, content.size(), asmErr.c_str());
    outResult = "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
                ",\"msg\":\"" + JsonEscape(asmErr) + "\"}";
    return false;
}

// 跨平台 spawn：把 ChatRunCtx 塞到后台线程跑 RunAgentSessionAndPostDone。
// 失败时 outResult 已填 error JSON，调用方应直接 return。
// Windows 端用 CreateThread + SetThreadDescription；Linux 用 std::thread + detach。
#ifdef _WIN32
static void spawnAgentRunThreadWin(ChatRunCtx ctx, const std::string& sid,
                                   int reqId, std::string& outResult) {
    ChatRunCtx* ctxHeap = new ChatRunCtx(std::move(ctx));
    std::string thName = std::string("agent:") + sid;
    if (thName.size() > 15) thName.resize(15);
    HANDLE th = CreateThread(NULL, 0,
        [](LPVOID p) -> DWORD {
            ChatRunCtx* c = static_cast<ChatRunCtx*>(p);
            // 🔴 **必须捕获所有异常**：线程体里逃出去的异常 ⇒ std::terminate ⇒ **整个 memoc 进程崩**
            //   （不是本轮失败，是整个程序没了）—— 2026-11-01 02:53 的崩溃根因（dump 调用栈
            //   = Session::runTask → Core::runTask → terminate → abort，栈底 BaseThreadInitThunk）。
            //   兜住后：记 warn 日志 + 落 oplogs ⇒ 错误可查、进程活着。
            memoc::util::thread_guard::Context gctx;
            gctx.module = "chat_run";
            gctx.conversation = c->session_id;
            gctx.detail = "reqId=" + std::to_string(c->req_id);
            memoc::util::thread_guard::run(gctx, [c]() {
                RunAgentSessionAndPostDone(std::move(*c), c->frame_for_thread());
            }, [](const std::string& module, const std::string& what) {
                WriteErrorLog("[%s] run 线程异常已兜住（进程未崩）: %s",
                              module.c_str(), what.c_str());
            });
            delete c;
            return 0;
        }, ctxHeap, 0, NULL);
    if (!th) {
        delete ctxHeap;
        WriteErrorLog("chat_start: CreateThread failed sid=%s reqId=%d err=%lu",
                      sid.c_str(), reqId, GetLastError());
        outResult = "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
                    ",\"msg\":\"thread spawn failed\"}";
        return;
    }
    HMODULE hK32 = GetModuleHandleW(L"kernel32.dll");
    if (hK32) {
        typedef HRESULT (WINAPI *PFNSetThreadDescription)(HANDLE, PCWSTR);
        auto pfn = reinterpret_cast<PFNSetThreadDescription>(
            GetProcAddress(hK32, "SetThreadDescription"));
        if (pfn) {
            std::wstring wname(thName.begin(), thName.end());
            (void)pfn(th, wname.c_str());
        }
    }
    CloseHandle(th);
}
#endif

// POSIX/Linux 端 spawn：std::thread + detach。
// 按批次5 A-4 决议"pthread_setname_np 不动"——保持 KISS（Linux detach 后 pthread 立即回收）。
// 失败时 outResult 已填 error JSON。
static void spawnAgentRunThreadPosix(ChatRunCtx ctx, CefRefPtr<CefFrame> frame,
                                     const std::string& sid, int reqId,
                                     std::string& outResult) {
    try {
        std::thread([ctx = std::move(ctx), frame]() mutable {
            // 🔴 同 Windows 版：线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个进程崩。
            memoc::util::thread_guard::Context gctx;
            gctx.module = "chat_run";
            gctx.conversation = ctx.session_id;
            gctx.detail = "reqId=" + std::to_string(ctx.req_id);
            memoc::util::thread_guard::run(gctx, [&]() {
                RunAgentSessionAndPostDone(std::move(ctx), frame);
            }, [](const std::string& module, const std::string& what) {
                WriteErrorLog("[%s] run 线程异常已兜住（进程未崩）: %s",
                              module.c_str(), what.c_str());
            });
        }).detach();
    } catch (const std::system_error& e) {
        WriteErrorLog("chat_start: thread spawn failed sid=%s reqId=%d err=%s",
                      sid.c_str(), reqId, e.what());
        outResult = "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
                    ",\"msg\":\"thread spawn failed\"}";
        return;
    }
}

// 跨平台 spawn 调度：按平台调 spawnAgentRunThreadWin / spawnAgentRunThreadPosix。
// 失败时 outResult 已填 error JSON。
static void spawnAgentRunThread(ChatRunCtx ctx, const std::string& sid,
                                int reqId, CefRefPtr<CefFrame> frame,
                                std::string& outResult) {
#ifdef _WIN32
    spawnAgentRunThreadWin(std::move(ctx), sid, reqId, outResult);
#else
    spawnAgentRunThreadPosix(std::move(ctx), frame, sid, reqId, outResult);
#endif
}

// chat_start 成功回包：{ok:true, started:true, mcp_status}
// entry->mcp_status 在 AssembleChatSession 里 StartMCPSessionIfNeeded 写入。
static std::string buildChatStartOkResult(int reqId, const std::string& mcp_status) {
    std::string status = mcp_status.empty() ? std::string("off") : mcp_status;
    return "{\"ok\":true,\"reqId\":" + std::to_string(reqId) +
           ",\"started\":true,\"mcp_status\":\"" + JsonEscape(status) + "\"}";
}

static void fillChatRunCtx(ChatRunCtx& ctx, const std::shared_ptr<SessionEntry>& entry,
                           const std::string& task_text, int reqId) {
    // G-4 修复：把"构造 ChatRunCtx + 清理 entry->cancelled"封装到一个 helper。
    // 返回的 ctx 已就绪，可直接 spawnAgentRunThread(std::move(ctx), ...)。
    // wasCancelled 语义：上一轮若处于取消态，ctx.cancelled 保留下来让 run 走 cancelled reason。
    // PR 7.1.3 改动：由"返回新 ctx"改为"就地填充已有 ctx"。原因是装配期（AssembleChatSession →
    // BuildAndAttachPlannerSink）要把 PlannerSink 存进 ctx.sink 保活到 worker 结束，
    // 而装配发生在 ctx 构造之前 —— 若此处再返回一个新 ctx，装配期存进去的 sink 就被整体覆盖丢掉，
    // IAgentLoop 的 observer_ 会指向已析构的 sink（首次 token 回调即 use-after-free）。
    // 本函数**不动** ctx.sink（保活位由装配段负责）。
    bool wasCancelled = entry->cancelled;
    entry->cancelled = false;
    ctx.session_id   = entry->session_id;
    ctx.registry_sid = entry->registry_sid;
    ctx.task_text    = task_text;
    ctx.req_id       = reqId;
    ctx.cancelled    = wasCancelled;
    ctx.frame_       = nullptr;
}

static long long preinsertUserMessage(const std::shared_ptr<SessionEntry>& entry,
                                     const std::string& content) {
    // v1.15.4（B 方案）：chat_start 装配成功后、起 run 之前预插本轮 user 的 messagelist 行。
    // 为什么必须预插：运行期 roundlist/toolcalls/oplogs 的 messageId 取 latestMessageId(会话)
    //   = SELECT MAX(id) —— user 行若等到任务结束才插，运行期取到的是 0（会话首个任务）
    //   或上一个任务的 id（后续任务），即用户报的「messageId 全 0 / 陈旧错值」。
    //   预插后 latestMessageId 恒 = 本轮行 ⇒ 运行期各写入点一行不用改。
    // 未接库（db_project_id<0）→ 纯内存会话，不插行，返回 0（不造假）。
    // 返回本轮行 id（0 = 未插/失败）；调用方把它存进 **per-run 快照** ChatRunCtx::msg_id，
    // 不让它落进 entry（跨轮共享槽 → 竞态下会写到别人的行）。
    if (entry->db_project_id < 0 || entry->db_session_id <= 0) return 0;
    std::string err;
    long long mid = 0;
    if (!session_store::appendTurn(entry->db_project_id, entry->db_session_id, entry->session_id,
                                                0, "user", content, "ok", &err, &mid,
                                                      {}, entry->model_resolved)) {
        WriteErrorLog("chat_start: 预插 user 行失败 sid=%s : %s",
                      entry->session_id.c_str(), err.c_str());
        return 0;
    }
    return mid;
}

// chat_start spawn 失败时收口预插的 user 行（runstatus→2，result 空）—— 本轮不会有 run，
// 不收口的话该行 runstatus 恒 1、会话状态永远卡在「running」。失败只 warn（本轮已注定失败，
// 不再制造第二条错误路径）。
static void closePreinsertedOnSpawnFail(const std::shared_ptr<SessionEntry>& entry,
                                        long long run_msg_id) {
    if (run_msg_id <= 0) return;
    std::string e;
    if (!session_store::setTurnResult(entry->db_project_id, entry->session_id, run_msg_id,
                                      "", "", &e)) {
        WriteErrorLog("chat_start: spawn 失败收口 user 行失败 sid=%s : %s",
                      entry->session_id.c_str(), e.c_str());
    }
}

static std::string buildTaskText(AgentConfig& acfg, const std::shared_ptr<SessionEntry>& entry,
                                 const std::string& content) {
    // 拼本轮 task 文本。
    // 历史**不在这里拼**:agent 的 DialogSession 会从库里读成结构化消息(user/assistant 交替),
    // 这里再拼一遍会让同一段对话在 prompt 里出现两次(模型会当成用户把同一句话问了两遍)。
    // 需求4（决策 D2）：把本会话最新一份 tasksteps 原文原样追加进 user。空值短路 —— 库中无 tasksteps
    // （新会话 / 从未产出过）时 task 与不追加逐字节一致（向后兼容）。只读、只拼，不重排/不改写/不截取单步；
    // 取库而不是 entry 暂存，这样跨任务也沿用上一轮的最新步骤。
    std::string task = acfg.buildTask(content);
    if (!entry->insert_msg.empty())
        task += std::string("\n\n") + kInsertMsgMarker + entry->insert_msg;
    if (!entry->images_note.empty()) task += std::string("\n\n") + entry->images_note;
    if (entry->db_project_id < 0) return task;
    std::string tsErr;
    const std::string ts =
        session_store::latestTaskSteps(entry->db_project_id, entry->session_id, &tsErr);
    if (!ts.empty()) task += "\n\n" + ts;
    return task;
}

// 新一轮的 per-run 状态清零：PlannerSink 的 section / exchange 回调随后往里覆盖写或累加。
static void resetRoundState(const std::shared_ptr<SessionEntry>& entry, const std::string& content,
                            int reqId) {
    entry->pending_task = content;
    entry->current_task = content;
    entry->assistant_stream_text.clear();
    entry->latest_tasksteps_text.clear();
    entry->acc_usage_tokens = 0;
    entry->acc_completion_tokens = 0;
    entry->acc_latency_ms = 0;
    entry->req_id = reqId;
}

// 本轮消费掉的队列行：run 起来后删掉 ⇒ 已发生 / 正在发生的自然不在队列列表里、不可删。
// 只在 run 真的起来后才删：起不来 ⇒ 消息仍在队列里等下一轮（不丢）。
static void removeConsumedQueueItems(const std::shared_ptr<SessionEntry>& entry) {
    if (!entry || entry->queue_ids.empty()) return;
    if (entry->db_project_id < 0 || entry->db_session_id <= 0) {
        // 🔴 不能静默：会话没接库 ⇒ 队列行永远删不掉 ⇒ 前端「待发队列」面板会一直挂着这条。
        WriteErrorLog("chat_start: 队列项删不掉（会话未接库 pid=%lld sid=%lld）cid=%s 项数=%zu",
                      entry->db_project_id, entry->db_session_id,
                      entry->session_id.c_str(), entry->queue_ids.size());
        entry->queue_ids.clear();
        return;
    }
    std::string err;
    if (!session_store::removeQueueItems(entry->db_project_id, entry->db_session_id,
                                         entry->queue_ids, &err)) {
        WriteErrorLog("chat_start: 清理已消费队列项失败 sid=%s : %s",
                      entry->session_id.c_str(), err.c_str());
    }
    entry->queue_ids.clear();
}

bool LaunchChatRound(const std::shared_ptr<SessionEntry>& entry, AgentConfig& acfg,
                     CefRefPtr<CefFrame> frame, const std::string& content, int reqId,
                     std::string& outResult) {
    // 起一轮的执行段：
    //   busy 预检 → assemble → 写 pending_task / req_id → 准备 ctx → spawn → 成功回包
    // 返回的 outResult JSON 由调用方负责 InjectSessionId 后推 frame。
    // PR 7.1.3：ctx 必须先于装配存在 —— 装配段要把 PlannerSink 存进 ctx.sink 保活到 worker 结束，
    // 所以 ctx 在装配前就建出来、装配后只填其余字段（fillChatRunCtx 不动 sink）。
    // 本轮起轮用的 frame 记进 entry ⇒ 后端自动续跑（队列消费）能沿用同一窗口推事件。
    if (!entry) return false;
    entry->last_frame = frame;
    if (precheckChatStartBusy(entry, reqId, content, outResult)) return false;
    ChatRunCtx ctx;
    if (!tryAssembleChatSession(entry, acfg, frame, reqId, content, &ctx, outResult)) return false;
    const std::string task = buildTaskText(acfg, entry, content);
    resetRoundState(entry, content, reqId);
    const long long run_msg_id = preinsertUserMessage(entry, content);
    fillChatRunCtx(ctx, entry, task, reqId);
    ctx.msg_id = run_msg_id;
    ctx.frame_ = frame;
    // 🔴 「有一轮在飞」**同步**置位（不等 agent 线程）：忙的判据、chat_status 的状态、
    //    队列续跑的串行判定都靠它 ⇒ 起轮决定与状态可见之间不能有窗口。
    entry->round_active.store(true, std::memory_order_release);
    spawnAgentRunThread(std::move(ctx), entry->session_id, reqId, frame, outResult);
    if (!outResult.empty()) {
        entry->round_active.store(false, std::memory_order_release);
        closePreinsertedOnSpawnFail(entry, run_msg_id);
        entry->queue_ids.clear();
        entry->insert_msg.clear();
        return false;
    }
    removeConsumedQueueItems(entry);
    outResult = buildChatStartOkResult(reqId, entry->mcp_status);
    Log("[midware] chat_start sid=%s reqId=%d task_len=%zu assemble=ok(detached) mcp_status=%s",
        entry->session_id.c_str(), reqId, task.size(), entry->mcp_status.c_str());
    return true;
}

}  // namespace midware

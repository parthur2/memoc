// chat_assemble_run.cpp — chat 运行线程 + done 收口 + 事件回推 helpers(新架构版)
// Session::runTask(input) 同步跑完；事件流由 midware 订阅 EventBus 累积，
// done 收口从 Session::round 拿最终正文。
#include "../_util/midware.h"
#include "../_util/midware_internal.h"
#include "support/section_text.h"         // section 协议块解析(XML/JSON 两种形态 + 围栏容错)
#include "../_util/uipc_emit.h"
#include "../config/session_store.h"
#include "../http/http_events.h"
#include "../_util/text_truncate.h"
#include "../../agent/product/agent.h"
#include "../../agent/product/session/session.h"
#include "../../agent/product/event/agent_event.h"
#include "../../agent/infra/llm/tool_text.h"   // 正文协议工具调用文本剥离(JSON/XML 双形态)
#include "../../uipc/ui_event_encode.h"
#include "../../utils/support/protocol_tag_filter.h"
#include "agent_event_handler.h"
#include "queue_pump.h"
#include "sub_agent_bridge.h"
#include "sub_agent_sink.h"

#include "include/cef_task.h"

#include <cctype>
#include <chrono>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace midware {

// ==================== ExecResultTask ====================
void ExecResultTask::Execute() {
    Log("ExecResultTask run: %s", midware::detail::truncateUtf8(js_, 400, "已截断").c_str());
    if (frame_) frame_->ExecuteJavaScript(js_, frame_->GetURL(), 0);
}

// ==================== PostJsToFrame ====================
// done 是 **RPC 回包**（走 window.onCppResult），不是 uipc 事件 ⇒ 不走事件出口。
void PostJsToFrame(CefRefPtr<CefFrame> frame, const std::string& sid,
                   const std::string& ev_json, const std::string& js) {
    if (!frame || js.empty()) return;
    CefPostTask(TID_UI, new ExecResultTask(js, frame));
}

static void EmitEventToChannel(CefRefPtr<CefFrame> frame, const std::string& sid,
                                const std::string& ev_json) {
    // ==================== EmitEventToChannel ====================
    // uipc 事件的唯一出口：按当前通道模式分发。
    //   WS 通道 → 写 per-sid 环形缓冲（带 seq），前端从 ws:// 收（可断线续传）；
    //   CEF 桥 → ExecuteJavaScript 注入 window.onCppEvent（WS 没起来时的兜底）。
    // 🔴 两条通道**互斥**：同一事件不会被渲染两次。
    auto& srv = HttpEventsServer::instance();
    if (srv.eventChannel() == HttpEventsServer::EventChannel::Ws) {
        srv.publishEvent(sid, ev_json);
        return;
    }
    if (!frame) return;
    const std::string js = "window.onCppEvent&&window.onCppEvent(" + ev_json + ")";
    CefPostTask(TID_UI, new ExecResultTask(js, frame));
}

// BindFrameEmitterForRun —— 把帧发射器绑到本次 run 的 sid 上，返回 RAII 守卫（析构时解绑槽位）。
// 🔴 按 sid 分槽(2026-10-24 修)：原来只有一个进程级单槽，两个会话并发跑时后启动的会抢走它、
//    先结束的收尾时又把它清空 ⇒ 另一个会话的后续事件(含 finish)全部丢失。
static ScopedFrameEmitter BindFrameEmitterForRun(CefRefPtr<CefFrame> frame, const std::string& sid) {
    SetFrameEmitterFor(sid, [frame, sid](const std::string& s, const std::string& ev_json) {
        EmitEventToChannel(frame, s, ev_json);
        // sid 仅用于诊断，本 lambda 已按 capture 限定会话
        (void)sid;
    });
    return ScopedFrameEmitter(sid);
}

// ==================== RunOutcome ====================
struct RunOutcome {
    bool ok = false;
    std::string summary;
    std::string errMsg;
    std::string reason;   // "completed" / "cancelled" / "busy" / "error" / "round_failed"
    std::string resultSummary;
    // 本次 run 是「本轮异常」收尾（LLM 调用失败 / 连续无完成信号 / guard 中断等），区别于「模型自然收尾」。
    // 🔴 失败收尾**不消费排队消息**：任务没做完 ⇒ 排队消息继续排队。
    bool failed = false;
};

// 错误分类:P1 升级。除了 busy 子串匹配,也按 std::exception 类型细分(invalid_argument / out_of_range /
// runtime_error / generic error),便于前端按 reason 走不同兜底提示。
// 优先 busy 子串检测(业务侧明确意图);再按 exception 类型细化。
static std::string classifyErrorReason(const std::string& errMsg, const std::exception* e = nullptr) {
    std::string eLow = errMsg;
    for (auto& c : eLow) c = (char)std::tolower((unsigned char)c);
    const bool isBusy =
        eLow.find("busy") != std::string::npos || errMsg.find("已在运行") != std::string::npos;
    if (isBusy) return "busy";
    if (e) {
        if (dynamic_cast<const std::invalid_argument*>(e)) return "invalid_argument";
        if (dynamic_cast<const std::out_of_range*>(e))     return "out_of_range";
        if (dynamic_cast<const std::runtime_error*>(e))    return "runtime_error";
    }
    return "error";
}

// 失败原因分类：把「本轮为什么失败」说清楚，**不要一律写「提前收尾」**。
// 🔴 2026-10-26 现场：真相是「第一轮空转 29 分钟 + 第二轮摆烂」，但错误文案统一写
//    「判定为提前收尾，任务未完成」⇒ 排查时完全看不出真实原因。
static std::string classifyRoundFailure(const std::string& errMsg) {
    if (errMsg.find("单轮生成超时") != std::string::npos) return "round_timeout";
    if (errMsg.find("重复输出") != std::string::npos) return "round_repeat";
    if (errMsg.find("未调用任何工具") != std::string::npos) return "round_no_signal";
    if (errMsg.find("LLM 调用失败") != std::string::npos) return "llm_failed";
    if (errMsg.find("检测到循环") != std::string::npos) return "guard_abort";
    return "round_failed";
}

// ==================== 调 Session::runTask 同步执行 ====================
// ---- runTaskCatching：执行 runTask 并把异常归类 ----
// session：目标 Session；task_text：本轮用户输入；wasCancelled：是否已取消；out：出参。
static void runTaskCatching(agent::product::Session* session, const std::string& task_text,
                            bool wasCancelled, RunOutcome* out) {
    try {
        // 新架构:Session::runTask(input) 同步执行完整个任务
        // 事件流由 midware 订阅 Bus 累积(Batch 4 接入)
        session->runTask(task_text);
        out->ok = !wasCancelled;
    } catch (const std::invalid_argument& e) {
        out->errMsg = e.what();
        out->reason = classifyErrorReason(out->errMsg, &e);
        out->ok = false;
    } catch (const std::out_of_range& e) {
        out->errMsg = e.what();
        out->reason = classifyErrorReason(out->errMsg, &e);
        out->ok = false;
    } catch (const std::runtime_error& e) {
        out->errMsg = e.what();
        out->reason = classifyErrorReason(out->errMsg, &e);
        out->ok = false;
    } catch (const std::exception& e) {
        out->errMsg = e.what();
        out->reason = classifyErrorReason(out->errMsg, &e);
        out->ok = false;
    } catch (...) {
        out->errMsg = "unknown exception";
        out->reason = "error";
        out->ok = false;
    }
}

// ---- RunAgentAndCollectResult：跑一轮并收口 ----
// handler 可空(为空时本函数保持纯 stub 行为,事件不累积 —— 兼容旧路径 / 单测)。
static RunOutcome RunAgentAndCollectResult(const ChatRunCtx& ctx, bool wasCancelled,
                                          AgentEventHandler* handler) {
    RunOutcome out;
    out.reason = wasCancelled ? "cancelled" : "completed";

    auto& agent = agent::product::Agent::instance();
    auto* session = agent.getSession(ctx.registry_sid);
    if (!session) {
        out.errMsg = "session not found: " + ctx.registry_sid;
        out.reason = "error";
        return out;
    }
    if (wasCancelled) session->cancel();

    // 本轮 user 行已由 midware 预插(messagelist)—— 把行 id 绑进 ctx:
    // 运行期 roundlist/toolcalls/oplogs 的 messageId 取它,助手正文由 midware 收口回写该行。
    if (ctx.msg_id > 0) {
        session->bindMessage(ctx.msg_id);
        session->bindTurnRowPersisted(true);
    }

    // 订阅 EventBus(Batch 4 接入),run 完后由调用方 detach
    std::vector<agent::product::AgentEventBus::Token> tokens;
    if (handler) tokens = handler->attach(session->events());

    runTaskCatching(session, ctx.task_text, wasCancelled, &out);

    // 收口:detach handler(避免 token 累积)
    if (handler) handler->detach(session->events(), tokens);

    if (!out.errMsg.empty() && out.reason.empty()) out.reason = classifyErrorReason(out.errMsg);
    return out;
}

// ==================== BuildDoneJson ====================
static std::string BuildDoneJson(const std::string& sid, int reqId, const RunOutcome& out) {
    if (!out.errMsg.empty()) {
        if (out.reason == "busy") {
            return "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
                   ",\"t\":\"done\",\"sessionId\":\"" + JsonEscape(sid) +
                   "\",\"reason\":\"busy\",\"content\":\"\",\"msg\":\"" + JsonEscape(out.errMsg) + "\"}";
        }
        return "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
               ",\"t\":\"done\",\"sessionId\":\"" + JsonEscape(sid) +
               "\",\"reason\":\"error\",\"content\":\"\",\"msg\":\"" + JsonEscape(out.errMsg) + "\"}";
    }
    if (out.reason == "cancelled") {
        return "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
               ",\"t\":\"done\",\"sessionId\":\"" + JsonEscape(sid) +
               "\",\"reason\":\"cancelled\",\"content\":\"\"}";
    }
    return "{\"ok\":true,\"reqId\":" + std::to_string(reqId) +
           ",\"t\":\"done\",\"sessionId\":\"" + JsonEscape(sid) +
           "\",\"reason\":\"completed\",\"content\":\"" + JsonEscape(out.summary) + "\"}";
}

// ==================== trimWs / stripEol ====================
static std::string trimWs(const std::string& s) {
    const auto sp = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    std::size_t b = 0, t = s.size();
    while (b < t && sp(s[b])) ++b;
    while (t > b && sp(s[t - 1])) --t;
    return s.substr(b, t - b);
}

static std::string stripEol(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

// ==================== persistTurn / BackfillHistoryOnce ====================

// ---- persistTurnUsage：usage 累加落库 ----
// 把本轮 token 用量与吞吐率写进 roundlist.usage；用完清零 entry 上的累加器。
// e：会话条目（累加器在 entry 上）；sid：会话 id；run_msg_id：本轮 user 行 id。
static void persistTurnUsage(const std::shared_ptr<SessionEntry>& e, const std::string& sid,
                             long long run_msg_id) {
    // 消息级用量口径 = 主会话各轮 + 该消息派生的所有子 Agent（唯一真源在 storage 层）。
    if (e->acc_usage_tokens > 0) {
        std::string ue;
        if (!session_store::recalcTurnUsage(e->db_project_id, sid, run_msg_id, &ue)) {
            WriteErrorLog("history_backfill usage 落库失败 sid=%s : %s", sid.c_str(), ue.c_str());
        }
    }
    e->acc_usage_tokens = 0;
    e->acc_completion_tokens = 0;
    e->acc_latency_ms = 0;
}
// ---- persistTurn：把本轮结果写进 messagelist ----
// 🔴 resultText（助手输出）**失败时也要写**（交接信息）⇒ 与 terminal 解耦。
// terminal 只管 file_changes / tasksteps 是否一起落库。
static void persistTurn(const std::shared_ptr<SessionEntry>& e, const std::string& sid,
                        const std::string& reason, bool terminal, const std::string& resultText,
                        const std::string& fileChangesXml, const std::string& resultSummary,
                        long long run_msg_id) {
    if (e->db_project_id < 0 || e->db_session_id <= 0) return;
    if (run_msg_id <= 0) {
        WriteErrorLog("history_backfill 跳过落库 sid=%s reason=%s : 本轮 user 行未预插",
                      sid.c_str(), reason.c_str());
        e->insert_msg.clear();
        return;
    }
    std::string err;
    if (!session_store::setTurnResult(e->db_project_id, sid, run_msg_id, resultText, resultSummary,
                                      &err)) {
        WriteErrorLog("history_backfill setTurnResult 失败 sid=%s : %s", sid.c_str(), err.c_str());
    }
    // 用户「插入」的补充信息 → roundlist.insert_msg（写到本轮第一行；UI 单独展示，不混进 user 行）。
    if (!e->insert_msg.empty()) {
        std::string ie;
        if (!session_store::setTurnInsertMsg(e->db_project_id, e->db_session_id, run_msg_id,
                                             e->insert_msg, &ie)) {
            WriteErrorLog("history_backfill insert_msg 落库失败 sid=%s : %s", sid.c_str(), ie.c_str());
        }
        e->insert_msg.clear();
    }
    if (terminal && !fileChangesXml.empty() &&
        !session_store::setFileChanges(e->db_project_id, sid, run_msg_id, fileChangesXml, &err)) {
        WriteErrorLog("history_backfill file_changes 失败 sid=%s : %s", sid.c_str(), err.c_str());
    }
    const std::string& tsXml = e->latest_tasksteps_text;
    if (terminal && !tsXml.empty() &&
        !session_store::setTaskSteps(e->db_project_id, sid, run_msg_id, tsXml, &err)) {
        WriteErrorLog("history_backfill tasksteps 失败 sid=%s : %s", sid.c_str(), err.c_str());
    }
    // usage 累加
    persistTurnUsage(e, sid, run_msg_id);
}

static void appendTerminalTurns(const std::shared_ptr<SessionEntry>& e, const std::string& asstText,
                                long long at_ms) {
    ChatTurn ut;
    ut.role  = "user";
    ut.text  = e->pending_task;
    ut.at_ms = at_ms;
    e->history.push_back(std::move(ut));
    ChatTurn at;
    at.role  = "assistant";
    at.text  = asstText;
    at.at_ms = at_ms;
    e->history.push_back(std::move(at));
}

// 自动标题写回:从助手正文取标题块 → conversationlist.title(仅当标题为空)。
// 写成功(=标题真变了)时广播 session_meta ⇒ 前端左栏会话行立刻换标题(零轮询、零 IPC 往返)。
static void writeBackAutoTitle(const std::shared_ptr<SessionEntry>& e, const std::string& rawText) {
    if (!e || e->db_project_id < 0 || e->db_session_id <= 0) return;
    const std::string title = memoc::util::section::parseTitle(rawText);
    if (title.empty()) return;
    std::string err;
    if (!session_store::setSessionTitleIfEmpty(e->db_project_id, e->db_session_id, title, &err)) {
        if (!err.empty()) {
            WriteErrorLog("auto-title 写回失败 sid=%s : %s", e->session_id.c_str(), err.c_str());
        }
        // 标题已存在（用户手改过 / 上一轮已生成）⇒ 不广播，前端已有标题
        return;
    }
    const long long now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::system_clock::now().time_since_epoch()).count();
    // msgs 传 0:前端当前只消费 title,不为此多查一次库。
    EmitSessionMeta(e->session_id, title, 0, now_ms / 1000);
}

static void BackfillHistoryOnce(const std::string& sid, int reqId, const std::string& reason,
                                const std::string& fileChangesXml,
                                const std::string& resultSummary, long long run_msg_id) {
    auto e = SessionRegistry::instance().getSession(sid);
    if (!e) return;
    const bool terminal = (reason == "completed" || reason == "cancelled");
    const int round_id = static_cast<int>(e->history.size() / 2) + 1;
    // 落库前用 stripAll 剥协议块(<section tp=tasksteps> / <section tp=settitle> 等,
    // XML 与 JSON 两种形态都认,```json 围栏连标记一起剥)
    // 否则 messagelist.result 列会带 <section> 标签,前端解析出错。
    // <resultsummary> 标签同样剥(内容保留在正文,摘要另存 result_summary 列)。
    //
    // 🔴 还要剥**正文里的工具协议文本**(JSON/XML 两种形态)：模型（minimax 系）被 prompt 教着
    //    把工具调用以 JSON 写进 content，流式原文里就有 {"name":"shell","arguments":{...}}
    //    ⇒ 不剥的话这段协议原文会原样进 messagelist，历史回放时又冒进气泡。
    //    协议形态由模型决定（tool_protocol.h）⇒ 用本会话实际在用的模型名来判。
    const std::string rawText = e->assistant_stream_text;
    const std::string modelInUse = e->model_in_use.empty() ? e->model_resolved : e->model_in_use;
    const std::string asstText = memoc::util::section::stripAll(
        memoc::util::stripProtocolTags(
            agent::infra::llm::stripToolCallText(rawText, modelInUse), {"resultsummary"}));
    // 🔴 失败收口也要给用户留**交接信息**（压缩摘要 = 内部 LLM 写的进度交接）。
    //    之前失败时 resultText 为空 ⇒ 界面上什么都看不到 ⇒ 几百轮的成果全丢
    //    （2026-10-26 现场：264 轮跑完，messagelist.result=0，而压缩摘要里
    //    明明写着「已完成第7-14章重写 / 下一步继续检查剩余章节」）。
    std::string resultText = terminal ? asstText : std::string();
    if (!terminal && !e->handoff_text.empty()) {
        resultText = e->handoff_text;
    }
    const long long at_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::system_clock::now().time_since_epoch())
                                .count();
    if (terminal) appendTerminalTurns(e, asstText, at_ms);
    persistTurn(e, sid, reason, terminal, resultText, fileChangesXml, resultSummary, run_msg_id);
    // 自动标题:从助手正文里取 <section tp=settitle ...>(或 JSON 形态)写回会话标题。
    // 标题写回后,后续轮次不再注入标题指令(判据见 chat_assemble.cpp::applyAutoTitlePrompt)。
    writeBackAutoTitle(e, rawText);
    e->pending_task.clear();
    Log("history_backfill sid=%s reqId=%d turns=%zu reason=%s round=%d stripped=%zu→%zu",
        sid.c_str(), reqId, e->history.size(), reason.c_str(), round_id,
        rawText.size(), asstText.size());
}

// ==================== PostUiEvent / RecordRunError ====================
static void PostUiEvent(CefRefPtr<CefFrame> frame, const std::string& sid, std::string enc) {
    std::string ev_json = stripEol(std::move(enc));
    EmitEventToChannel(frame, sid, ev_json);
}

static void RecordRunError(const std::string& sid, const std::string& reason, const std::string& errMsg,
                           long long message_id) {
    if (errMsg.empty()) return;
    auto e = SessionRegistry::instance().getSession(sid);
    if (!e || e->db_project_id < 0 || e->db_session_id <= 0) return;
    // 🔴 reason 段带上**失败分类**（round_timeout / round_repeat / round_no_signal / ...）
    //    ⇒ 排查时能一眼看出「这轮到底是超时、空转还是提前收尾」。
    std::string r = reason;
    if (reason == "round_failed") r = classifyRoundFailure(errMsg);
    const std::string content = "run reason=" + r + " | err=" + errMsg;
    std::string err;
    const long long base = session_store::countRounds(e->db_project_id, sid, &err);
    if (base < 0) {
        WriteErrorLog("oplogs append(run-error) 跳过 sid=%s : 基准不可用 %s", sid.c_str(), err.c_str());
        return;
    }
    if (!session_store::appendOpLog(e->db_project_id, sid, message_id,
                                    static_cast<int>(base + 1), "error", content, &err)) {
        WriteErrorLog("oplogs append(run-error) 失败 sid=%s : %s", sid.c_str(), err.c_str());
    }
}

// ==================== RunAgentSessionAndPostDone ====================
// 把 handler 累加器搬到 entry(供 BackfillHistoryOnce 落库);守卫中断时置失败。
static void MergeHandlerState(const std::shared_ptr<SessionEntry>& entry,
                              const std::shared_ptr<AgentEventHandler>& handler,
                              RunOutcome& out) {
    if (!entry || !handler) return;
    entry->assistant_stream_text       = handler->assistantStreamText();
    entry->latest_tasksteps_text       = handler->latestTaskstepsText();
    entry->acc_usage_tokens            = handler->accUsageTokens();
    entry->acc_completion_tokens       = handler->accCompletionTokens();
    entry->acc_latency_ms              = handler->accLatencyMs();
    // 🔴 交接文本：失败收口时给用户看的进度说明（优先压缩摘要）。
    //    没有它 ⇒ 失败时 messagelist.result 为空 ⇒ 前面几百轮的成果全看不见。
    const std::string& handoff = handler->handoffText();
    if (!handoff.empty()) entry->handoff_text = handoff;
    if (handler->guardAborted()) out.ok = false;
    // 🔴 本轮异常（LLM 调用失败 / 连续无完成信号 / guard 中断）⇒ 本次 run 是**失败**收尾，
    //    不是「模型自然收尾」。
    //    不标失败的话：上层当成功 ⇒ 收口时消费排队消息 ⇒ 排队消息抢占一个没做完的任务。
    if (handler->lastRoundFailed()) {
        out.ok = false;
        out.failed = true;
        out.reason = "round_failed";
        if (out.errMsg.empty()) out.errMsg = handler->lastRoundError();
    }
    // 🔴 guard 中断（循环检测命中）也是失败收尾：BuildDoneJson 只看 errMsg/reason，
    //    不看 ok ⇒ 不给 errMsg 的话 done 回包仍是 ok=true ⇒ 用户以为做完了。
    if (handler->guardAborted() && !out.failed) {
        out.ok = false;
        out.failed = true;
        out.reason = "round_failed";
        if (out.errMsg.empty()) {
            out.errMsg = "检测到循环（模型重复输出/重复调用）⇒ 已中断本次任务，任务未完成";
        }
    }
    // summary 默认用 handler 累加的 stream text(覆盖 RunOutcome 默认空 summary)
    if (out.summary.empty()) {
        out.summary = memoc::util::stripProtocolTags(entry->assistant_stream_text,
                                                   {"resultsummary"});
    }
    // 结果摘要:抽 <resultsummary>…</resultsummary> 的正文(没有则空串)。
    // 供 uipc result_summary 事件 + messagelist.result_summary 列消费。
    out.resultSummary = memoc::util::extractProtocolBlock(entry->assistant_stream_text,
                                                           "resultsummary");
}

// done 收口前推一条 result_summary 事件(旧 PlannerSink::onRoundDone 的收口行为)。
static void PostResultSummary(CefRefPtr<CefFrame> frame, const std::string& sid,
                              const std::string& result_summary) {
    const std::string rs_json = agent::uipc::encodeResultSummary(sid, result_summary);
    EmitEventToChannel(frame, sid, rs_json);
}

// done 回包 + history 落库(文件变更 XML 一并写进 messagelist)。
static void PostDoneAndBackfill(CefRefPtr<CefFrame> frame, const ChatRunCtx& ctx,
                                const std::string& sid, int reqId, const RunOutcome& out,
                                const std::shared_ptr<AgentEventHandler>& handler) {
    std::string done = BuildDoneJson(sid, reqId, out);
    std::string doneJs = std::string("window.onCppResult&&window.onCppResult(") + done + ")";
    PostJsToFrame(frame, sid, done, doneJs);
    Log("chat_run sid=%s reqId=%d ok=%d cancelled=%d err=%s",
        sid.c_str(), reqId, (int)out.ok, (int)ctx.cancelled,
        out.errMsg.empty() ? "<none>" : out.errMsg.c_str());
    // file_changes_xml 优先取 handler.fileChangesXml()(agent_event_handler 聚合的 changelist),
    // 兜底用 ctx.build_file_changes 回调(老路径,留兼容)。
    std::string fcXml = handler ? handler->fileChangesXml() : std::string();
    if (fcXml.empty() && ctx.build_file_changes) fcXml = ctx.build_file_changes();
    BackfillHistoryOnce(sid, reqId, out.reason, fcXml, out.resultSummary, ctx.msg_id);
}

// 收口尾部：uipc 事件 → done 回包 + 落库 → 解绑发射器 → 清「在飞」标志 → 队列续跑。
// 🔴 顺序有讲究：续跑必须在解绑**之后**（新 run 会重新绑定本 sid 的发射器），
//    且「在飞」标志必须先清；emitter 是本次 run 的发射器守卫，收口时由它解绑槽位。
static void FinishRunAndPump(const std::shared_ptr<SessionEntry>& entry, const ChatRunCtx& ctx,
                              CefRefPtr<CefFrame> frame, const std::string& sid, int reqId,
                              const RunOutcome& out,
                              const std::shared_ptr<AgentEventHandler>& handler,
                              ScopedFrameEmitter& emitter) {
    PostResultSummary(frame, sid, out.resultSummary);
    const int exit_code = out.ok ? 0 : 1;
    EmitFinish(sid, out.ok, out.summary, out.errMsg, exit_code);
    EmitIdle(sid);
    if (!out.errMsg.empty()) {
        EmitError(sid, out.errMsg);
        RecordRunError(sid, out.reason, out.errMsg, ctx.msg_id);
    }
    PostDoneAndBackfill(frame, ctx, sid, reqId, out, handler);
    emitter.reset();
    if (entry) {
        // 记录本次收口是不是失败：队列消费的闸门（失败 ⇒ 排队消息不许抢占未做完的任务）。
        entry->last_run_failed.store(out.failed, std::memory_order_release);
        entry->round_active.store(false, std::memory_order_release);
    }
    // 消费判定统一在 queue_pump::PumpLocked（后端自动续跑 + 前端兜底 queue_pump 走同一处）。
    PumpQueueAfterRound(entry);
}

void RunAgentSessionAndPostDone(ChatRunCtx ctx, CefRefPtr<CefFrame> frame) {
    std::string sid = ctx.session_id;
    int reqId = ctx.req_id;
    bool wasCancelled = ctx.cancelled;

    // 1. 绑定本轮 FrameEmitter(RAII 守卫：异常/早退也会解绑槽位，不留悬垂 frame)
    ScopedFrameEmitter emitter = BindFrameEmitterForRun(frame, sid);

    // 2. 装配 AgentEventHandler(挂在 Session::events() 上累积流式事件)
    std::shared_ptr<SessionEntry> entry = SessionRegistry::instance().getSession(sid);
    auto handler = std::make_shared<AgentEventHandler>(entry, frame);
    // 2a. 子 Agent 的实时流按 parent_sid 路由到本 handler（子会话的事件走不到父会话通道）。
    //     守卫析构时按归属摘除 ⇒ 异常路径不残留已销毁的 handler 指针。
    installSubAgentBridge();
    ScopedSubAgentSink sink(sid, handler.get());

    // 3. 同步跑任务 —— 期间 handler 会累积 text/reasoning/tool/usage/latency
    RunOutcome out = RunAgentAndCollectResult(ctx, wasCancelled, handler.get());

    // 3.5 取消判定必须查**实时**标志：ctx.cancelled 是 chat_start 装配时刻的快照，
    //     运行中到达的 chat_cancel 只置实时标志 ⇒ 快照仍是 false，
    //     收口会误报 reason='completed'（且 finish.ok=true ⇒ 前端把取消显示成完成）。
    if (out.reason == "completed") {
        auto* s = agent::product::Agent::instance().getSession(ctx.registry_sid);
        const bool cancelledNow = (s && s->cancelRequested()) || (entry && entry->cancelled.load());
        if (cancelledNow) { out.reason = "cancelled"; out.ok = false; }
    }

    // 4. 把 handler 累加器搬到 entry(供 BackfillHistoryOnce 落库)
    MergeHandlerState(entry, handler, out);

    // 5. 收口：uipc 事件 + done 回包 + 落库 + 解绑 + 队列续跑（后端调度）
    //    5a. 子 Agent 路由表由 sink 守卫在作用域退出时按归属摘除（不抢新一轮的登记）。
    FinishRunAndPump(entry, ctx, frame, sid, reqId, out, handler, emitter);
}

} // namespace midware

// product/core/core.cpp —— Core 多轮主循环真实实现
// 流程：订阅 Dialog/Guard 事件(记 token) -> runRound N 次 -> 轮数上限/守卫中断/工具
// 耗尽 -> 退出。收口时只退订自己注册的 token(own_tokens_)，保留 midware 订阅。
#include "product/core/core.h"

#include "infra/entity/context.h"
#include "infra/entity/guard_types.h"  // GuardCategory / GuardInput 放 entity 层(避开 product → guard_manager 的违规)
#include "infra/infra.h"

#include "product/agent.h"
#include "product/dialog/dialog.h"
#include "product/event/agent_event.h"
#include "product/round/round.h"

#include "storage/product/bridge/agent_api/session_lifecycle.h"
#include "storage/product/bridge/event_sink/storage_event.h"
#include "storage/product/bridge/event_sink/storage_event_sink.h"
#include "storage/product/bridge/facade/storage.h"

#include <algorithm>
#include <vector>

namespace agent::product {

// 内部辅助:订阅并记 token(收口时只清自己的)
template <typename Fn>
void subOwn(Core* self, AgentEventBus& bus, AgentEventKind k, Fn&& fn) {
    auto t = bus.subscribe(k, std::forward<Fn>(fn));
    self->own_tokens_.push_back(t);
}

namespace {

// 本次 run 用到的会话级对象:ctx / bus / dialog / round。
// 🔴 优先取 Core 所属 session(并发会话隔离);未绑定时才退回 Agent 的 active session。
//    走 active session 的老路是并发串台的根因:它是**共享槽**,后一个会话抢走后,
//    前一个会话的事件就被投到别人的总线上。
struct RunScope {
    agent::infra::AgentContext     ctx;
    agent::product::AgentEventBus* bus    = nullptr;
    agent::product::Dialog*        dialog = nullptr;
    agent::product::Round*         round  = nullptr;
    agent::product::Session*       sess   = nullptr;
};

RunScope makeScope(Core* self) {
    RunScope s;
    if (Session* sess = self->session()) {
        s.sess   = sess;
        s.ctx    = sess->context();
        s.bus    = &sess->events();
        s.dialog = &sess->dialog();
        s.round  = &sess->round();
        return s;
    }
    auto& A = Agent::instance();
    s.ctx    = A.context();
    s.bus    = &A.events();
    s.dialog = &A.dialog();
    s.round  = &A.round();
    return s;
}

// 订阅 Dialog 事件(实时渲染 + 落盘)
void subscribeDialogEvents(Core* self, AgentEventBus& bus, Dialog& dialog) {
    subOwn(self, bus, AgentEventKind::TextDelta,
           [&](const AgentEvent& e) { dialog.onTextDelta(e); });
    subOwn(self, bus, AgentEventKind::ToolCallStart,
           [&](const AgentEvent& e) { dialog.onToolCallStart(e); });
    subOwn(self, bus, AgentEventKind::ToolResult,
           [&](const AgentEvent& e) { dialog.onToolResult(e); });
    subOwn(self, bus, AgentEventKind::RoundEnd,
           [&](const AgentEvent& e) { dialog.onRoundEnd(e); });
}

// 订阅本任务需要的全部事件:Dialog 渲染 + GuardAbort 中断标志。
// 🔴 guard 的**循环检测本体**在轮末(product/round/round_guard.*)——
//    拿整轮正文/整轮工具调用判,不是分片(分片判会把正常长回复误判成重复)。
void subscribeRunEvents(Core* self, AgentEventBus& bus, Dialog& dialog,
                        const agent::infra::AgentContext& ctx, bool* aborted) {
    subscribeDialogEvents(self, bus, dialog);
    subOwn(self, bus, AgentEventKind::GuardAbort,
           [&](const AgentEvent&) { *aborted = true; });
}

// 收口:保存会话 → 关闭会话行 → 只清自己注册的 token(midware 订阅保留)。
void finishTask(Core* self, AgentEventBus& bus, Dialog& dialog,
                agent::infra::GuardManager& guard_, const agent::infra::AgentContext& ctx) {
    dialog.session().save(nullptr);
    // 🔴 子 Agent **跳过**:父会话的收口由父自己写;子 Agent 写会把父会话误标成「已完成」。
    if (!ctx.is_sub_agent && ctx.conversation_id > 0) {
        agent::storage::product::bridge::SessionLifecycle slc2;
        slc2.end(ctx.project_id, ctx.conversation_id, /*status*/2, nullptr);
    }
    for (auto t : self->own_tokens_) bus.unsubscribe(t);
    self->own_tokens_.clear();
    guard_.resetSession(ctx);
    self->running_ = false;
    if (self->cancelled_) self->cancelled_ = false;
}

// 会话行身份用**业务 conversationId**(ctx.session_id),不是行号:
// 桌面端的会话行已由 midware 按业务 sid 建好,这里必须命中同一行,
// 否则 agent 侧写入(消息/轮次/工具)会落到另一行(convId 分叉、四表对不上)。
long long beginSession(agent::infra::AgentContext& ctx, Dialog& dialog) {
    using agent::storage::product::bridge::SessionLifecycle;
    // 🔴 子 Agent 两件事都跳过:
    //    ① 不新建会话行(沿用父会话的 conversation_id);
    //    ② 不 load 主对话历史(否则会把整个主对话灌进子 Agent 的上下文)。
    //    子 Agent 的历史由 runner 显式 dialog.session().set(...) 灌入。
    if (ctx.is_sub_agent) return ctx.conversation_id;
    SessionLifecycle slc;
    std::string le;
    const std::string conv_key =
        ctx.session_id.empty() ? std::to_string(ctx.conversation_id) : ctx.session_id;
    const long long sid = slc.begin(ctx.project_id, conv_key, "untitled", ctx.project_dir, &le);
    // 用真实 rowid 替换 ctxt 占位
    if (sid > 0) ctx.conversation_id = sid;
    dialog.session().load(ctx.project_id, ctx.conversation_id, nullptr);
    return sid;
}

// 轮次号基线:本会话库里已有多少轮 —— 新轮号接在后面,
// 避免"每次任务都从 1 开始"与历史行撞号(第二轮任务会写回第一轮的 round 行)。
// 🔴 判据用 >= 0:pid=0 是**未指定项目**(合法库),不是「无项目」。
long long roundBaseline(const agent::infra::AgentContext& ctx) {
    if (ctx.project_id < 0 || ctx.conversation_id <= 0) return 0;
    std::string rerr;
    // 子 Agent 的轮号空间是 (会话, subid) ⇒ 按自己的 subid 计数,不占主会话轮号。
    const long long n = ctx.is_sub_agent
                            ? agent::storage::Storage::instance()
                                  .rounds(ctx.project_id)
                                  .countByConvSub(ctx.project_id, ctx.conversation_id, ctx.sub_id, &rerr)
                            : agent::storage::Storage::instance()
                                  .rounds(ctx.project_id)
                                  .countByConv(ctx.project_id, ctx.conversation_id, &rerr);
    return n > 0 ? n : 0;
}

// 组装本轮 messages:历史 + 本轮提问。
// 本轮 user 行已由 midware 预插(messagelist),上面读历史会把它一起带出来 ——
// 下面还要 push 一次本轮提问,不去重就会在消息列表里出现两次(模型当成问了两遍)。
std::vector<agent::infra::Message> prepareMessages(const agent::infra::AgentContext& ctx,
                                                    Dialog& dialog,
                                                    const std::string& user_input) {
    auto messages = dialog.session().all();
    if (ctx.turn_row_persisted && ctx.message_id > 0) {
        messages.erase(std::remove_if(messages.begin(), messages.end(),
                                      [&ctx](const agent::infra::Message& m) {
                                          return m.message_id == ctx.message_id;
                                      }),
                      messages.end());
    }
    agent::infra::Message user_msg;
    user_msg.role = agent::infra::MessageRole::User;
    user_msg.content = user_input;
    // 本轮附图（midware 装配期已解析成 data URI）⇒ 请求体里带 image_url 分片。
    user_msg.image_urls = ctx.images;
    // 预插的本轮 user 行有真实行号 ⇒ 上下文文本里的 <msg id=N> 才是真 id（不是占位 0）。
    if (ctx.turn_row_persisted && ctx.message_id > 0) user_msg.message_id = ctx.message_id;
    messages.push_back(user_msg);
    return messages;
}

// 落库:用户消息(messagelist)—— 调用方已预插本轮 user 行时不再重复插
void persistUserMessage(const agent::infra::AgentContext& ctx, const std::string& user_input) {
    if (ctx.turn_row_persisted) return;
    using agent::storage::product::bridge::StorageEvent;
    using agent::storage::product::bridge::StorageEventKind;
    using agent::storage::product::bridge::StorageEventSink;
    StorageEvent ev;
    ev.kind = StorageEventKind::UserMessageReported;
    ev.ctx = ctx;
    ev.role = "user";
    ev.text = user_input;
    ev.model_id = ctx.llm.model;
    std::string e;
    StorageEventSink::instance().consume(ev, &e);
}

// 多轮循环:每轮 runRound -> 记录;「完成」由**显式完成信号**决定,不是「本轮没调用工具」
void runRounds(Core* self, Session* sess, Round& round, Dialog& dialog,
               agent::infra::AgentContext& ctx,
               std::vector<agent::infra::Message> messages,
               long long round_base, bool* aborted) {
    const int max_rounds =
        ctx.max_rounds > 0 ? ctx.max_rounds : agent::infra::kDefaultMaxRounds;
    // 跨轮状态（连续静默轮计数 / 续轮提示）按「每次任务」重置。
    round.resetRunState();
    // 收尾轮标记按任务重置：ctx 可能来自复用会话 ⇒ 上一轮残留会让第一条就变收尾轮。
    ctx.closing = false;
    for (self->current_round_ = 1; !*aborted && !self->cancelled_; ++self->current_round_) {
        // 收尾轮**不占** max_rounds 额度（判定为异常收尾后还要再跑 1 轮交总结）⇒ 上限 +1。
        const int limit = max_rounds + (ctx.closing ? 1 : 0);
        if (self->current_round_ > limit) break;
        // 轮号写进所属 session 的 ctx(未绑定 session 的旧路径走 active session)
        if (sess) sess->bindRound(self->current_round_);
        else       Agent::instance().bindRound(self->current_round_);
        // round_id = 会话累计轮号(本任务内序号 + 基线),落库按它定位行
        ctx.round_id = round_base + self->current_round_;
        // 上一轮「无法确认完成」⇒ 本轮带上续轮提示(渲染进 system 段),用完即清。
        ctx.continue_hint = round.takeContinueHint();

        std::vector<agent::infra::Message> out_messages;
        agent::infra::Round round_out;
        round.runRound(ctx, messages, &out_messages, &round_out);

        // 保存
        dialog.session().set(out_messages);
        dialog.recordRound(ctx, round_out);

        // 🔴 本轮异常（LLM 调用失败 / 连续无完成信号 / guard 中断）⇒ **不是**「任务完成」：
        //    停在这里，续轮不再往下走。
        //    失败必须带着失败语义出上层（RoundEnd 快照带 failed）。
        if (round_out.failed) break;

        // 🔴 模型给出了显式完成信号（<resultsummary> / 步骤清单全部 done）⇒ 任务完成。
        //    「本轮没调用工具」只说明模型**沉默**了，不能当成做完（它可能只是提前收尾、
        //    或把上下文里的压缩摘要复述了一遍 ⇒ 2026-10-26 现场 message 46 / round 206）。
        if (round_out.completed) break;

        // 判定为异常收尾 ⇒ 下一轮起**收尾轮**（ctx.closing=true ⇒ prompt 走 closing 分支：
        // 停止工具 + 交最终总结，工具不下发）。收尾轮那轮 completed/failed ⇒ 上面两支收口。
        ctx.closing = round_out.needs_closing;

        // 还没完成 ⇒ 续下一轮（同一任务，不是新的一轮用户输入）。
        messages = std::move(out_messages);

        if (!round_out.needs_closing && self->current_round_ >= max_rounds) break;
    }
}

// 把会话行标成「对话中」（conversationlist.status=1）—— 左栏「对话中」动态图标的数据源。
// 🔴 收口由 finishTask 写 status=2；这里写 1 ⇒ 进程崩在跑的过程中时库里会留 1，
//    由 session_status_watch 巡检按真源重置（见 midware/chat/session_status_watch.cpp）。
void markSessionActive(const agent::infra::AgentContext& ctx) {
    // 🔴 子 Agent 跳过:不能把父会话标成「对话中」(那是父会话自己的状态)。
    if (ctx.is_sub_agent) return;
    if (ctx.project_id < 0 || ctx.conversation_id <= 0) return;
    agent::storage::product::bridge::SessionLifecycle slc;
    slc.end(ctx.project_id, ctx.conversation_id, /*status*/1, nullptr);
}

}  // namespace

void Core::runTask(const std::string& user_input) {
    auto& A = Agent::instance();
    auto& guard_ = A.infra().guard();
    // 会话级对象走「本 Core 所属的 session」⇒ 并发会话互不串台。
    RunScope sc = makeScope(this);
    auto& bus = *sc.bus;
    auto& dialog = *sc.dialog;
    auto ctx = sc.ctx;

    running_ = true;
    current_round_ = 0;
    own_tokens_.clear();
    bool aborted = false;
    // 上一轮取消已观察到，本轮清零
    if (cancelled_) cancelled_ = false;

    // 1. 订阅事件(渲染 + 中断标志)
    subscribeRunEvents(this, bus, dialog, ctx, &aborted);

    // 2. 加载历史 + Session 生命周期管理(begin)
    beginSession(ctx, dialog);
    // 2a. 标「对话中」（status=1）：收口时 finishTask 写 2。
    markSessionActive(ctx);
    // 2b. 轮次号基线
    const long long round_base = roundBaseline(ctx);

    // 3. 把 user_input 加进 messages
    auto messages = prepareMessages(ctx, dialog, user_input);
    // 3b. 落库:用户消息(messagelist)
    persistUserMessage(ctx, user_input);

    // 4. 多轮循环
    runRounds(this, sc.sess, *sc.round, dialog, ctx, std::move(messages), round_base, &aborted);

    // 5. 收口
    finishTask(this, bus, dialog, guard_, ctx);
}

}  // namespace agent::product

// product/session/session.cpp —— Session per-session 业务编排实现
#include "product/session/session.h"

#include "product/agent.h"
#include "product/core/core.h"
#include "product/dialog/dialog.h"
#include "product/prompt/prompt.h"
#include "product/round/round.h"
#include "product/support/error_oplog.h"

#include <utility>

namespace agent::product {

Session::Session(std::string sid) : id_(std::move(sid)) {}

Session::~Session() { shutdown(); }

bool Session::init(std::string* err) {
    if (!bus_)    bus_    = std::make_unique<AgentEventBus>();
    if (!core_) {
        core_ = std::make_unique<Core>();
        // 🔴 绑定归属:Core 取 ctx / bus / dialog / round 一律走本 session,
        //    不走 Agent 的共享 active session ⇒ 并发会话不串台。
        core_->bindSession(this);
    }
    if (!round_)  round_  = std::make_unique<Round>();
    if (!dialog_) dialog_ = std::make_unique<Dialog>();
    if (!prompt_) prompt_ = std::make_unique<Prompt>();
    // 同步初始化 infra 层(共享,只 init 一次)
    if (!agent::infra::Infra::instance().ok()) {
        if (!agent::infra::Infra::instance().init(err)) return false;
    }
    // session_id 注入 ctx(让 infra 层通过 ctx.session_id 路由)
    ctx_.session_id = id_;
    ok_ = true;
    return true;
}

void Session::shutdown() {
    // 触发取消(bus.publish GuardAbort)
    if (core_) core_->cancel();
    // 等 async worker 退出(若在跑)再 reset 子对象
    if (async_worker_.joinable()) {
        async_worker_.join();
        async_running_ = false;
    }
    prompts_.clear();
    title_prompt_.clear();
    prompt_.reset();
    dialog_.reset();
    round_.reset();
    core_.reset();
    bus_.reset();
    ok_ = false;
}

void Session::bindContext(const agent::infra::AgentContext& ctx) {
    ctx_ = ctx;
    // session_id 永远是本 session，防止外部覆盖
    ctx_.session_id = id_;
    // 记住本轮的流中断句柄：cancel 时经它掐断在飞的 SSE 读流。
    // 🔴 必须与 ctx_.stream_abort 同一个原子（shared_ptr 拷贝共享同一对象）。
    std::lock_guard<std::mutex> g(abort_mu_);
    stream_abort_ = ctx_.stream_abort;
}
void Session::bindProject(long long pid)        { ctx_.project_id = pid; }
void Session::bindConversation(long long cid)   { ctx_.conversation_id = cid; }
void Session::bindMessage(long long msg_id)     { ctx_.message_id = msg_id; }
void Session::bindRound(long long rid)          { ctx_.round_id = rid; }

Core&   Session::core()   { return *core_;   }
Round&  Session::round()  { return *round_;  }
Dialog& Session::dialog() { return *dialog_; }
Prompt& Session::prompt() { return *prompt_; }

void Session::runTask(const std::string& user_input) {
    cancelled_ = false;
    cancel_requested_.store(false, std::memory_order_release);
    // 新任务开始 ⇒ 上一轮遗留的「掐流」位要清掉(否则本轮一发请求就被自己掐断)。
    {
        std::lock_guard<std::mutex> g(abort_mu_);
        if (stream_abort_) stream_abort_->store(false, std::memory_order_release);
    }
    // 把 setAgentPrompts / setTitlePrompt 存的字段临时写到 ctx,
    // Round → Prompt::build 读出来拼 system message。runTask 结束后清零。
    ctx_.prompt_overrides = prompts_;
    ctx_.title_prompt_override = title_prompt_;
    ctx_.resultsummary_required = resultsummary_required_;
    // 把本线程的 active session 指回自己:并发会话各跑各的线程,
    // active 是线程级槽 ⇒ 不会被另一个会话抢走。
    Agent::instance().activateSession(id_);
    core_->runTask(user_input);
    ctx_.prompt_overrides.clear();
    ctx_.title_prompt_override.clear();
    ctx_.resultsummary_required = false;
}

void Session::runTaskAsync(const std::string& user_input) {
    // 若上一次 async worker 还没 join,先 join(否则 std::thread=terminate)
    if (async_worker_.joinable()) async_worker_.join();
    cancelled_ = false;
    async_running_ = true;
    // 副本（参数要按值捕获）
    std::string input_copy = user_input;
    async_worker_ = std::thread([this, input = std::move(input_copy)]() {
        try {
            Agent::instance().activateSession(id_);
            core_->runTask(input);
        } catch (const std::exception& e) {
            // 🔴 原先只 `catch (...)` 空吞 ⇒ 异常**一条日志都没有**，进程活着但任务已死。
            agent::product::support::logError(ctx_, "session.async",
                                              std::string("会话异步任务异常终止：") + e.what(), true);
        } catch (...) {
            agent::product::support::logError(ctx_, "session.async",
                                              "会话异步任务异常终止：未知异常", true);
        }
        async_running_ = false;
    });
}

bool Session::join() {
    if (!async_worker_.joinable()) return false;
    async_worker_.join();
    async_running_ = false;
    return true;
}

bool Session::isAsyncRunning() const { return async_running_.load(std::memory_order_acquire); }

void Session::cancel() {
    cancelled_ = true;
    cancel_requested_.store(true, std::memory_order_release);
    abortStream();
    if (core_) core_->cancel();
}

// P1 cancel 加速:置 cancel_requested_ 协作信号 + 透传 core_->cancel()。
// 调用方在 chat_cancel / shutdown / destroy 时调;Round / LlmChunk 路径检查 cancel_requested_()。
void Session::requestCancel() {
    cancel_requested_.store(true, std::memory_order_release);
    abortStream();
    if (core_) core_->cancel();
}

// 掐断本轮 SSE 读流：置位与 ctx_.stream_abort 同一个原子。
// 🔴 不置位的话，取消只是「丢 chunk」⇒ HTTP 读流继续读到服务端把整段响应吐完
//    ⇒ 点了停止还要等整段生成（现场反馈：要等半天）。置位后读流侧下一行数据即收摊。
void Session::abortStream() {
    std::lock_guard<std::mutex> g(abort_mu_);
    if (stream_abort_) stream_abort_->store(true, std::memory_order_release);
}

// P1 配套:清 cancel_requested_ + core 的取消位。
// 🔴 runTask 开头是**直接** store(false) 清零的（没走本方法）⇒ 本方法目前无调用方。
void Session::resetCancel() {
    cancel_requested_.store(false, std::memory_order_release);
    if (core_) core_->resetCancel();
}

// P1 配套:查询 cancel_requested_。Round / LlmChunk 路径每轮/每 chunk 检查。
bool Session::cancelRequested() const {
    return cancel_requested_.load(std::memory_order_acquire);
}

bool Session::isRunning() const {
    return core_ && core_->isRunning();
}

}  // namespace agent::product

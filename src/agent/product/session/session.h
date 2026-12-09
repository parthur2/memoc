// product/session/session.h —— Session per-session 业务编排单元
// 每个 session 独立的 ctx / Core / Round / Dialog / Prompt / EventBus；midware 拿到的
// 句柄就是 Session&，所有 runTask / events / 工具/MCP 都跟 sid 走。
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/llm_config.h"
#include "infra/entity/log_paths.h"
#include "infra/infra.h"
#include "product/event/agent_event_bus.h"

namespace agent::product {

class Core;
class Round;
class Dialog;
class Prompt;

class Session {
public:
    explicit Session(std::string sid);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    const std::string& id() const { return id_; }

    // ---- 生命周期 ----
    bool init(std::string* err);
    void shutdown();
    bool ok() const { return ok_; }

    // ---- 上下文绑定(每次 chat_start 前调)----
    void bindContext(const agent::infra::AgentContext& ctx);
    void bindProject(long long pid);
    void bindConversation(long long cid);
    void bindMessage(long long msg_id);
    // 本轮 user 行由调用方落库(messagelist 预插):agent 侧不再另插 user/助手行。
    void bindTurnRowPersisted(bool v) { ctx_.turn_row_persisted = v; }
    void bindRound(long long rid);
    const agent::infra::AgentContext& context() const { return ctx_; }
    agent::infra::AgentContext& context() { return ctx_; }

    // ---- 业务入口 ----
    // 一次完整任务 = N round + 落盘 + 守卫。同步版:阻塞到所有 round 跑完。
    void runTask(const std::string& user_input);
    // 异步版:把任务丢到 std::thread 跑,立即返回。worker 期间 Session 仍可通过 events() 推。
    // 调用方负责在 done 时调 join();shutdown() / ~Session 也会 join。
    void runTaskAsync(const std::string& user_input);
    // join async worker(若未 async 则 no-op)。返回 true = 曾 join 过;false = 未 join。
    bool join();
    // 查询 worker 是否在跑(供 midware done 收口判断)。
    bool isAsyncRunning() const;
    // 协作式取消(bus.publish GuardAbort / 设置 run 标志)。
    void cancel();
    // P1 cancel 加速:置 cancel_requested_ 原子标志 + 透传 core_->cancel()。
    // 后续 Round / LlmChunk 路径每轮/每 chunk 检查此标志,真就立即退,不再等当前流跑完。
    void requestCancel();
    // 掐断本轮 SSE 读流(与 ctx_.stream_abort 同一个原子)。
    // 🔴 cancel 走**协作式**只丢 chunk ⇒ HTTP 读流会一直读到服务端吐完 ⇒ 停止要等整段生成。
    //    这里直接置中断位,读流侧下一行数据即收摊。
    void abortStream();
    // P1 配套:重置 cancel_requested_(runTask 开头已直接清零;本方法目前无调用方)。
    void resetCancel();
    // P1 配套:查询是否已请求取消(供 Round / LlmChunk 路径每轮/每 chunk 检查)。
    bool cancelRequested() const;
    bool isRunning() const;

    // ---- 事件订阅 ----
    AgentEventBus& events() { return *bus_; }
    const AgentEventBus& events() const { return *bus_; }

    // ---- 子模块句柄(对外暴露,但 midware 通常走 events() 拿事件流)----
    Core&   core();
    Round&  round();
    Dialog& dialog();
    Prompt& prompt();

    // ---- 配置注入(装配期调,影响下一轮 runTask)----
    void setAgentPrompts(std::vector<std::string> prompts) { prompts_ = std::move(prompts); }
    void setResultSummaryRequired(bool v) { resultsummary_required_ = v; }
    void setLogPaths(agent::infra::AgentLogPaths paths)    { ctx_.log_paths = std::move(paths); }
    void setTitlePrompt(std::string text)                  { title_prompt_ = std::move(text); }
    void setImages(std::vector<std::string> images)        { ctx_.images = std::move(images); }
    const std::vector<std::string>& agentPrompts() const   { return prompts_; }
    const std::string& titlePrompt() const                 { return title_prompt_; }

    agent::infra::Infra& infra() { return agent::infra::Infra::instance(); }

private:
    std::string id_;
    agent::infra::AgentContext ctx_{};
    std::unique_ptr<Core>          core_;
    std::unique_ptr<Round>         round_;
    std::unique_ptr<Dialog>        dialog_;
    std::unique_ptr<Prompt>        prompt_;
    std::unique_ptr<AgentEventBus> bus_;
    std::vector<std::string>       prompts_;
    std::string                    title_prompt_;
    bool                           resultsummary_required_ = false;
    bool ok_ = false;
    // isRunning 由 Core 内部维护,Session 通过 core_.isRunning() 转发
    std::atomic<bool> cancelled_{false};
    // P1 cancel 加速:协作式取消标志。Round / LlmChunk 路径每轮/每 chunk 检查。
    // 与 cancelled_ 区别:cancelled_ 是 Session 的 Core cancel 总开关;cancel_requested_ 是细粒度的协作信号,
    // 取消一旦置位,Round 开头和 LlmChunk 回调里立即停发/停止接收 chunk,无需等 Core 下一轮循环。
    std::atomic<bool> cancel_requested_{false};
    // 本轮 SSE 流的中断句柄:与 ctx_.stream_abort 指向**同一个**原子(shared_ptr 跨线程共享)。
    // 🔴 cancel 由桥线程调、读流在 run 线程 ⇒ 必须经 shared_ptr 传递,不能用裸 atomic。
    //    子 Agent 的句柄与父**独立**(见 buildChildContext)⇒ 掐子 Agent 不会误伤父会话的流。
    std::shared_ptr<std::atomic<bool>> stream_abort_;
    std::mutex                          abort_mu_;
    // async runTask 用的 std::worker;shutdown / ~Session / join() 三处会触发 join。
    std::thread                    async_worker_;
    std::atomic<bool>              async_running_{false};
};

}  // namespace agent::product

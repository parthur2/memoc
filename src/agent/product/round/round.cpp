// product/round/round.cpp —— Round 单轮执行真实流式（编排层：只串阶段，不含实现）
// 流程: Prompt.build() -> LlmManager.streamChat() -> LlmChunk -> AgentEvent publish
// -> 工具执行 -> 结果回填 messages；落库走 StorageEventSink，不再直接调 store。
#include "product/round/round.h"

#include "infra/entity/llm_retry_policy.h"
#include "product/agent.h"
#include "product/round/completion_judge.h"
#include "product/round/round_exec.h"
#include "product/round/round_guard.h"
#include "product/round/think_timeout.h"
#include "product/support/error_oplog.h"

#include <chrono>
#include <thread>

namespace agent::product {

namespace {

// 重试退避的基数（毫秒）：第 n 次重试等 base*n（5s / 10s / 15s …）。
inline constexpr long long kRetryBackoffBaseMs = 5000;

// 本会话是否已被请求取消（协作式信号）。
// 🔴 取消后**不许再重发 LLM 请求**：服务端可能已经在生成，重发就是白烧 token。
// 参数：ctx = 会话上下文。返回 true = 已请求取消。
bool cancelRequested(const agent::infra::AgentContext& ctx) {
    auto* sess = Agent::instance().getSession(ctx.session_id);
    return sess && sess->cancelRequested();
}

// 重试前的退避等待：分片睡眠，每片检查一次 cancel（用户中断要能立刻退出）。
// 参数：ctx = 会话上下文；wait_ms = 等待毫秒（<=0 = 不等）。
// 返回 true = 等完了；false = 期间被取消。
bool waitBeforeRetry(const agent::infra::AgentContext& ctx, long long wait_ms) {
    if (wait_ms <= 0) return true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (cancelRequested(ctx)) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return true;
}

// 格式类 400 的修复重试：剥掉请求副本里参数非法的 tool_call（会话历史不动）。
// 参数：ctx = 会话上下文；state = 本轮状态（就地改 req.messages）；err = 服务端错误原文。
// 返回：剥掉的 tool_call 数（0 = 没剥 / 不是格式类错误）。
int repairFormatErrorRequest(const agent::infra::AgentContext& ctx,
                              rounddetail::RoundState* state,
                              const std::string& err) {
    if (!agent::infra::LlmManager::isRequestFormatError(err)) return 0;
    const int stripped = agent::infra::Infra::instance().llm().stripInvalidToolCalls(
        &state->req.messages);
    if (stripped > 0) {
        rounddetail::sinkLog(ctx, "[请求格式修复] 服务端报格式类错误，已剥掉 " +
                                   std::to_string(stripped) +
                                   " 个参数非法的 tool_call ⇒ 重发本轮", "warn");
    }
    return stripped;
}

// 「思考超长」后重试：给请求追加一条「换种思路」的 user 提示。
// 🔴 不改原始需求消息（它还在 req.messages[0..] 里）⇒ 只是**追加**一条提醒。
void appendThinkTimeoutHint(const agent::infra::AgentContext& ctx, rounddetail::RoundState* state) {
    const int minutes = ctx.think_timeout_ms / 60000;
    agent::infra::Message hint;
    hint.role = agent::infra::MessageRole::User;
    hint.content = rounddetail::thinkTimeoutHint(minutes);
    state->req.messages.push_back(hint);
}

// 重试前的准备：「思考超长」时先把本次尝试的素材落库，再追加换思路提示。
// 参数：ctx = 会话上下文；state = 本轮状态（就地改）。
void prepareThinkTimeoutRetry(const agent::infra::AgentContext& ctx, rounddetail::RoundState* state) {
    // 🔴 轮末才做整轮落库，不在这里补写 ⇒ 之前几次尝试的思维链会白丢。
    rounddetail::persistPendingAttempt(ctx, state, (int)ctx.sub_id);
    appendThinkTimeoutHint(ctx, state);
}

// 失败轮的最终错误文案：区分「思考超长死循环」与「单轮总时长超时」。
std::string buildFailedErrorText(const agent::infra::AgentContext& ctx,
                                  const rounddetail::RoundState* state,
                                  const std::string& serr, int retries_done) {
    std::string text = "LLM 调用失败：" + serr;
    // 🔴 超时要在错误里说清是哪一种超时 + 各自的上限（排查时第一眼就要能分清）。
    if (rounddetail::isThinkTimeout(state)) {
        text += "（本轮已重试 " + std::to_string(retries_done) + " 次，"
                "每次都只吐思维链、无正文也无工具调用 ⇒ 判定为死循环）";
    } else if (serr.find("单轮生成超时") != std::string::npos) {
        text += "（单轮总时长上限 " + std::to_string(ctx.round_timeout_ms / 60000) + " 分钟已到）";
    }
    return text;
}

// 重试用尽 ⇒ 本轮判失败：填错误文案（含预算超限口径）+ 回填错误。
// 参数：ctx/state/policy/serr/retries_done/err。返回 false（统一「本轮失败」口径）。
bool finishFailedRetry(const agent::infra::AgentContext& ctx, rounddetail::RoundState* state,
                       const agent::infra::LlmRetryPolicy& policy, const std::string& serr,
                       int retries_done, std::string* err) {
    const auto& llm = agent::infra::Infra::instance().llm();
    state->llm_retries = retries_done;
    state->failed = true;
    if (llm.llmMsgBudgetExceeded(policy, retries_done)) {
        state->error = llm.llmRetryBudgetExceededText(
            policy.msg_max_retries, policy.msg_retries_used + retries_done);
    } else {
        state->error = buildFailedErrorText(ctx, state, serr, retries_done);
    }
    if (err) *err = state->error;
    return false;
}

// 同一轮内重发 LLM 请求：调用失败（非 cancel）时按 ctx.llm_max_retries 重试。
// 🔴 重试的是**同一个请求**（压缩结果/轮号不变 ⇒ 不重跑压缩、不多落轮；失败轮无工具调用 ⇒ 无副作用）。
// 🔴 两级预算：轮内受 ctx.llm_max_retries 限；**跨轮累计**受 msg_retry_limit 限 ⇒ 超了即中断当前会话。
bool streamWithRetry(const agent::infra::AgentContext& ctx, rounddetail::RoundState* state,
                     int* msg_retries_used, int msg_retry_limit, std::string* err) {
    const auto& llm = agent::infra::Infra::instance().llm();
    std::string serr;
    agent::infra::LlmRetryPolicy policy;
    policy.round_max_retries = ctx.llm_max_retries > 0 ? ctx.llm_max_retries : 0;
    policy.msg_max_retries = msg_retry_limit;
    policy.msg_retries_used = msg_retries_used ? *msg_retries_used : 0;
    int retries_done = 0;
    for (int attempt = 0; attempt <= policy.round_max_retries; ++attempt) {
        serr.clear();
        rounddetail::streamRound(ctx, state, &serr);
        if (state->stopped_by_cancel) return false;
        if (serr.empty()) {
            state->llm_retries = retries_done;
            return true;
        }
        // 🔴 已取消 ⇒ 不再重发（重发就是白烧 token，且用户以为已经停了）。
        if (cancelRequested(ctx)) {
            state->stopped_by_cancel = true;
            return false;
        }
        const bool think_to = rounddetail::isThinkTimeout(state);
        repairFormatErrorRequest(ctx, state, serr);
        if (!llm.shouldRetryLlm(policy, serr, retries_done)) break;
        const long long wait_ms =
            llm.llmRetryBackoffMs(retries_done + 1, kRetryBackoffBaseMs);
        const std::string attempt_msg = "[LLM 调用失败] 第 " + std::to_string(attempt + 1) + "/" +
                                       std::to_string(policy.round_max_retries + 1) +
                                       " 次尝试失败，" + std::to_string(wait_ms / 1000) +
                                       " 秒后重发同一请求：" + serr;
        // 🔴 4xx/5xx/超时**必须以 error 级进 oplogs**（用户 2026-11-01 要求）：
        //    这里只写 info ⇒ 「错误」页签里看不到任何 LLM 失败痕迹。
        //    中断=否 —— 本次尝试失败但**还会重发**，真正中断由最终失败那次记。
        // 🔴 必须在**退避等待之前**落库：等待期间进程若挂掉，错误就丢了。
        agent::product::support::logError(ctx, "llm.retry", attempt_msg, false);
        if (!waitBeforeRetry(ctx, wait_ms)) return false;
        if (think_to) prepareThinkTimeoutRetry(ctx, state);
        rounddetail::resetStreamAcc(state);
        ++retries_done;
    }
    return finishFailedRetry(ctx, state, policy, serr, retries_done, err);
}

// 「模型空转」重试：思考/正文行重复率超阈值 ⇒ 重发同一请求（重试用尽仍重复才判失败）。
// 🔴 每次重试**必须真的重发请求**：只清空累加器而不重发 ⇒ 下一轮检查的是空状态
//    （永远「不重复」）⇒ 静默放行（踩过：闸门只发 2 次请求就判成了「无完成信号」）。
bool streamWithRepeatRetry(const agent::infra::AgentContext& ctx, rounddetail::RoundState* state,
                           std::string* err) {
    const int max_retry = ctx.guard_repeat_retries > 0 ? ctx.guard_repeat_retries : 0;
    for (int attempt = 0; attempt <= max_retry; ++attempt) {
        std::string rerr;
        if (!roundguard::checkRepeatRatio(ctx, state->assistant_think, state->assistant_text, &rerr)) {
            return true;
        }
        if (state->stopped_by_cancel) return false;
        // 🔴 已取消 ⇒ 不再重发（重发就是白烧 token，且用户以为已经停了）。
        if (cancelRequested(ctx)) {
            state->stopped_by_cancel = true;
            return false;
        }
        if (attempt >= max_retry) {
            state->failed = true;
            state->error = rerr + " ⇒ 重试 " + std::to_string(max_retry) +
                           " 次后仍重复，本轮判定失败，任务未完成";
            if (err) *err = state->error;
            return false;
        }
        rounddetail::resetStreamAcc(state);
        rounddetail::sinkLog(ctx, "[检测到重复输出] 第 " + std::to_string(attempt + 1) + "/" +
                                   std::to_string(max_retry) +
                                   " 次：重发同一请求（" + rerr + "）", "warn");
        // 🔴 重发：同一个请求再发一次（压缩结果/轮号不变 ⇒ 不多落轮）。
        std::string serr;
        rounddetail::streamRound(ctx, state, &serr);
        if (state->stopped_by_cancel) return false;
        if (!serr.empty()) {
            state->failed = true;
            state->error = "LLM 调用失败：" + serr;
            if (err) *err = state->error;
            return false;
        }
    }
    return true;
}

// 失败轮收口：落一行失败轮 + 发 RoundEnd（快照带 failed 标记与错误信息）。
// 🔴 让上层能区分「这次是失败」与「模型自然收尾」——后者会被当成任务做完。
void emitFailedRound(const agent::infra::AgentContext& ctx, rounddetail::RoundState* state,
                     const std::vector<agent::infra::Message>& messages_in,
                     agent::infra::Round* round_out,
                     std::vector<agent::infra::Message>* messages_out) {
    // 🔴 失败轮 = **真的中断了 agent**（本轮收口失败 ⇒ 任务不再往下走）。
    //    错误行带「原因分类 + 中断=是」⇒ oplogs 里一眼能筛出致命错误。
    agent::product::support::logError(ctx, "round.failed",
                                      "[轮次失败] round=" + std::to_string(ctx.round_id) +
                                          " " + state->error,
                                      true);
    // 🔴 清掉半截 tool_call 分片：失败轮的工具从未执行 ⇒
    //    留着会落库成「有工具调用但没有工具结果」的幽灵工具卡（重载历史仍显示）。
    state->tool_calls.clear();
    if (round_out) rounddetail::fillRoundOutput(ctx, state, round_out);
    rounddetail::fillMessagesOut(ctx, state, messages_in, round_out, messages_out);
    rounddetail::publishRoundEnd(ctx, round_out);
}

// 取消轮收口：用户中断了这一轮 ⇒ 本轮**不是失败**，但已产生的内容必须落库。
// 🔴 半截正文不能丢（界面上已经流出来了 ⇒ 库里也要有）；半截 tool_call 必须清（工具从未执行）。
// 🔴 不置 state->failed：置了会被上层判成「轮次失败」⇒ 收口 reason 变成 round_failed。
void emitCancelledRound(const agent::infra::AgentContext& ctx, rounddetail::RoundState* state,
                        const std::vector<agent::infra::Message>& messages_in,
                        agent::infra::Round* round_out,
                        std::vector<agent::infra::Message>* messages_out) {
    state->error = "用户中断本轮（本轮已取消）";
    // 错误行带「中断=是」⇒ oplogs 里一眼能筛出「这轮是被人停掉的」。
    agent::product::support::logError(ctx, "round.cancelled",
                                      "[轮次被中断] round=" + std::to_string(ctx.round_id) +
                                          " 用户点击了停止",
                                      true);
    // 🔴 清掉半截 tool_call 分片：工具从未执行 ⇒ 留着会落库成「有工具调用但没有工具结果」的幽灵卡。
    state->tool_calls.clear();
    if (round_out) rounddetail::fillRoundOutput(ctx, state, round_out);
    rounddetail::fillMessagesOut(ctx, state, messages_in, round_out, messages_out);
    rounddetail::logRoundEnd(ctx, round_out);
    rounddetail::publishRoundEnd(ctx, round_out);
}

}  // namespace

void Round::judgeCompletion(const agent::infra::AgentContext& ctx,
                            rounddetail::RoundState* state) {
    state->completed = false;
    state->needs_closing = false;
    // 有工具调用 ⇒ 模型还在干活 ⇒ 不是完成（本轮不算异常，连续静默计数清零）。
    if (!state->tool_calls.empty()) {
        silent_rounds_ = 0;
        continue_hint_.clear();
        return;
    }
    // 零工具调用 ⇒ 要么「模型完成」，要么「模型提前收尾」⇒ 查显式完成信号。
    std::string err;
    std::string hint;
    const auto v = roundjudge::judge(ctx, state->assistant_text, &silent_rounds_, &err, &hint);
    if (v == roundjudge::Verdict::Completed) {
        // 🔴 必须在这里置位：state->completed 决定 round_out->completed，
        //    而 core 靠它 break（不置位 ⇒ 任务明明做完了还会一直续轮到 max_rounds）。
        state->completed = true;
        continue_hint_.clear();
        return;
    }
    if (v == roundjudge::Verdict::Failed) {
        state->failed = true;
        state->error = err;
        continue_hint_.clear();
        // 🔴 连续空转判失败 = 中断 agent ⇒ error 级 + 中断=是。
        agent::product::support::logError(ctx, "round.judge",
                                          "[轮次失败] round=" + std::to_string(ctx.round_id) +
                                              " " + state->error,
                                          true);
        return;
    }
    if (v == roundjudge::Verdict::NeedsClosing) {
        // 判定为异常收尾 ⇒ 下一轮起**收尾轮**（只交总结 + 摘要，不执行工具）。
        // 🔴 本轮不判失败：失败只发生在「收尾轮也没给完成标记」时（core 走那一支）。
        state->needs_closing = true;
        state->error = err;
        continue_hint_.clear();
        rounddetail::sinkLog(ctx, "[轮次未完成] round=" + std::to_string(ctx.round_id) +
                                   " " + state->error, "warn");
        return;
    }
    // 未完成但还能续轮：写诊断文案（落 roundlist.error，用户看得见）+ 下一轮的续轮提示。
    state->error = err;
    continue_hint_ = hint;
    rounddetail::sinkLog(ctx, "[轮次未完成] round=" + std::to_string(ctx.round_id) +
                               " " + state->error, "warn");
}

void Round::runRound(const agent::infra::AgentContext& ctx,
                     const std::vector<agent::infra::Message>& messages_in,
                     std::vector<agent::infra::Message>* messages_out,
                     agent::infra::Round* round_out) {
    using rounddetail::RoundState;
    std::string err;
    RoundState state;

    rounddetail::startRound(ctx, &err);
    rounddetail::buildRequest(ctx, messages_in, &state, &err);
    rounddetail::applyCompress(ctx, &state, last_prompt_tokens_, last_completion_tokens_,
                                last_msg_tokens_);

    // 协作式 cancel 加速:round 开头查 active session 的 cancel 标志,真就立即退(不发任何 chunk)
    if (cancelRequested(ctx)) {
        state.stopped_by_cancel = true;
        emitCancelledRound(ctx, &state, messages_in, round_out, messages_out);
        return;
    }

    if (!streamWithRetry(ctx, &state, &msg_retries_, ctx.llm_msg_max_retries, &err)) {
        // P1 cancel 加速:streamChat 期间若命中 cancel ⇒ 跳过工具执行,但**本轮已产生的内容要落库**
        // （半截正文 / 中断原因 / RoundEnd 事件）⇒ Core 的下一轮开头看到 cancelled_ 直接退出主循环。
        if (state.stopped_by_cancel) {
            err = "cancelled";
            emitCancelledRound(ctx, &state, messages_in, round_out, messages_out);
            return;
        }
        emitFailedRound(ctx, &state, messages_in, round_out, messages_out);
        return;
    }
    // 本轮实际重试次数计入**消息级**累计（跨轮共享；下次任务开始时由 resetRunState 清零）。
    msg_retries_ += state.llm_retries;

    // 🔴 「模型空转」检测：思考/正文行重复率超阈值 ⇒ 自动重试同一请求；
    //    重试用尽仍重复才判失败（不直接判失败 ⇒ 避免误伤正常的长思考）。
    if (!streamWithRepeatRetry(ctx, &state, &err)) {
        if (state.stopped_by_cancel) {
            err = "cancelled";
            emitCancelledRound(ctx, &state, messages_in, round_out, messages_out);
            return;
        }
        emitFailedRound(ctx, &state, messages_in, round_out, messages_out);
        return;
    }

    finishRound(ctx, &state, messages_in, messages_out, round_out);
}

// 拿到模型输出后的收尾：耗时统计 → 工具执行 → 构造输出 → 回填历史 → 发 RoundEnd。
void Round::finishRound(const agent::infra::AgentContext& ctx,
                         rounddetail::RoundState* state,
                         const std::vector<agent::infra::Message>& messages_in,
                         std::vector<agent::infra::Message>* messages_out,
                         agent::infra::Round* round_out) {
    std::string err;
    state->latency_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - state->llm_t0).count();
    state->usage.fallbackByText(state->assistant_text);

    rounddetail::normalizeToolCalls(ctx, state);
    rounddetail::execTools(ctx, state, &err);

    // 🔴 完成判定必须在 fillRoundOutput 之前：failed/error/completed 要进 round_out 才能落库。
    judgeCompletion(ctx, state);

    // 🔴 guard 循环检测（轮末，整轮正文/整轮工具调用）：命中 ⇒ 本轮判失败（带原因）。
    //    判据在 detail::AgentGuard（文本逐轮一致 / 文本段重复 / 工具连续循环 / 工具连续失败）。
    std::string gerr;
    if (roundguard::checkTextLoop(ctx, state->assistant_text, &gerr) ||
        roundguard::checkToolLoop(ctx, state->tool_calls, &gerr)) {
        state->failed = true;
        state->error = gerr;
        // 🔴 guard 中断**原先一条日志都没有**（只有 info 级 logRoundEnd）⇒ oplogs 里查不到。
        //    中断=是 —— 本轮判失败，任务不再往下走。
        agent::product::support::logError(ctx, "round.guard",
                                          "[guard 中断] round=" + std::to_string(ctx.round_id) +
                                              " " + state->error,
                                          true);
    }

    if (round_out) rounddetail::fillRoundOutput(ctx, state, round_out);

    // 记住本轮的**真实**输入/输出 token 与消息估算 —— 下一轮判定「上下文是否超 50%」用。
    // 服务商没报 usage ⇒ 不留真实基线（下一轮退回完整请求体估算，不编数）。
    last_prompt_tokens_ = state->usage.reported ? state->usage.prompt : 0;
    last_completion_tokens_ = state->usage.reported ? state->usage.completion : 0;
    last_msg_tokens_ = agent::internal::compress::estimateMessagesTokens(state->req.messages);

    rounddetail::logRoundEnd(ctx, round_out);

    // 回填 messages_out
    if (messages_out) rounddetail::fillMessagesOut(ctx, state, messages_in, round_out, messages_out);

    // 发布 RoundEnd + RoundEvent(begin=false)
    rounddetail::publishRoundEnd(ctx, round_out);
}

}  // namespace agent::product

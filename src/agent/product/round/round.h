// product/round/round.h —— 单轮执行 Round(1 LLM call + 工具并发 + 结果回填)
#pragma once

#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/message.h"
#include "infra/entity/round.h"

namespace agent::product {

namespace rounddetail {
struct RoundState;   // 单轮执行的可变状态(定义在 product/round/round_exec.h)
}

class Round {
public:
    // 单轮:1 LLM call + 工具执行 + 结果回填
    void runRound(const agent::infra::AgentContext& ctx,
                  const std::vector<agent::infra::Message>& messages_in,
                  std::vector<agent::infra::Message>* messages_out,
                  agent::infra::Round* round_out);

    // 每次任务开始前重置跨轮状态(连续「零工具调用且无完成信号」计数 / 续轮提示 / 消息级重试计数)。
    void resetRunState() {
        silent_rounds_ = 0;
        continue_hint_.clear();
        msg_retries_ = 0;
    }

    // 取出并清空「任务尚未确认完成」的续轮提示(下一轮用;用完即清)。
    std::string takeContinueHint() {
        std::string h;
        h.swap(continue_hint_);
        return h;
    }

private:
    // 🔴 上一轮服务商返回的**真实** token（与日志页占用率同源）。
    //    0 = 还没有真实基线（首轮 / 服务商没报 usage）。
    long long last_prompt_tokens_ = 0;      // 输入侧（prompt_tokens）
    long long last_completion_tokens_ = 0;  // 输出侧（completion_tokens）
    // 上一轮的消息流估算 token（用来算「本轮比上一轮多了多少」）。
    long long last_msg_tokens_ = 0;

    // 拿到模型输出后的收尾：耗时统计 → 工具执行 → 构造输出 → 回填历史 → 发 RoundEnd。
    void finishRound(const agent::infra::AgentContext& ctx, rounddetail::RoundState* state,
                     const std::vector<agent::infra::Message>& messages_in,
                     std::vector<agent::infra::Message>* messages_out,
                     agent::infra::Round* round_out);

    // 完成判定：零工具调用 ⇒ 要么「模型完成」，要么「模型提前收尾」。
    // 🔴 必须在 fillRoundOutput 之前调：failed/error/completed 要进 round_out 才能落库。
    void judgeCompletion(const agent::infra::AgentContext& ctx, rounddetail::RoundState* state);

    // 连续「零工具调用且无完成信号」的轮数（达上限 ⇒ 判提前收尾）。
    int silent_rounds_ = 0;
    // 同一消息(msg_id)跨轮累计的 LLM 重试次数（每次任务开始时清零）。
    // 🔴 与 ctx.llm_max_retries（单轮内重发几次）分工：这个管「整条消息一共重发几次」，
    //    超上限即中断当前 agent 会话。
    int msg_retries_ = 0;
    // 下一轮的续轮提示（渲染进 system 段，告诉模型「任务还没做完」）。
    std::string continue_hint_;

public:
    Round() = default; ~Round() = default;
};

}  // namespace agent::product

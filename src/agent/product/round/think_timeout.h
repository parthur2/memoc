// product/round/think_timeout.h —— 「思考超长」判定的公共入口（检测/落库/提示/文案）
#pragma once

#include <string>

#include "infra/entity/context.h"

namespace agent::product {
namespace rounddetail {

struct RoundState;

// 「思考超长」提示词：发给 LLM 换思路用。
// 参数：minutes = 实际超时的分钟数。返回可直接作为 user 消息正文的文本。
std::string thinkTimeoutHint(int minutes);

// 本轮是否因「思考超长」被判空转（state->think_timeout）。
bool isThinkTimeout(const RoundState* state);

// 重试前把**本次尝试攒下但还没落库**的思考/正文写进 roundlist。
// 🔴 为什么需要：轮末才做整轮落库，而重试会先清空内存累加器
//    ⇒ 不在这里补写，之前几次尝试的思维链就白丢了（现场：4 次尝试只留下最后一次）。
//    写进去的同时记下已写字节数，轮末落库只补差额 ⇒ 不会重复。
// 参数：ctx = 会话上下文；state = 本轮状态（就地改）；subid = 子 Agent 序号（主会话 0）。
// 返回 true = 已写入（或本来就没内容）。
bool persistPendingAttempt(const agent::infra::AgentContext& ctx, RoundState* state, int subid);

}  // namespace rounddetail
}  // namespace agent::product

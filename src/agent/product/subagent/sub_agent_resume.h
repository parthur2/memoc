// product/subagent/sub_agent_resume.h —— 「失败/中断的并行子 Agent 重开」的准入判定与上下文取材。
#pragma once

#include <map>
#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "product/subagent/sub_agent_types.h"
#include "storage/model/entity/session.h"

namespace agent::product::subagent {

// 一个子 Agent 能不能被「重开」的判定结果。
struct ResumeAdmission {
    bool        allowed = false;   // 是否允许重开
    std::string reason;            // 不允许的原因（给模型看的人话）
    int         depth = 0;         // 它的重开链深度（0 = 原始 spawn 出来的）
};

// 判定一个子 Agent 能不能被重开（resume 的准入，**纯逻辑**可单测）。
// 参数：row = 目标子 Agent 行；launch_kind = 它的**生效**派生方式（老数据列值为 0 时用反推值）；
//       depth = 它的重开链深度；already_resumed = 是否已被重开过；
//       cur_msg_id = 当前父消息 id；max_depth = 重开链深度上限（深度 < 它才允许）。
// 返回：判定结果。
ResumeAdmission judgeResume(const agent::storage::model::entity::SubAgentRow& row, int launch_kind,
                             int depth, bool already_resumed, long long cur_msg_id, int max_depth);

// 目标子 Agent 的重开链深度（0 = 原始 spawn；>0 = 从它重开出来的）。
// 参数：pid = 项目 id；row = 目标子 Agent 行；err = 出错原因（可空）。返回：深度。
int resumeDepthOf(long long pid, const agent::storage::model::entity::SubAgentRow& row,
                  std::string* err);

// 目标子 Agent 有没有被重开过（存在 resumed_from = 它的行）。
// 参数：pid = 项目 id；conv_id = 会话；subid = 目标 subid。返回：是否已被重开过。
bool alreadyResumed(long long pid, long long conv_id, long long subid);

// 失败上下文摘要：失败原因 + 已产出部分 + 步骤清单 + 最近几轮的关键动作。
// 参数：pid = 项目 id；row = 失败/中断的子 Agent 行；max_rounds = 取最近几轮（<=0 = 用默认）。
// 返回：可直接拼进新任务书的失败上下文文本。
std::string failureContext(long long pid, const agent::storage::model::entity::SubAgentRow& row,
                           int max_rounds);

// 失败上下文里「最近几轮」取几轮 + 文本总长上限（口径常量）。
inline constexpr int kResumeContextRounds = 5;
inline constexpr long long kResumeContextChars = 4000;

// 老数据 launch_kind=0（未知）⇒ 按**父调度工具的出参**反推它是串行还是并行。
// 判据：同会话里 subid=0 的 agent_invoke / agent_spawn 调用，出参里含它的 subid。
// 参数：pid = 项目 id；conv_id = 会话。返回：subid → launch_kind 的映射（认不出的不在表里）。
std::map<long long, int> reverseLaunchKindMap(long long pid, long long conv_id);

// 生效派生方式（列值优先；列值未知时用反推值兜底）。
inline int effectiveLaunchKind(int stored, int fallback) {
    return stored != kLaunchUnknown ? stored : fallback;
}

}  // namespace agent::product::subagent

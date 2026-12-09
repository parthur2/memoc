// subagent_link.h —— 子 Agent 与父调度调用的关联判定（纯逻辑，可单测；判定在后端，前端只渲染）。
#pragma once

#include <string>
#include <vector>

#include "storage/model/entity/round.h"
#include "storage/model/entity/session.h"
#include "storage/model/entity/tool_call.h"
#include "tool_meta.h"

namespace midware {

// 子 Agent 的父调度调用（谁派生了它）。
struct ParentLink {
    bool        found = false;    // 是否找到父调用
    long long   toolcall_id = 0;  // 父调用行号（toolcalls.toolcall_id）
    std::string tool_name;        // 父调用的工具名
    long long   msg_id = 0;       // 父调用所属消息（toolcalls.msg_id）
    long long   round = 0;        // 父调用所属轮次（toolcalls.roundid）
};

// 工具输出 JSON → 它派生的子 Agent id 列表（通用规则：出参里有 subid / subids）。
// 参数：output = 工具输出 JSON 原文。返回：子 Agent id 列表（没有 ⇒ 空）。
std::vector<long long> subIdsOfOutput(const std::string& output);

// 轮号归一：round_no 为 0 的老行退回「会话内行序」。
// 参数：r = 轮次行。返回：归一后的轮号。
long long roundNoOf(const agent::storage::model::entity::RoundRow& r);

// 工具调用是否失败（toolcalls.status == error）。
// 参数：t = 工具调用行。返回：true = 失败。
bool toolFailed(const agent::storage::model::entity::ToolCallRow& t);

// 子 Agent 是否算「告警」（失败状态 / 失败原因 / 轮次报错 / 工具失败，任一命中）。
// 参数：row = 子 Agent 行；rounds = 它的普通轮；calls = 它的全部工具调用。返回：是否告警。
bool agentHasAlert(const agent::storage::model::entity::SubAgentRow& row,
                   const std::vector<agent::storage::model::entity::RoundRow>& rounds,
                   const std::vector<agent::storage::model::entity::ToolCallRow>& calls);

// 子 Agent 的失败成本（从结构化 errormsg 解出；没有 ⇒ valid = false）。
struct SubAgentCost {
    bool        valid = false;      // 是否带结构化成本
    long long   usage_tokens = 0;    // 失败前已烧掉的 token
    double      performtk = 0.0;     // 平均输出速度（token/秒）
    long long   duration_ms = 0;     // 耗时（毫秒）
    long long   rounds = 0;          // 跑过的轮数
    long long   failed_rounds = 0;   // 失败轮数
};

// 子 Agent 行的 errormsg → 失败成本（结构化段）。
// 参数：row = 子 Agent 行。返回：成本（valid = false = 没有结构化成本）。
SubAgentCost costOf(const agent::storage::model::entity::SubAgentRow& row);

// 子 Agent 的父调度调用：只认**声明了 spawns_subagent** 的工具（查询类工具出参也带 subid，但不是它派生的）。
// 两条判定（先①后②）：
//   ① 出参里有本子 Agent 的 id（工具已收口 ⇒ 出参已落库）；
//   ② 出参还是空的（父调用**还在跑**，或收口时没写回）⇒ 按时序认领：同一条父消息里、
//      创建时间不晚于该子 Agent 的**最晚**一条派生类调用（父调用行先落、子 Agent 行紧跟建）。
//      没有②时子 Agent 在刷新后就认不到父 ⇒ 工具卡里挂不上它、右上角方框也消失。
// 参数：calls = 会话全部工具调用；defs = 工具定义表；id = 子 Agent 号；
//       msg_id = 该子 Agent 归属的父消息行号（0 = 不知道 ⇒ 不按消息过滤）；
//       created_at = 该子 Agent 的创建时刻（0 = 不知道 ⇒ 不按时刻过滤）。
// 返回：父调用（没有 ⇒ found=false）。
ParentLink parentCallOf(const std::vector<agent::storage::model::entity::ToolCallRow>& calls,
                        const ToolDefMap& defs, long long id,
                        long long msg_id = 0, long long created_at = 0);

}  // namespace midware

// project_bridge_subagent.h —— 子 Agent 回包组装（会话级命令与消息详情命令共用一套口径）。
#pragma once

#include "project_bridge_internal.h"
#include "../_util/subagent_link.h"
#include "../_util/tool_meta.h"

#include "storage/model/entity/round.h"
#include "storage/model/entity/session.h"
#include "storage/model/entity/tool_call.h"

#include <vector>

namespace agent::storage { class Storage; }

namespace midware {

// 一次工具调用 → 回包对象（字段名与 toolcalls 表一致）。
// 参数：t = 工具调用行；defs = 工具定义表。返回：回包对象。
Value buildToolValue(const agent::storage::model::entity::ToolCallRow& t, const ToolDefMap& defs);

// 一个子 Agent → 回包对象（含它的轮次 / 工具调用 / 父调用 / 告警）。
// 参数：store = 存储门面；pid/conv_id = 项目与会话；id = 子 Agent 号；
//       calls = 会话全部工具调用；defs = 工具定义表；row = 子 Agent 行。返回：回包对象。
Value buildSubAgentValue(agent::storage::Storage& store, long long pid, long long conv_id,
                         long long id,
                         const std::vector<agent::storage::model::entity::ToolCallRow>& calls,
                         const ToolDefMap& defs,
                         const agent::storage::model::entity::SubAgentRow& row);

// 失败成本 → 回包对象（token / 耗时 / 轮次；界面直接展示「烧了多少才失败」）。
// 参数：cost = 子 Agent 的失败成本。返回：回包对象。
Value subAgentCostValue(const SubAgentCost& cost);

}  // namespace midware

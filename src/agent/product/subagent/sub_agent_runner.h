// product/subagent/sub_agent_runner.h —— 起 / 跑 子 Agent
// 子 Agent 有自己的 Session(独立 Core/Round/Dialog/Prompt/Bus),复用父会话的 conversation_id。
#pragma once

#include <string>

#include "infra/entity/context.h"
#include "product/subagent/sub_agent_types.h"
#include "storage/model/entity/session.h"

namespace agent::product::subagent {

// 子会话 sid:<父sid>#sub<subid>。
// 参数:parent_sid = 父会话 sid；subid = 子 Agent 标识。返回子会话 sid。
std::string childSessionId(const std::string& parent_sid, long long subid);

// 起一个子 Agent(同步跑完;调用线程被阻塞到子 Agent 结束)。
// 参数:parent_ctx = 父会话上下文；spec = 任务书与执行 Agent；out = 出参结果；err = 出错原因(可空)。
bool runSubAgent(const agent::infra::AgentContext& parent_ctx, const SubAgentSpec& spec,
                  SubAgentResult* out, std::string* err);

// 并行起一个子 Agent(立即返回 subid,后台线程里跑)。
// 参数:parent_ctx = 父会话上下文；spec = 任务书与执行 Agent；subid = 出参 subid；err = 出错原因(可空)。
bool spawnSubAgent(const agent::infra::AgentContext& parent_ctx, const SubAgentSpec& spec,
                   long long* subid, std::string* err);

// 取子 Agent 的一行(读库);查不到返回 false。
// 参数:pid = 项目 id；subid = 子 Agent 标识；row = 出参行；err = 出错原因(可空)。
bool loadSubAgentRow(long long pid, long long subid,
                     agent::storage::model::entity::SubAgentRow* row, std::string* err);

}  // namespace agent::product::subagent

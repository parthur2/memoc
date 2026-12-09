// product/agent_registry.h —— Agent yaml 清单 ⇄ registry.db agentlist 的公共同步入口
// 真源 = <exeDir>/.memoc/agent/*.yaml；表里存文件名与显示名，会话/消息只存 agent_id。
#pragma once

#include <map>
#include <string>

#include "infra/entity/agent_def.h"

namespace agent::product {

// 扫目录里的 *.yaml ⇒ registry.db agentlist（同名只更新显示名，不新建 ⇒ agent_id 不变）。
// defs：出参，收集每个 yaml 的 AgentDef（按文件名索引）；可空。
// 返回同步行数（<0 = 失败，err 有值）。
int syncAgentListFromYamlDir(const std::string& agent_dir,
                             std::map<std::string, agent::AgentDef>* defs,
                             std::string* err);

// 把「可作子 Agent」的标记写进 registry.db agentlist.is_subagent（幂等）。
// 参数：agent_name = 子 Agent 执行者的 agent_name；err = 出错原因（可空）。
bool markSubAgentRole(const std::string& agent_name, std::string* err);

}  // namespace agent::product

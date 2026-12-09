// product/bridge/tool_config_loader.h —— 读工具相关配置 → AgentContext
// 这是工具配置的**唯一读取点**：桌面端与 CLI 都调它，避免同一批 keypath 两个读点漂移。
// 覆盖：agent.tool.result.*（结果信封形态）+ agent.tool.file.read_max_chars_kb（读上限）。
#pragma once

#include <string>

#include "infra/entity/context.h"

namespace agent::storage::product::bridge {

/// 从 registry.db 的 agent_config 表读工具相关配置，填到 ctx 上对应字段。
/// 参数：ctx = 会话上下文（就地填）；err = 错误原因（成功时为空）。
bool loadToolConfig(agent::infra::AgentContext* ctx, std::string* err);

}  // namespace agent::storage::product::bridge

// product/bridge/web_config_loader.h —— 读 agent.tool.web.* → WebConfig
// 这是网络工具配置的**唯一读取点**：桌面端与 CLI 都调它，避免同一批 keypath 两个读点漂移。
#pragma once

#include <string>

#include "infra/entity/context.h"

namespace agent::storage::product::bridge {

/// 从 registry.db 的 agent_config 表读 agent.tool.web.*，填成 infra 的 WebConfig。
/// 参数：out = 出参；err = 错误原因（成功时为空）。
bool loadWebSearchConfig(agent::infra::WebConfig* out, std::string* err);

}  // namespace agent::storage::product::bridge

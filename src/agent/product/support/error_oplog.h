// agent/product/support/error_oplog.h —— **所有 agent 异常错误的统一 oplogs 落库入口**。
// 用户 2026-11-01 要求：所有错误（含 LLM 4xx/5xx/超时）都必须进 oplogs 表，
// 并能一眼看出「原因分类（超时/4xx/5xx/网络/配置/错误）」+「是否导致 agent 中断」。
#pragma once

#include <string>

#include "infra/entity/context.h"

namespace agent::product::support {

// 把一条 agent 错误写进 oplogs（logtype=error），带原因分类与中断标记。
// 参数：ctx = 会话上下文（提供 pid/cid/msg_id/round_id 定位）；module = 出错模块；
//       err_text = 错误原文；interrupted = 是否导致 agent 中断。
void logError(const agent::infra::AgentContext& ctx, const std::string& module,
              const std::string& err_text, bool interrupted);

// 同上，但直接给定位 ID（没有 AgentContext 的场景，如僵尸巡检）。
// 参数：pid/cid/msg_id = 定位 ID（0 = 无）；round_id = 轮号（0 = 无）；其余同 logError。
void logErrorById(long long pid, long long cid, long long msg_id, int round_id,
                  const std::string& module, const std::string& err_text, bool interrupted);

}  // namespace agent::product::support

// chat_round_launcher.h —— 起一轮 run 的公共能力（chat_start 与后端队列续跑共用同一条路径）。
#pragma once

#include "../_util/midware.h"
#include "../config/agent_config.h"
#include "include/cef_frame.h"

#include <memory>
#include <string>

namespace midware {

// 起一轮：busy 预检 → assemble → 预插 user 行 → spawn run（异步）。
// outResult 承载成功/失败回包 JSON（与 chat_start 同口径）；返回 true = run 真的起来了。
bool LaunchChatRound(const std::shared_ptr<SessionEntry>& entry, AgentConfig& acfg,
                     CefRefPtr<CefFrame> frame, const std::string& content, int reqId,
                     std::string& outResult);

}  // namespace midware

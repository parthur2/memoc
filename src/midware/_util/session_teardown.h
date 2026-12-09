// midware/_util/session_teardown.h —— 会话级状态的统一回收出口（按层调用）。
// 🔴 per-session 状态散在 utils / agent / midware 三层，各有进程级表；无统一出口 ⇒ 必漏层。
#pragma once

#include <string>

namespace midware {

// 回收某个会话在**各层**留下的进程级状态（会话销毁的唯一出口）。
// 参数：sid = 会话 id（主会话与子 Agent 会话都走同一条路径）。幂等：没有该 sid 时是空操作。
void teardownSessionScopedState(const std::string& sid);

}  // namespace midware

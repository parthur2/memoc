// product/subagent/sub_agent_tracker.h —— 子 Agent 的文件改动收集(会话级)
// 复用 utils/support/file_change_tracker.h 的公共组件,不另造一套机制。
#pragma once

#include <map>
#include <mutex>
#include <string>

#include "support/file_change_tracker.h"

namespace agent::product::subagent {

// 取该会话的文件改动收集器(不存在则创建)。
// 参数:sid = 会话 sid(子 Agent 用自己的 sid)。
memoc::util::FileChangeTracker& trackerFor(const std::string& sid);

// 收口:取该会话已收集的 <changelist> XML 并清空收集器。
// 参数:sid = 会话 sid。返回 XML 原文(空串 = 无改动)。
std::string takeChangelist(const std::string& sid);

// 释放该会话的收集器条目(会话收尾/子 Agent 结束时调)。
// 🔴 为什么必须真的删条目:收集器表是**进程级** map,只清内容不删键 ⇒
//    每跑过一次子 Agent 就永久多一个空条目 ⇒ 长跑进程里键数只增不减。
void eraseTracker(const std::string& sid);

// 收集器表当前条目数(诊断口:会话收尾后应回落)。
size_t trackerCount();

// 从 <changelist> XML 里抽出改动过的文件路径(按出现顺序,去重)。
// 参数:xml = <changelist> 原文。返回文件路径列表。
std::vector<std::string> changedFilePaths(const std::string& xml);

}  // namespace agent::product::subagent

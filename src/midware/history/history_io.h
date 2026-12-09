// history_io.h — SessionEntry::history 的 JSONL 读取（F1 历史落盘的读兼容侧）
#pragma once

#include "../chat/chat_turns.h"   // midware::ChatTurn

#include <optional>
#include <string>
#include <vector>

namespace midware {

// 单行 JSONL → ChatTurn。解析失败（JSON 异常 / role 不合法 / 缺字段）返回 nullopt。
std::optional<ChatTurn> fromJsonl(const std::string& line);

// 从 path 读取历史（按行，跳过坏行 + 空行），返回最多 maxTurns 条（>0 截断尾段；<=0 不截断）。
// 文件不存在返回空 vector；坏行计入诊断并写一次 error.log（最多一次，避免刷屏）。
std::vector<ChatTurn> loadSessionHistory(const std::string& path, int maxTurns);

} // namespace midware

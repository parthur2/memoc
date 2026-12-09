// infra/entity/tool_result.h —— 工具执行结果(纯数据类型)
// 从 infra/tool/tools_manager.h 提取,放 entity 层让 product 可直接 include 而不必带 manager。
// 历史: 原 tools_manager.h 第 19-25 行的 struct ToolResult。
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace agent::infra {

struct ToolResult {
    bool        ok = true;
    std::string output;
    std::string error;
    long long   duration_ms = 0;
    // 工具层给「发给 LLM 的信封」用的结构化元信息（键值对，保序）：
    // exit_code / returned / lines / truncated …。
    // 🔴 不进落库的 output —— 落库仍是干净原文（界面给用户看的就是它）。
    std::vector<std::pair<std::string, std::string>> meta;
};

}  // namespace agent::infra
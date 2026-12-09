// tool_meta.cpp —— 工具元信息（进程级定义表 + 入参取值）
#include "tool_meta.h"

#include "agent/infra/tool/toolsmanager/tools_manager.h"
#include "utils/support/json_path.h"

namespace midware {

namespace {

// 按工具声明的字段路径从入参取值（路径空 ⇒ 空串）。
std::string argByPath(const ToolDefMap& defs, const std::string& tool_name,
                      const std::string& tool_input, const std::string& path) {
    if (tool_name.empty() || tool_input.empty() || path.empty()) return std::string();
    auto it = defs.find(tool_name);
    if (it == defs.end()) return std::string();
    return memoc::util::jsonPathStringFromText(tool_input, path);
}

}  // namespace

ToolDefMap builtinToolDefs() {
    ToolDefMap m;
    for (const auto& t : agent::infra::builtinToolBaseline()) m[t.name] = t;
    return m;
}

std::string toolTargetValue(const ToolDefMap& defs, const std::string& tool_name,
                             const std::string& tool_input) {
    auto it = defs.find(tool_name);
    if (it == defs.end()) return std::string();
    return argByPath(defs, tool_name, tool_input, it->second.target_path);
}

std::string toolNoteValue(const ToolDefMap& defs, const std::string& tool_name,
                          const std::string& tool_input) {
    auto it = defs.find(tool_name);
    if (it == defs.end()) return std::string();
    return argByPath(defs, tool_name, tool_input, it->second.note_path);
}

bool toolSpawnsSubagent(const ToolDefMap& defs, const std::string& tool_name) {
    auto it = defs.find(tool_name);
    if (it == defs.end()) return false;
    return it->second.spawns_subagent;
}

}  // namespace midware

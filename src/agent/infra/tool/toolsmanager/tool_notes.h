// tool/toolsmanager/tool_notes.h —— 工具使用注意事项表（prompt 里唯一一份「注意事项」来源）。
// 工具的描述与参数说明在原生 tools 结构里；这里只放**用法上的坑**，由 {tools} 一个变量渲染。
#pragma once

#include <string>
#include <vector>

#include "infra/entity/prompt_types.h"

namespace agent::infra::tool_notes {

// 一条注意事项：tool = 工具名（只作查表键，不渲染进 prompt）；label = 动作词标签（渲染进 prompt）。
// text = 正文（可含 {os_name} / {shell_commands_block} / {max_steps} / {max_write_chars}，渲染时替换）。
struct ToolNote {
    const char* tool;
    const char* label;
    const char* text;
};

// 某个工具的注意事项（没登记 ⇒ 空串）。
std::string noteFor(const std::string& tool, const PromptInput& in);

// 本次真下发工具的注意事项（按 tools 顺序逐条渲染；白名单外的工具一个字不提）。
std::string notesForTools(const std::vector<ToolDef>& tools, const PromptInput& in);

// 表里登记过的工具名（自检用：每个 key 都得是真工具名）。
std::vector<std::string> registeredToolNames();

}  // namespace agent::infra::tool_notes

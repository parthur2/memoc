// infra/llm/section_protocol.h —— 模型名 → `<section tp=*>` 输出格式（**注入侧唯一真源**）
#pragma once

#include "infra/llm/tool_protocol.h"

#include <string>
#include <string_view>

namespace agent::infra::llm {

// 该模型用 JSON 形态还是 XML 形态（= 工具的同一张表，见文件头）。
inline bool sectionJsonProtocol(std::string_view model) {
    return toolCallProtocolFor(model) == ToolCallProtocol::JsonCompat;
}

// {tasksteps_block} —— 步骤清单的示例块（prompt 里「格式如下：」后面那段）。
inline std::string taskStepsExample(std::string_view model) {
    if (sectionJsonProtocol(model)) {
        return "{\"section\":\"tasksteps\",\"steps\":["
               "{\"index\":1,\"title\":\"检查代码需求\",\"description\":\"具体实现方法\",\"status\":\"done\"},"
               "{\"index\":2,\"title\":\"实现需求\",\"description\":\"具体实现方法\",\"status\":\"running\"},"
               "{\"index\":3,\"title\":\"验证需求是否完成\",\"description\":\"具体实现方法\"}]}";
    }
    return "<section tp=tasksteps>"
           "<step index=1 title=检查代码需求 description=具体实现方法 status=done></step>"
           "<step index=2 title=实现需求 description=具体实现方法 status=running></step>"
           "<step index=3 title=验证需求是否完成 description=具体实现方法></step>"
           "</section>";
}

}  // namespace agent::infra::llm

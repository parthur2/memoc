// infra/entity/tool_def.h —— 工具定义(给 LLM 的 schema)
#pragma once

#include <string>

namespace agent::infra {

struct ToolDef {
    std::string name;             // 工具名
    std::string description;      // 工具描述
    std::string parameters_json;  // JSON Schema 字符串
    // 卡头摘要取哪个入参字段（工具**自己声明**，midware 不再按工具名写死分支）。
    // 支持 "field" / "a.b" / "a[0].b"；空 = 没有摘要。
    std::string target_path;
    // 鼠标悬停时悬浮框显示哪个入参字段（调度工具的任务书）。空 = 不显示悬浮框。
    std::string note_path;
    // 本工具的**出参**里带 subid / subids = 它**派生**的子 Agent（只有派生类工具声明）。
    // 查询/控制类（agent_history / agent_result / agent_wait）不声明：
    //   它们出参里的 subid 是「被查询的那个子 Agent」，不是它派生的 ⇒ 认领会挂错父轮次。
    // agent_resume 声明：它是「重开」——出参 subids 里放的是**新起的**子 Agent（旧的放 resumed_from）。
    bool spawns_subagent = false;
};

}  // namespace agent::infra
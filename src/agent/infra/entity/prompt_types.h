// infra/entity/prompt_types.h —— prompt 组装的纯数据结构(渲染输入)
// product 层只允许 include infra/infra.h + infra/entity/*;渲染实现在 infra/prompt。
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "infra/entity/defaults.h"
#include "infra/entity/proc_info.h"
#include "infra/entity/tool_def.h"

namespace agent::infra {

// 已执行历史里的一条(供 user prompt 渲染)
struct PromptStep {
    int id = 0;
    std::string action;
    std::vector<std::string> params;
    bool ok = false;
    std::string output;
    std::string error;
};

// 一行 Agent 清单(渲染 {agentlist_block}:能派哪个 Agent)
struct PromptAgentInfo {
    long long   agent_id = 0;     // registry.db agentlist.agent_id
    std::string agent_name;       // yaml 文件名
    std::string display_name;     // yaml 的 name 字段
    bool        is_subagent = false;  // 是否可作子 Agent
};

// 一行子 Agent 状态(渲染 {msg_agentlist}:已经派了谁)
struct PromptSubAgentInfo {
    long long   subid = 0;             // subagentlist.subid
    std::string title;                 // 任务标题
    std::string status;                // 状态词(created/running/done/failed/interrupted)
    long long   result_chars = 0;      // result 字符数
    long long   result_summary_chars = 0;  // result_summary 字符数
    long long   rounds = 0;            // 轮数
    long long   tool_calls = 0;        // 工具调用数
    std::vector<std::string> files_changed;  // 改动过的文件
};

// 一个在飞的子 Agent(渲染 {subagent_block}:谁还在跑)
struct PromptRunningSubAgent {
    long long   subid = 0;    // subagentlist.subid
    std::string title;        // 任务标题
    std::string status;       // 状态词
};

// 一次 prompt 拼接所需的全部输入
struct PromptInput {
    bool closing = false;          // 强制收尾轮:不执行工具,只给最终总结
    int max_rounds = 0;            // 总轮数上限(0 = 未知)
    int round = 1;                 // 当前第几轮(1-based)
    int max_steps = kDefaultMaxSteps;  // 每轮最多调用工具数
    std::string project_dir;       // 项目/工作目录(空 = 进程 CWD)
    std::string retry_hint;        // 上轮失败/格式错误的自愈指令
    int max_write_chars = 50;      // file_write 单次写入内容上限(KB)
    std::string model;             // 当前模型名(决定工具调用格式说明)
    // 本轮真下发的工具清单（描述与参数说明在原生 tools 结构里，这里只用于取「注意事项」）。
    std::vector<ToolDef> tools;
    std::string task;              // 用户任务
    std::string plan_block;        // 上一轮模型给出的步骤清单原文
    std::string guard_hint;        // guard 循环警告
    std::string truncated_hint;    // 上轮因工具上限被截断的提示
    std::vector<PromptStep> history; // 已执行历史
    bool resultsummary_required = false; // 是否要求 LLM 用 <resultsummary> 包裹总结（yaml 的 resultsummary 开关）
    std::vector<ProcInfo> processes;    // 当前会话正在运行的子程序（渲染 {processlist_block}）
    std::vector<PromptAgentInfo> agent_catalog;        // 可派的 Agent 清单（{agentlist_block}）
    std::vector<PromptSubAgentInfo> sub_agents;        // 本会话已派出的子 Agent（{msg_agentlist}）
    std::vector<PromptRunningSubAgent> running_sub_agents;  // 在飞的子 Agent（{subagent_block}）
};

}  // namespace agent::infra

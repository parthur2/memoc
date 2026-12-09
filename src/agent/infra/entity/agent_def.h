// entity/agent_def.h —— 多 Agent 配置（agent/*.yaml）的解析结果（纯数据）
#pragma once
#include <string>
#include <vector>

namespace agent {

struct AgentDef {
    std::string name;                       // Agent 名
    std::vector<std::string> prompt;        // agent 专用 prompt 段（按序追加）
    std::vector<std::string> allowed_tools; // 工具权限白名单（空 = 全部允许）
    bool resultsummary = false;             // 是否要求模型用 <resultsummary> 包裹最终总结（{resultsummary_block}）

    // shell 退出码语义：这些命令退出码 1 = "没匹配到"（findstr/grep/dir…），**不是失败**。
    // 不配的话产品会把"没找到"报成 error，模型被无意义的失败信息带偏。
    std::vector<std::string> shell_no_result_commands;

    // 从 agent/*.yaml 加载（文件不存在/解析失败 → 返回空 def，不报错中断）
    static AgentDef loadFromYaml(const std::string& path);
};

}  // namespace agent

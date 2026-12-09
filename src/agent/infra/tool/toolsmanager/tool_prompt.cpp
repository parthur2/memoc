// tool/toolsmanager/tool_prompt.cpp —— 工具相关的 system prompt 渲染（toolsmanager 唯一出口）。
// 工具的描述与参数说明只在原生 tools 结构里；这里只讲「怎么调」与「用的坑」，不重复工具清单。
#include "infra/tool/toolsmanager/tool_prompt.h"

#include "infra/llm/model_profile/model_profile.h"
#include "infra/llm/tool_protocol.h"
#include "infra/tool/toolsmanager/tool_notes.h"

#include <sstream>
#include <string>

namespace agent::infra::tool_prompt {

namespace {

// 原生 function calling 的调用说明（模型档案 native_tools=true 时走这条，默认）。
void appendNativeCall(std::ostringstream& s) {
    s << "工具调用方式（原生 function calling，务必严格遵守）：\n"
         "- 本轮请求已带上可用工具清单（每个工具的名字、说明与参数定义）："
           "**只按清单里声明的名字与参数调用**。\n"
         "- 一个工具调用 = 一次函数调用，参数是 JSON 对象"
           "（字符串按 JSON 规则转义：换行写 \\n、引号写 \\\"）。\n"
         "- **不要在正文里再写一份工具调用文本**"
           "（同一个调用写两遍会被判格式错误，整轮请求被服务端拒绝）。\n"
         "- 一次可以给出多个工具调用（并行执行）；"
           "参数名必须与清单里声明的参数名一致。\n"
         "- 任务完成就不再给出任何工具调用（直接给最终总结，表示完成）。\n";
}

// 正文工具调用协议（模型档案 native_tools=false 时才走；解析侧两种都认）。
void appendTextCall(std::ostringstream& s, bool json_proto) {
    if (json_proto) {
        s << "工具调用格式（JSON，务必严格遵守）：\n"
             "- 每个工具调用输出一个 JSON 对象（不要加代码围栏，不要加 <tool_call> 标签）：\n"
             "    {\"name\": \"工具名\", \"arguments\": {\"参数名\": \"值\"}}\n"
             "- arguments 必须是 JSON 对象；字符串参数按 JSON 规则转义（换行写 \\n、引号写 \\\"）。\n"
             "- 参数名必须与本轮工具清单里声明的参数名一致。\n"
             "- **只用上面那一种写法输出工具调用**，不要同时再写一份正文协议文本"
             "（同一工具调用写两遍会被判为格式错误，整轮请求被服务端拒绝）。\n"
             "- 一次要调用多个工具，就输出一个 JSON 数组："
             "[{\"name\": \"工具名\", \"arguments\": {…}}, …]。\n"
             "如果任务已完成，不再输出任何工具调用（直接给最终总结，表示完成）。\n";
        return;
    }
    s << "工具调用格式（XML，务必严格遵守）：\n"
         "- 每个工具调用用如下 XML 标签格式，**正文无需任何 JSON 转义**"
           "（引号、反斜杠、换行、尖括号都直接写，不会再解析失败）：\n"
         "    <tool_call>\n"
         "    <function=工具名>\n"
         "      <parameter=参数名>值</parameter>\n"
         "    </function>\n"
         "    </tool_call>\n"
         "- 工具名标签也接受闭合式写法 `<function>工具名</function>`（两种等价，但上面那种更规范）。\n"
         "- 参数用**具名**（parameter=xxx）；顺序任意，但参数名必须与本轮工具清单里声明的参数名一致。\n"
         "- **只用上面那一种写法输出工具调用**，不要同时再写一份正文协议文本"
         "（同一工具调用写两遍会被判为格式错误，整轮请求被服务端拒绝）。\n"
         "- 一次要调用多个工具，就连写多个 <tool_call>...</tool_call>。\n"
         "如果任务已完成，不再输出任何 <tool_call>（直接给最终总结，表示完成）。\n";
}

// 通用规约（两种调用方式共用）：单轮步数上限、step 引用、description 可选。
void appendCommonRules(std::ostringstream& s, const PromptInput& in) {
    s << "- **每轮最多调用 " << in.max_steps << " 个工具**：一次给出 " << in.max_steps
      << " 个以内的调用，不要超量；超过的部分不会被执行，要分多轮重新发起。\n"
         "- 想用某步输出：写成 \"{{step.N.output}}\"（N=已执行历史的序号）或 \"{{prev.output}}\"。\n"
         "- description 参数可选（用于一句话说明该步骤，可写可不写）。\n";
}

}  // namespace

std::string renderToolPrompt(const PromptInput& in) {
    const auto profile = llm::modelProfileFor(in.model);
    std::ostringstream s;
    if (profile.native_tools) appendNativeCall(s);
    else appendTextCall(s, profile.tool_protocol == llm::ToolCallProtocol::JsonCompat);
    appendCommonRules(s, in);
    const std::string notes = tool_notes::notesForTools(in.tools, in);
    if (!notes.empty()) s << "\n工具使用注意事项：\n" << notes;
    return s.str();
}

std::string renderProcessList(const PromptInput& in) {
    if (in.processes.empty()) return "";
    std::ostringstream s;
    s << "\n当前会话正在运行的子程序（pid 可直接用于「终止子程序」「查子程序状态」）：\n";
    for (const auto& p : in.processes) {
        s << "- pid=" << p.pid
          << " | 程序id=" << p.proc_id
          << " | 启动时间=" << (p.start_time.empty() ? "(未知)" : p.start_time)
          << " | 位置=" << p.exe_path
          << " | 信息=" << (p.label.empty() ? p.exe_path : p.label)
          << "\n";
    }
    s << "这些程序由本会话启动。你可以选择：查它们的状态、终止它们，或继续做别的事；"
         "不要重复启动同一个程序。\n";
    return s.str();
}

std::string renderAgentList(const PromptInput& in) {
    if (in.agent_catalog.empty()) return "";
    std::ostringstream s;
    s << "\n可用的 Agent（只有「可作子 Agent=是」的 agent_id 才能派出去）：\n";
    for (const auto& a : in.agent_catalog) {
        s << "- agent_id=" << a.agent_id
          << " | 名称=" << a.agent_name
          << " | 显示名=" << (a.display_name.empty() ? a.agent_name : a.display_name)
          << " | 可作子 Agent=" << (a.is_subagent ? "是" : "否") << "\n";
    }
    return s.str();
}

std::string renderMsgAgentList(const PromptInput& in) {
    if (in.sub_agents.empty()) return "";
    std::ostringstream s;
    s << "\n本会话已派出的子 Agent：\n";
    for (const auto& a : in.sub_agents) {
        s << "- subid=" << a.subid
          << " | 标题=" << a.title
          << " | 状态=" << a.status
          << " | result字数=" << a.result_chars
          << " | 摘要字数=" << a.result_summary_chars
          << " | 轮数=" << a.rounds
          << " | 工具调用=" << a.tool_calls;
        if (!a.files_changed.empty()) {
            s << " | 改动文件=";
            for (size_t i = 0; i < a.files_changed.size(); ++i) {
                if (i) s << ",";
                s << a.files_changed[i];
            }
        }
        s << "\n";
    }
    return s.str();
}

std::string renderSubAgentList(const PromptInput& in) {
    if (in.running_sub_agents.empty()) return "";
    std::ostringstream s;
    s << "\n还在跑的子 Agent：\n";
    for (const auto& a : in.running_sub_agents) {
        s << "- subid=" << a.subid << " | 标题=" << a.title << " | 状态=" << a.status << "\n";
    }
    s << "用「取回子 Agent 的结果」把它们的结果取回来。\n";
    return s.str();
}

}  // namespace agent::infra::tool_prompt

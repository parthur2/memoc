// prompt/prompt.cpp —— prompt 模板分发（只做占位符替换，不做工具相关拼接）
// 工具相关的拼接（调用方式 / 注意事项 / 子Agent 与进程清单）全在 toolsmanager 里，见 tool_prompt.h。
#include "infra/prompt/prompt.h"

#include "infra/prompt/history_budget.h"   // 历史文本预算（压缩 + 诊断行保留）

#include "infra/llm/section_protocol.h"   // 模型名 → <section tp=*> 格式（同一张表，见其文件头）
#include "infra/skill/skill_store.h"      // {skills_block}：已安装技能清单
#include "infra/tool/toolsmanager/tool_prompt.h"  // {tools} 等工具相关块的渲染

#include "support/os_util.h"              // {os_name} 占位符：当前运行系统名

#include <sstream>
#include <string>
#include <vector>

namespace agent {

namespace {

// {resultsummary_block}：收尾额外指令——正文给**总结**，正文末尾另给一份**摘要**（空则整段隐藏）
// 🔴 口径（用户 2026-11-14）：**总结是正文，摘要是对总结的摘要** —— 标签只包摘要，不包总结。
//    措辞要点：①只在不再调用工具的那一轮输出（否则工具链断）②标签必须写在**正文**里 ③没做完不要提前收尾。
std::string resultsummaryBlock(const PromptInput& in) {
    if (!in.resultsummary_required) return "";
    return "\n当任务已经完成、**本轮不再需要调用任何工具**时，请按下面的两段式输出：\n"
           "1) 先在正文里写出你的**最终总结**（说清完成了什么 / 关键结果 / 未完成或失败的原因）；\n"
           "2) 然后在正文**末尾另起一行**，用如下 XML 标签给出**这份总结的摘要**（便于下游解析与展示）：\n"
           "    <resultsummary>…摘要文本…</resultsummary>\n"
           "要求：1) 只在「本轮不输出任何工具调用」时输出这一段；"
           "2) 标签必须写在**正文**里（思考过程里写的不算），且**只包摘要、不包总结**；"
           "3) 摘要是总结的再压缩，长度 150-300 字；"
           "4) 还需要调用工具的轮次**不要**输出本段，本段里也不要写工具调用。\n"
           "提醒：任务没做完时**不要**提前收尾 —— 继续调用工具把剩余步骤做完，"
           "只有全部步骤都完成了才输出上面这段总结与摘要。\n";
}

// {project_block}：项目/工作目录提示（空则整段隐藏）
std::string projectBlock(const PromptInput& in) {
    if (in.project_dir.empty()) return "";
    return "\n项目/工作目录：" + in.project_dir + "\n"
           "所有文件读写与 shell 命令都默认围绕该目录进行："
           "用相对路径（如 src/main.cpp）表示该目录下的文件，shell 会在该目录下执行。"
           "除非任务明确指向其他位置，否则不要离开此目录操作。\n";
}

// {tasksteps_block} —— 步骤清单示例块（tasksteps 的格式说明，按模型切 XML / JSON）。
// 格式唯一真源 = llm/section_protocol.h（与工具调用共用同一张模型表）；
// 说明文字仍在 agent/*.yaml 里（status 词表、每轮更新语义），本占位符只换「示例块」。
std::string taskStepsBlock(const PromptInput& in) {
    return infra::llm::taskStepsExample(in.model);
}

// {skills_block}：已安装技能清单（没装技能 ⇒ 整段隐藏）。
std::string skillsBlock(const PromptInput& in) {
    return infra::skill::SkillStore::instance().listBlock();
}

// yaml 里每个 {key} 的**唯一取值点**；未知 key 返回空串（不保留字面，免得把 {xxx} 漏给模型）。
std::string resolveKey(const std::string& key, const PromptInput& in) {
    if (key == "max_rounds")       return std::to_string(in.max_rounds);
    if (key == "max_steps")        return std::to_string(in.max_steps);
    if (key == "max_write_chars")  return std::to_string(in.max_write_chars);
    if (key == "project_dir")      return in.project_dir;
    if (key == "os_name")          return memoc::util::currentOsName();
    if (key == "last_error" || key == "last_error_block") return "";
    if (key == "project_block")    return projectBlock(in);
    if (key == "resultsummary_block") return resultsummaryBlock(in);
    if (key == "tasksteps_block")  return taskStepsBlock(in);
    if (key == "skills_block")     return skillsBlock(in);
    // 下面这五个块都是工具相关的，拼接一律在 toolsmanager 里（不允许外逃）。
    if (key == "tools")            return infra::tool_prompt::renderToolPrompt(in);
    if (key == "processlist_block") return infra::tool_prompt::renderProcessList(in);
    if (key == "agentlist_block")  return infra::tool_prompt::renderAgentList(in);
    if (key == "msg_agentlist")    return infra::tool_prompt::renderMsgAgentList(in);
    if (key == "subagent_block")   return infra::tool_prompt::renderSubAgentList(in);
    return "";
}

// 渲染模板：{{ → 字面 {，}} → 字面 }，{key} → resolveKey
std::string render(const std::string& tmpl, const PromptInput& in) {
    std::string out;
    size_t i = 0;
    while (i < tmpl.size()) {
        if (tmpl[i] == '{' && i + 1 < tmpl.size() && tmpl[i + 1] == '{') { out += '{'; i += 2; continue; }
        if (tmpl[i] == '}' && i + 1 < tmpl.size() && tmpl[i + 1] == '}') { out += '}'; i += 2; continue; }
        if (tmpl[i] == '{') {
            size_t e = tmpl.find('}', i);
            if (e == std::string::npos) { out += tmpl.substr(i); break; }
            out += resolveKey(tmpl.substr(i + 1, e - i - 1), in);
            i = e + 1;
            continue;
        }
        out += tmpl[i];
        i++;
    }
    return out;
}

} // namespace

void PromptBuilder::addAgentPrompt(const std::string& text) {
    if (!text.empty()) agent_.push_back(text);
}

// 组合 system prompt：渲染 agent/*.yaml 的 prompt 段（含占位符替换）。
// 无 agent 配置时回退内置最小提示，保证极端场景仍可用。
    // ---- 收尾轮：停止工具，给最终总结 + 摘要 ----
std::string PromptBuilder::buildSystem(const PromptInput& in) const {
    if (in.closing) {
        std::ostringstream sys;
        for (const auto& a : agent_) sys << render(a, in) << "\n";
        // 🔴 收尾轮的产出形态与正常轮**统一**：正文先写总结 + 正文末尾另起一行给摘要。
        //    旧措辞「直接输出总结文本（不要 JSON）」把摘要要求压掉了 —— 真模型实测
        //    （2026-11-14 MiMo 真 LLM）只交总结、不交标签 ⇒ 收尾轮必然判失败 ⇒ 白跑一轮。
        const std::string tail =
            "请**停止执行任何工具**，根据\"已执行历史\"给出任务的**最终总结**："
            "说明完成了什么、关键结果、以及仍未完成/无法完成的部分。\n"
            "然后在正文**末尾另起一行**，用 <resultsummary>…</resultsummary> 给出"
            "这份总结的**摘要**（150-300 字，只写摘要、不写总结）。";
        if (agent_.empty()) {
            sys << "你是任务执行 Agent。任务最多执行 " << in.max_rounds << " 轮，现已达到上限。\n"
                   << tail;
        } else {
            sys << "\n" << tail;
        }
        // 🔴 摘要要求（正文末尾另起一行给 <resultsummary>）由 yaml 的 {resultsummary_block} 承担
        //    ⇒ 这里**不重复拼**；只有「没有 yaml 提示词」的兜底路径才补一份（两条路径各一份）。
        if (agent_.empty()) sys << resultsummaryBlock(in);
        return sys.str();
    }

    if (agent_.empty()) {
        std::ostringstream sys;
        sys << "你是任务执行 Agent。用户给一个任务，你需要用工具一步步完成。"
               "任务最多执行 " << in.max_rounds << " 轮，每轮最多调用 " << in.max_steps
            << " 个工具。根据任务和历史决定下一步要执行的工具调用。";
        return sys.str();
    }
    std::ostringstream sys;
    for (const auto& a : agent_) sys << render(a, in) << "\n";
    return sys.str();
}

// 组合 user prompt：closing 轮请求总结；正常轮含 guard 警告置顶/任务/进度/截断提示/已执行历史
    // 已执行历史 → 文本（正常轮与收尾轮共用）
std::string PromptBuilder::buildUser(const PromptInput& in) const {
    auto appendHistory = [&](std::ostringstream& u) {
        if (in.history.empty()) {
            u << "(还没有任何执行)\n";
        } else {
            u << "已执行历史：\n";
            for (const auto& st : in.history) {
                u << "[" << st.id << "] " << st.action << " params=";
                if (st.action == "file_write") {
                    if (!st.params.empty()) u << "\"" << st.params[0] << "\"";
                } else {
                    for (const auto& p : st.params) u << "\"" << history::boundedParam(p) << "\" ";
                }
                if (st.ok) u << "-> ok: " << history::boundedOutput(st.output);
                else       u << "-> error: " << history::boundedOutput(st.error);
                u << "\n";
            }
        }
    };

    std::ostringstream user;
    if (in.closing) {
        user << "用户消息:" << in.task << "\n\n";
        if (!in.plan_block.empty())
            user << "你上一轮给出的步骤清单：\n" << in.plan_block << "\n\n";
        appendHistory(user);
        user << "\n请给出最终总结：";
        return user.str();
    }

    if (!in.retry_hint.empty())
        user << "【上一轮你的输出不能执行，本轮必须按下面改】\n" << in.retry_hint << "\n\n";
    if (!in.guard_hint.empty())
        user << "【系统检测到循环警告】\n" << in.guard_hint << "\n\n";
    user << "用户消息:" << in.task << "\n\n";
    if (!in.plan_block.empty())
        user << "你上一轮给出的步骤清单（本轮请在它的基础上更新各步 status，不要推倒重来）：\n"
             << in.plan_block << "\n\n";
    if (in.max_rounds > 0)
        user << "当前进度：第 " << in.round << "/" << in.max_rounds << " 轮\n\n";
    if (!in.truncated_hint.empty())
        user << in.truncated_hint << "\n\n";
    appendHistory(user);
    user << "\n请输出下一步：";
    return user.str();
}

}  // namespace agent

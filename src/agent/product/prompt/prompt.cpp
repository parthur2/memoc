// product/prompt/prompt.cpp —— Prompt 真实组装
// 新架构:build 接 prompts + title_prompt 参数,由 Session 注入。
#include "product/prompt/prompt.h"

#include "infra/infra.h"
#include "infra/entity/prompt_types.h"
#include "product/subagent/sub_agent_history.h"
#include "product/subagent/sub_agent_registry.h"
#include "product/subagent/sub_agent_resume.h"
#include "product/subagent/sub_agent_tracker.h"
#include "product/subagent/sub_agent_types.h"

#include "storage/product/bridge/facade/storage.h"
#include "support/text_util.h"

#include <utility>

namespace agent::product {

namespace {

// 可派的 Agent 清单(渲染 {agentlist_block}):registry.db agentlist 全表。
std::vector<agent::infra::PromptAgentInfo> collectAgentCatalog() {
    std::vector<agent::infra::PromptAgentInfo> out;
    for (const auto& row : agent::storage::Storage::instance().agents().listAgents()) {
        agent::infra::PromptAgentInfo info;
        info.agent_id = row.agent_id;
        info.agent_name = row.agent_name;
        info.display_name = row.display_name;
        info.is_subagent = row.is_subagent == 1;
        out.push_back(info);
    }
    return out;
}

// 本会话已派出的**并行**子 Agent(渲染 {msg_agentlist}):含已完成与未完成。
// 🔴 只列 agent_spawn 派生的：串行的(agent_invoke)是阻塞调用,结果当场就回喂给主 Agent,
//    再列一遍只是噪声(2026-11-03 用户要求)。
std::vector<agent::infra::PromptSubAgentInfo> collectSubAgents(
    const agent::infra::AgentContext& ctx) {
    std::vector<agent::infra::PromptSubAgentInfo> out;
    if (ctx.conversation_id <= 0) return out;
    std::string e;
    const auto rows = agent::storage::Storage::instance().subagents(ctx.project_id).listBy(
        ctx.project_id, ctx.conversation_id, &e);
    // 老数据 launch_kind=0 ⇒ 按父调度工具的出参反推;新数据都有列值 ⇒ 不必查。
    bool need_reverse = false;
    for (const auto& row : rows) {
        if (row.launch_kind == subagent::kLaunchUnknown) { need_reverse = true; break; }
    }
    const auto kinds = need_reverse
                           ? subagent::reverseLaunchKindMap(ctx.project_id, ctx.conversation_id)
                           : std::map<long long, int>();
    auto& rounds = agent::storage::Storage::instance().rounds(ctx.project_id);
    for (const auto& row : rows) {
        const int kind = subagent::effectiveLaunchKind(
            row.launch_kind, kinds.count(row.subid) ? kinds.at(row.subid) : subagent::kLaunchUnknown);
        if (kind != subagent::kLaunchParallel) continue;
        agent::infra::PromptSubAgentInfo info;
        info.subid = row.subid;
        info.title = row.title;
        info.status = subagent::runStatusText(row.runstatus);
        info.result_chars = (long long)memoc::util::utf8CharCount(row.result);
        info.result_summary_chars = (long long)memoc::util::utf8CharCount(row.result_summary);
        const auto list = rounds.listBySub(ctx.project_id, ctx.conversation_id, row.subid, &e);
        info.rounds = (long long)list.size();
        for (const auto& r : list) {
            info.tool_calls += (long long)subagent::parseToolCalls(r.toolcalls).size();
        }
        info.files_changed = subagent::changedFilePaths(row.file_changes);
        out.push_back(info);
    }
    return out;
}

// 在飞的子 Agent(渲染 {subagent_block}):来自进程级注册表。
std::vector<agent::infra::PromptRunningSubAgent> collectRunningSubAgents(
    const agent::infra::AgentContext& ctx) {
    std::vector<agent::infra::PromptRunningSubAgent> out;
    for (const auto& entry : subagent::SubAgentRegistry::instance().runningEntriesByParent(
             ctx.session_id)) {
        agent::infra::PromptRunningSubAgent info;
        info.subid = entry.subid;
        info.title = entry.title;
        info.status = entry.status;
        out.push_back(info);
    }
    return out;
}

// system 段的尾部附加块：自动标题指令 + 「任务尚未确认完成」的续轮提示。
// 🔴 续轮提示放 **system 段**而不是用户消息：用户消息是「用户当前需求」，
//    混进去会被当成需求的一部分(还会污染压缩素材里的 user_demand)。
std::string systemTail(const agent::infra::AgentContext& ctx, const std::string& title_prompt) {
    std::string tail;
    if (!title_prompt.empty()) {
        tail += "\n\n--- 附加要求 ---\n";
        tail += title_prompt;
    }
    if (!ctx.continue_hint.empty()) {
        tail += "\n\n【任务尚未确认完成】\n";
        tail += ctx.continue_hint;
        tail += "\n";
    }
    return tail;
}

// 采样参数灌进请求：温度 + 单次输出上限。
// 🔴 之前这里从不下发 max_tokens ⇒ 推理预算全交服务商默认（65536）⇒ 模型能一口气烧
//    5.8 万 token 的思考（2026-10-26 现场 round 263）。max_tokens 跟 models.max_output 走。
void applySampling(const agent::infra::AgentContext& ctx, agent::infra::Request* req) {
    req->temperature = ctx.llm.temperature > 0 ? ctx.llm.temperature : req->temperature;
    if (ctx.llm.max_output > 0) req->max_tokens = static_cast<int>(ctx.llm.max_output);
    // 🔴 jinja 模板变量原样透传（控制 reasoning 模型的思考强度）。
    //    真源 = 模型库 models.extra 的 "chat_template_kwargs"。
    req->chat_template_kwargs = ctx.llm.chat_template_kwargs;
}

// 填 system prompt 的渲染输入（PromptInput）。
// 参数:ctx = 会话上下文；tools = 本轮工具清单；in = 出参（渲染输入）。
void fillPromptInput(const agent::infra::AgentContext& ctx,
                     const std::vector<agent::infra::ToolDef>& tools,
                     agent::infra::PromptInput* in) {
    in->model = ctx.llm.model;
    in->project_dir = ctx.project_dir;
    in->max_rounds = ctx.max_rounds > 0 ? ctx.max_rounds : agent::infra::kDefaultMaxRounds;
    in->max_steps = ctx.max_steps > 0 ? ctx.max_steps : agent::infra::kDefaultMaxSteps;
    in->resultsummary_required = ctx.resultsummary_required;
    // 本轮是不是收尾轮（异常收尾后由 Core 置位）⇒ prompt 走 closing 分支（停止工具 + 交总结）。
    in->closing = ctx.closing;
    // 当前会话正在运行的子程序：每轮重新拉一次（进程可能已退出/新启动）。
    in->processes = agent::infra::Infra::instance().tools().listProcesses(ctx.session_id);
    // 三个子 Agent 块：能派谁 / 已派谁 / 谁还在跑（每轮重新取）。
    in->agent_catalog = collectAgentCatalog();
    in->sub_agents = collectSubAgents(ctx);
    in->running_sub_agents = collectRunningSubAgents(ctx);
    in->tools = tools;
}

// 解析本次请求用的模型名：会话级 > 环境变量；都没有就是空。
// 空模型由 LlmManager 判「本地配置错误」并立即失败（不兜底硬编码模型名）。
std::string resolveModelName(const agent::infra::AgentContext& ctx) {
    if (!ctx.llm.model.empty()) return ctx.llm.model;
    const char* model = std::getenv("LLM_MODEL");
    return (model && *model) ? std::string(model) : std::string();
}

}  // namespace

agent::infra::Request Prompt::build(const agent::infra::AgentContext& ctx,
                                     const std::vector<agent::infra::Message>& history,
                                     const std::vector<agent::infra::ToolDef>& tools,
                                     const std::vector<std::string>& prompts,
                                     const std::string& title_prompt) {
    agent::infra::Request req;
    // 1. 渲染 system prompt:agent/*.yaml 的 prompt 段(占位符按 ctx 替换)+ 通用兜底
    agent::infra::PromptInput in;
    fillPromptInput(ctx, tools, &in);
    std::string system = agent::infra::Infra::instance().prompt().buildSystem(in, prompts);
    // 1b. system 段尾部附加块（自动标题指令 / 续轮提示）。
    system += systemTail(ctx, title_prompt);
    agent::infra::Message sys_msg;
    sys_msg.role = agent::infra::MessageRole::System;
    sys_msg.content = system;
    req.messages.push_back(std::move(sys_msg));
    // 落库用(roundlist.systemmsg)
    req.system_prompt = system;

    // 2. 历史消息
    for (const auto& m : history) req.messages.push_back(m);

    // 3. tools
    // 🔴 收尾轮**不下发工具**：这轮的职责是交最终总结（正文）+ 摘要（<resultsummary>），
    //    给模型工具定义就等于让它还能动手（副作用）。提示词里也说了「停止执行任何工具」。
    if (ctx.closing) req.tools.clear();
    else req.tools = tools;
    req.stream = true;
    applySampling(ctx, &req);

    // 4. 模型: 会话级优先,环境变量兜底；都没有就是空（⇒ 立即失败，不真发请求）
    req.model = resolveModelName(ctx);

    return req;
}

}  // namespace agent::product

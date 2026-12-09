// chat_assemble.cpp — chat_start 装配链(新架构版)
// 装配 = Agent::createSession(sid) + 灌 ctx(llm/log_paths/project_dir/images) +
// McpManager::startSession + ToolsManager::setBaseline + 订阅 EventBus；
#include "../_util/midware.h"
#include "../_util/midware_internal.h"
#include "../config/agent_config.h"
#include "../config/session_store.h"
#include "../config/provider_store.h"
#include "../config/registry_store.h"
#include "../_util/section_util.h"
#include "../upload/upload_files.h"
#include "../../agent/product/agent.h"
#include "../../agent/product/dialog/dialog.h"
#include "../../agent/product/dialog/dialog_session.h"
#include "../../agent/product/session/session.h"
#include "../../agent/product/subagent/sub_agent_types.h"
#include "../../agent/infra/infra.h"
#include "../../agent/infra/tool/mcp/mcp_manager.h"
#include "../../agent/infra/tool/toolsmanager/tools_manager.h"
#include "../../storage/product/bridge/facade/storage.h"
#include "../../storage/product/bridge/web_config_loader.h"
#include "../../storage/product/bridge/tool_config_loader.h"
#include "../../utils/support/os_util.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace midware {

// ---- LogPaths(midware 端扁平) -> AgentLogPaths(新架构) ----
// mirrorFromMidware:定义在 midware_internal.h(声明),实现移到这里。
agent::infra::AgentLogPaths mirrorFromMidware(const midware::LogPaths& lp) {
    return lp.toInfra();
}

static void StartMCPSessionIfNeeded(const std::shared_ptr<SessionEntry>& entry,
                                    AgentConfig& acfg) {
    // ---- per-session MCP 启停 ----
    // 旧:StartMCPSessionIfNeeded + MCPClient::start + makeMCPTool + tools_->add。
    // 新:McpManager::startSession + listTools + ToolsManager::addToSession。
    // 补完:白名单过滤(ad.allowed_tools),MCP 注入的 tool 必须在白名单内才 add。
    if (!entry) return;
    const std::string& sid = entry->registry_sid;
    if (acfg.mcp_server_cmd.empty()) {
        entry->mcp_status = "off";
        Log("mcp: sid=%s mcp_status=off (mcp_server_cmd empty)", sid.c_str());
        return;
    }
    std::string err;
    if (!agent::infra::McpManager::instance().startSession(sid, acfg.mcp_server_cmd, &err)) {
        entry->mcp_status = "failed";
        WriteErrorLog("mcp: startSession failed sid=%s cmd=%s err=%s",
                      sid.c_str(), acfg.mcp_server_cmd.c_str(), err.c_str());
        return;
    }
    // 把 MCP tools 灌进 session 的工具集(白名单过滤，统一走 ToolsManager 的公共入口)
    auto mcpTools = agent::infra::McpManager::instance().listTools(sid, &err);
    auto& toolsMgr = agent::infra::Infra::instance().tools();
    const auto allowedTools = agent::infra::ToolsManager::filterByAllowed(
        mcpTools, acfg.ad.allowed_tools);
    for (const auto& t : allowedTools) toolsMgr.addToSession(sid, t);
    const size_t skipped = mcpTools.size() - allowedTools.size();
    entry->mcp_status = agent::infra::McpManager::instance().status(sid);
    Log("mcp: sid=%s added %zu tools (skipped %zu by whitelist) status=%s",
        sid.c_str(), allowedTools.size(), skipped, entry->mcp_status.c_str());
}

static agent::infra::LLMConfig resolveEffectiveLlm(const std::shared_ptr<SessionEntry>& entry,
                                                   const agent::infra::LLMConfig& base_llm) {
    // ---- model 切换 re-bind ----
    // 检测 entry->model_mid(前端聊天页模型下拉选中的**模型行主键**),用 provider_store 解析真实 model 字段,
    // 灌进 effective_llm;若 entry->model_in_use 已存在且与新值不同 → 记 log("model change")。
    // 解析失败(NotFound/Invalid) → 静默用 effective_llm 兜底,不阻断装配。
    agent::infra::LLMConfig effective = base_llm;
    if (!entry || entry->model_mid <= 0) {
        entry->model_resolved = effective.model;
        entry->model_in_use = effective.model;
        return effective;
    }
    midware::provider_store::ChatModelParams mp;
    std::string err;
    if (midware::provider_store::resolveChatModelByMid(entry->model_mid, &mp, &err)
        == midware::provider_store::OpStatus::Ok) {
        effective.model = mp.model_id;
        effective.base_url = mp.base_url;
        effective.endpoint_path = mp.endpoint_path;
        effective.api_key = mp.api_key;
        if (!mp.api_type.empty()) effective.api_type = mp.api_type;
        effective.support_vision = (mp.support_vision != 0);
        effective.context_window = mp.context_window;
        effective.max_output     = mp.max_output;
        // 采样温度：模型级参数（models.extra 的 temperature）；0 = 没配 ⇒ 用请求默认 0.7。
        effective.temperature    = mp.temperature;
        // jinja 模板变量（models.extra 的 chat_template_kwargs）；空 = 没配 ⇒ 不下发。
        effective.chat_template_kwargs = mp.chat_template_kwargs;
        entry->model_resolved = mp.model_id;
    } else {
        // 解析失败:log + 保持 effective 原值(回落 acfg.llm)
        Log("[midware] chat_assemble resolveChatModelByMid sid=%s mid=%lld err=%s "
            "(fallback to base_llm.model=%s)",
            entry->session_id.c_str(), entry->model_mid, err.c_str(),
            effective.model.c_str());
        entry->model_resolved = effective.model;
    }
    const std::string old_in_use = entry->model_in_use;
    if (!old_in_use.empty() && old_in_use != effective.model) {
        Log("[midware] chat_assemble sid=%s model change: [%s] -> [%s]",
            entry->session_id.c_str(), old_in_use.c_str(), effective.model.c_str());
    }
    entry->model_in_use = effective.model;
    return effective;
}

// ---- 自动标题注入 ----
// 会话标题为空时 → setTitlePromptFor(model) 注入 Session。
// 注意:setTitlePromptFor 来自 midware/_util/section_util.h(已 include)。
static void applyAutoTitlePrompt(const std::shared_ptr<SessionEntry>& entry,
                                 agent::product::Session& session) {
    if (!entry) return;
    // 仅在 session 真在库里时检查 title(pid < 0 = 纯内存,不查库)
    std::string err;
    std::string title;
    if (entry->db_project_id >= 0 && entry->db_session_id > 0) {
        title = session_store::sessionTitle(entry->db_project_id, entry->db_session_id, &err);
    }
    // 只在会话**第一轮**注入:标题指令是「附加要求」,模型不配合时也不能让它劫持后续轮次;
    // 标题已生成(标题非空)同样不注入。
    const bool need_title_prompt = title.empty() && entry->history.empty();
    if (need_title_prompt) {
        const std::string model = entry->model_resolved.empty()
                                      ? entry->model_in_use
                                      : entry->model_resolved;
        const std::string prompt = midware::setTitlePromptFor(model);
        session.setTitlePrompt(prompt);
        Log("[midware] chat_assemble sid=%s auto-title prompt injected model=%s",
            entry->session_id.c_str(), model.c_str());
    } else {
        Log("[midware] chat_assemble sid=%s title already set (%zu chars), skip auto-title",
            entry->session_id.c_str(), title.size());
    }
}

// 本轮工作目录:chat_project_id(本次提问选中的项目) → db_project_id(会话绑定项目) → 兜底目录。
// 契约 v1.15.3「工作目录按本次提问选中的项目覆盖」在新架构的落点 —— ctx.project_dir 同喂
// 提示词「项目/工作目录：」、文件工具路径根、shell cd 锚点;解析不到则用兜底,行为不变。
static std::string resolveTurnProjectDir(const std::shared_ptr<SessionEntry>& entry,
                                         const std::string& fallback_dir) {
    if (!entry) return fallback_dir;
    const long long pid = (entry->chat_project_id >= 0) ? entry->chat_project_id
                                                       : entry->db_project_id;
    if (pid <= 0) return fallback_dir;
    registry_store::ProjectInfo p;
    if (!registry_store::getProject(pid, &p) || p.path.empty()) {
        Log("[midware] chat_assemble sid=%s 项目 %lld 路径解析失败 ⇒ 用兜底目录 %s",
            entry->session_id.c_str(), pid, fallback_dir.c_str());
        return fallback_dir;
    }
    return p.path;
}

// applySubAgentRoleConfig：把 worker 角色档案（yaml 提示段/白名单/agent_id）与两项上限灌进 agent 层配置槽。
// 真源 = registry 的 agent.agent.worker_agent + agent.subagent.* + .memoc/agent/worker.yaml；agent 层不能 include midware 头 ⇒ 走注入通道。
// 参数：acfg = 已加载的 Agent 配置；err = 出错原因（可空）。
static void applySubAgentRoleConfig(AgentConfig& acfg, std::string* err) {
    agent::product::subagent::SubAgentConfig cfg;
    cfg.worker_agent_name = acfg.worker_agent;
    cfg.max_concurrent    = acfg.subagent_max_concurrent;
    cfg.depth_limit       = acfg.subagent_depth;
    cfg.resume_max_depth  = acfg.subagent_resume_max_depth;
    const agent::AgentDef* def = acfg.defFor(acfg.worker_agent);
    if (def) {
        cfg.worker_prompt_segments      = def->prompt;
        cfg.worker_allowed_tools        = def->allowed_tools;
        cfg.worker_result_summary_required = def->resultsummary;
        cfg.worker_shell_no_result_commands = def->shell_no_result_commands;
    } else if (err) {
        *err = "worker agent yaml not found: " + acfg.worker_agent;
    }
    cfg.worker_agent_id =
        agent::storage::Storage::instance().agents().agentIdByName(acfg.worker_agent);
    agent::product::subagent::setSubAgentConfig(cfg);
}

// ---- 装配子步骤：ctx 构造 ----
// applyToolConfigs：把「网络工具配置」与「工具结果信封配置」灌进 ctx。
// 🔴 两段都走**与 CLI 相同的读取点** ⇒ 同一批 keypath 不会有两个读点漂移。
static void applyToolConfigs(agent::infra::AgentContext* ctx) {
    agent::infra::WebConfig web;
    std::string werr;
    if (agent::storage::product::bridge::loadWebSearchConfig(&web, &werr)) ctx->web = web;
    std::string eerr;
    agent::storage::product::bridge::loadToolConfig(ctx, &eerr);
}

// applyRoundLimits：把「轮次/步数上限 + 重试 + 超时 + guard + 子 Agent + shell 语义」灌进 ctx。
// ctx：待填充的 AgentContext；acfg：已加载的 Agent 配置（这些值都来自 registry 的 agent.* 键）。
static void applyRoundLimits(agent::infra::AgentContext* ctx, AgentConfig& acfg) {
    // 轮数/步数上限来自 registry(agent.round.max_rounds / max_steps_per_round):
    // agent yaml 的 {max_rounds}{max_steps} 占位符渲染的就是这两个值。
    ctx->max_rounds     = acfg.max_rounds;
    ctx->max_steps      = acfg.max_steps;
    // LLM 调用失败重试次数(agent.round.llm_max_retries):同一轮内重发同一请求。
    ctx->llm_max_retries = acfg.llm_max_retries;
    // 同一消息跨轮累计的重试上限(agent.msg.llm_max_retries):超过即中断当前 agent 会话。
    ctx->llm_msg_max_retries = acfg.llm_msg_max_retries;
    // 「任务完成」判定(agent.round.completion_signal / completion_max_silent):
    // 零工具调用**不等于**任务完成 ⇒ 要看模型有没有给显式完成信号；
    // 连续 N 轮都没有 ⇒ 起**收尾轮**（只交最终总结 + 摘要，不执行工具）。
    ctx->completion_signal = acfg.completion_signal;
    ctx->completion_max_silent = acfg.completion_max_silent;
    // 单轮 LLM 总时长上限(agent.round.round_timeout_ms):<=0 = 不限。
    // 🔴 掐断「模型持续吐数据但毫无进展」的空转（现场：单轮 29 分钟不报错）。
    ctx->round_timeout_ms = acfg.round_timeout_ms;
    // 「思考超长」上限(agent.round.think_timeout_ms)：只吐思考、无正文无工具调用持续这么久 ⇒ 判死循环。
    // 🔴 与 round_timeout_ms 分工：后者是整轮墙钟(20 分钟)，这个是思考段预算(15 分钟)。
    ctx->think_timeout_ms = acfg.think_timeout_ms;
    // guard 循环检测阈值(agent.guard.*)。
    ctx->guard = acfg.guard;
    // 命中「重复率超限」后的自动重试次数(agent.guard.repeat_retries)。
    ctx->guard_repeat_retries = acfg.guard_repeat_retries;
    // 进程输出保留上限(单位 KB → 字节)；<=0 时工具层退回 kProcOutputMaxBytes。
    ctx->proc_output_max_bytes = (long long)acfg.proc_output_max_kb * 1024;
    // 子 Agent 上限(registry 的 agent.subagent.*):并发数 + 嵌套深度。
    ctx->max_concurrent_subagents = acfg.subagent_max_concurrent;
    ctx->subagent_depth_limit     = acfg.subagent_depth;
    // shell 语义(agent yaml):no_result 命令退出码 1 = 没匹配到(不是失败)。
    ctx->shell_no_result_commands = acfg.ad.shell_no_result_commands;
}

// buildAgentContext：构造 AgentContext（灌 llm/project_dir/轮次上限/vision/web 与工具信封）。
// entry：会话条目；acfg：已加载的 Agent 配置；effective_llm：按 model_mid 解析出的 LLM 配置。
static agent::infra::AgentContext buildAgentContext(
    const std::shared_ptr<SessionEntry>& entry, AgentConfig& acfg,
    const agent::infra::LLMConfig& effective_llm) {
    agent::infra::AgentContext ctx;
    ctx.session_id     = entry->registry_sid;
    ctx.project_id     = entry->db_project_id;
    ctx.conversation_id = entry->db_session_id;
    ctx.message_id     = entry->req_id;
    ctx.llm            = effective_llm;
    ctx.log_paths      = mirrorFromMidware(acfg.logPathsFor(entry->session_id));
    ctx.project_dir    = resolveTurnProjectDir(entry, acfg.cwdFor(entry->session_id));
    applyRoundLimits(&ctx, acfg);
    // vision 同步:ctx.images 与 ctx.llm.images 必须一致(vision pipeline Round 内部读 ctx.llm.images)
    // 图片在这里统一解析成 data URI（base64）⇒ 请求体里真能带上图片（此前 image_urls 是死字段）。
    std::string imgNote;
    ctx.images     = upload::imagesToDataUris(entry->pending_images,
                                              effective_llm.support_vision, &imgNote);
    ctx.llm.images = ctx.images;
    entry->images_note = imgNote;
    // 网络工具配置(agent.tool.web.*):与 CLI 走同一个读取点(bridge::loadWebSearchConfig),
    // 避免同一批 keypath 两个读点漂移;配置每轮重读 ⇒ 改配置下一轮即生效。
    applyToolConfigs(&ctx);
    return ctx;
}

// ---- 装配子步骤：Dialog 接入 ----
// applyDialogHistory：把 entry->history 灌进 DialogSession(Core 内部 load 的同时,
// midware 端把内存历史作为初值,避免 Round 第一次取 messages 时拿空)；失败/空都不阻断装配。
static void applyDialogHistory(const std::shared_ptr<SessionEntry>& entry,
                               agent::product::Session& session,
                               const agent::infra::AgentContext& ctx) {
    std::string derr;
    if (session.dialog().session().load(ctx.project_id, ctx.conversation_id, &derr)) {
        // 若 entry->history 非空,用其覆盖(Core 也会再 load,这里只是把 midware 端历史前置)
        if (!entry->history.empty()) {
            std::vector<agent::infra::Message> msgs;
            msgs.reserve(entry->history.size());
            for (const auto& t : entry->history) {
                agent::infra::Message m;
                if (t.role == "assistant") m.role = agent::infra::MessageRole::Assistant;
                else if (t.role == "system") m.role = agent::infra::MessageRole::System;
                else if (t.role == "tool") m.role = agent::infra::MessageRole::Tool;
                else m.role = agent::infra::MessageRole::User;
                m.content = t.text;
                msgs.push_back(std::move(m));
            }
            session.dialog().session().set(std::move(msgs));
        }
    } else if (!derr.empty()) {
        WriteErrorLog("[midware] Dialog::load sid=%s cid=%lld err=%s",
                      entry->registry_sid.c_str(),
                      (long long)ctx.conversation_id, derr.c_str());
    }
}

// applySessionTooling：灌本会话工具基线（含 MCP 前置）+ 把 worker 角色档案灌进 agent 层配置槽。
// 真源 = registry 的 agent.agent.worker_agent + agent.subagent.* + .memoc/agent/worker.yaml；agent 层不能 include midware 头 ⇒ 走注入通道。
// 参数：entry = 会话条目；acfg = 已加载的 Agent 配置。
static void applySessionTooling(const std::shared_ptr<SessionEntry>& entry,
                                 AgentConfig& acfg) {
    // 工具集:进程级基线 + per-session MCP 注入
    auto baseline = acfg.sharedToolBaseline();
    agent::infra::Infra::instance().tools().setBaseline(
        entry->registry_sid, std::move(baseline), acfg.ad.allowed_tools);
    // 子 Agent 角色档案(worker 的提示段/白名单/agent_id + 并发与深度上限)。
    std::string serr;
    applySubAgentRoleConfig(acfg, &serr);
    if (!serr.empty()) {
        Log("[midware] 子 Agent 角色档案装配失败 sid=%s err=%s",
            entry->registry_sid.c_str(), serr.c_str());
    }
}

// ---- 装配主函数 ----
// 新架构:获取/创建 Session,灌 ctx + tools,启动 MCP。
// 业务补完:Dialog 接入 + model 切换 + vision 同步 + MCP 白名单 + 自动标题注入。
std::string AssembleChatSession(const std::shared_ptr<SessionEntry>& entry,
                                AgentConfig& acfg, CefRefPtr<CefFrame> /*frame*/,
                                ChatRunCtx* /*ctxForSinkCarry*/) {
    if (!entry) return "session not found";
    if (entry->registry_sid.empty()) entry->registry_sid = entry->session_id;
    acfg.ensureLoaded();
    acfg.ensureProjectDir(entry->session_id);

    // 拿/建 Session
    auto& agent = agent::product::Agent::instance();
    if (!agent.ok()) {
        std::string err;
        if (!agent.init(&err)) return "Agent::init failed: " + err;
    }
    auto& session = agent.createSession(entry->registry_sid);

    // model 切换 re-bind:把 entry->model_mid 解析成 effective_llm
    const agent::infra::LLMConfig effective_llm = resolveEffectiveLlm(entry, acfg.llm);

    // 灌 ctx(LlmConfig + project_dir)
    agent::infra::AgentContext ctx = buildAgentContext(entry, acfg, effective_llm);
    session.bindContext(ctx);

    // agent yaml 的 prompt 段灌进 Session(与 CLI 路径同一入口):
    // 桌面端此前只用了 allowed_tools 白名单,prompt 段被整段丢弃 →
    // system prompt 走 infra 硬编码兜底,模型拿不到步骤清单/工具说明/系统名等指令。
    if (!acfg.ad.prompt.empty()) session.setAgentPrompts(acfg.ad.prompt);
    session.setResultSummaryRequired(acfg.ad.resultsummary);

    applySessionTooling(entry, acfg);

    applyDialogHistory(entry, session, ctx);

    // 自动标题注入(必须在 setBaseline 之后、StartMCPSession 之前;调用顺序对 setBaseline 无影响)
    applyAutoTitlePrompt(entry, session);

    // MCP 启停(含白名单过滤)
    StartMCPSessionIfNeeded(entry, acfg);

    Log("chat_assemble new-arch sid=%s registry_sid=%s mcp=%s model_in_use=%s",
        entry->session_id.c_str(), entry->registry_sid.c_str(),
        entry->mcp_status.c_str(), entry->model_in_use.c_str());
    return "";
}

// ---- InjectSessionId ----
std::string InjectSessionId(const std::string& sid, const std::string& innerJson) {
    std::string sidField = "\"sessionId\":\"" + JsonEscape(sid) + "\",";
    if (!innerJson.empty() && innerJson[0] == '{') {
        return std::string("{") + sidField + innerJson.substr(1);
    }
    return std::string("{") + sidField + "\"rows\":" + innerJson + "}";
}

} // namespace midware

// midware/_util/midware_storage_settings.cpp —— midware 存储适配层:注入 AgentSettings
// 承载模型目录与 agent 配置注入 AgentSettings(模型表/result 白名单),供启动期装配调用。
#include "midware/_util/midware_storage_impl.h"

#include "support/json_mini.h"
#include "support/model_extra.h"

namespace midware {

namespace {

}  // namespace

void applyModelCatalogToSettings(agent::AgentSettings& s) {
    s.models.clear();
    // 库没开(开库失败)→ 模型目录读不到就留空,由上层用内置默认值;
    // 绝不在未开库时解引用 store 指针(那是空指针解引用)。
    std::string e;
    if (!Store::instance().ensureOpen(&e)) return;
    auto providers = Store::instance().listProviders();
    for (auto& p : providers) {
        if (p.status == 0) continue;
        // 该供应商的默认端点路径（设置页「端点路径」那一格选中的）；空 = 回退 /chat/completions。
        const std::string endpoint_path = defaultChatEndpointPath(p.id, p.base_url);
        // 遍历该 provider 的模型;每个模型注册到 s.models,key 用 "<provider>/<model_id>"
        for (auto& m : Store::instance().listModels(p.id)) {
            if (m.status == 0) continue;
            agent::ModelDef md;
            md.baseurl = p.base_url;
            md.endpoint_path = endpoint_path;
            md.apikey = p.api_key;
            md.display_name = m.display_name;
            md.api_type = p.api_type;
            md.modelid = m.model_id;
            // 模型上下文限制（models.context_window / max_output）—— 灌进 ModelDef，
            // 供 agent 侧写 roundlist.usage 的 limits 段（模型限制 vs 本轮实际占用）。
            md.context_window = m.context_window;
            md.max_output = m.max_output;
            // 采样温度：模型级参数存 models.extra 的 JSON（不新增 DB 列）。
            md.temperature = agent::model_extra::temperature(m.extra);
            // jinja 模板变量（控制 reasoning 模型的思考强度）；空 = 没配 = 不下发。
            md.chat_template_kwargs = agent::model_extra::chatTemplateKwargs(m.extra);
            std::string key = p.name + "/" + m.model_id;
            s.models[key] = md;
            if (m.is_default) s.default_model_id = key;
        }
    }
}
namespace {

// 段名必须与 registry 里实际写入的 keypath 完全一致：
// getRaw 对 (keypath,keyname) 做精确匹配，段名写错 → 整段读不到 → 配置静默失效。
constexpr CfgDiag* kNoDiag = nullptr;

std::size_t toSize(int v) { return v > 0 ? static_cast<std::size_t>(v) : 0; }

// agent.agent / agent.llm 段：主/子角色 Agent 名 + LLM 运行参数。
void applyAgentLlmSection(Store& st, agent::AgentSettings& s) {
    s.default_main_agent = st.getStr(CfgTable::Agent, "agent.agent", "default_main_agent",
                                     s.default_main_agent, kNoDiag, nullptr);
    s.worker_agent = st.getStr(CfgTable::Agent, "agent.agent", "worker_agent",
                               s.worker_agent, kNoDiag, nullptr);
    s.timeout_sec = st.getInt(CfgTable::Agent, "agent.llm", "timeout_sec",
                              s.timeout_sec, kNoDiag, nullptr);
    s.parallel_tool_calls = st.getInt(CfgTable::Agent, "agent.llm", "parallel_tool_calls",
                                      s.parallel_tool_calls, kNoDiag, nullptr);
    s.max_tool_calls = st.getInt(CfgTable::Agent, "agent.llm", "max_tool_calls",
                                  s.max_tool_calls, kNoDiag, nullptr);
}

// agent.subagent 段：子 Agent 的嵌套深度上限与并发上限。
void applySubAgentSection(Store& st, agent::AgentSettings& s) {
    s.subagent_depth = st.getInt(CfgTable::Agent, "agent.subagent", "depth",
                                 s.subagent_depth, kNoDiag, nullptr);
    s.subagent_max_concurrent = st.getInt(CfgTable::Agent, "agent.subagent", "max_concurrent",
                                           s.subagent_max_concurrent, kNoDiag, nullptr);
    s.subagent_resume_max_depth = st.getInt(CfgTable::Agent, "agent.subagent", "resume_max_depth",
                                             s.subagent_resume_max_depth, kNoDiag, nullptr);
}

// agent.round 段：轮次/步数上限与失败即停。
void applyRoundSection(Store& st, agent::AgentSettings& s) {
    s.max_rounds = st.getInt(CfgTable::Agent, "agent.round", "max_rounds",
                             s.max_rounds, kNoDiag, nullptr);
    s.max_steps_per_round = st.getInt(CfgTable::Agent, "agent.round", "max_steps_per_round",
                                      s.max_steps_per_round, kNoDiag, nullptr);
    s.llm_max_retries = st.getInt(CfgTable::Agent, "agent.round", "llm_max_retries",
                                  s.llm_max_retries, kNoDiag, nullptr);
    // 同一消息跨轮累计的重试上限（agent.msg 段）：超过即中断当前 agent 会话。
    s.llm_msg_max_retries = st.getInt(CfgTable::Agent, "agent.msg", "llm_max_retries",
                                       s.llm_msg_max_retries, kNoDiag, nullptr);
    // 「任务完成」判定：completion_signal=0 ⇒ 零工具调用即完成（旧行为，兼容开关）。
    s.completion_signal = st.getInt(CfgTable::Agent, "agent.round", "completion_signal",
                                    s.completion_signal, kNoDiag, nullptr);
    // 连续几轮「零工具调用且无完成信号」⇒ 起收尾轮（0 = 关闭收尾轮 ⇒ 直接判失败）。
    s.completion_max_silent = st.getInt(CfgTable::Agent, "agent.round", "completion_max_silent",
                                         s.completion_max_silent, kNoDiag, nullptr);
    // 单轮 LLM 总时长上限（毫秒）：<=0 = 不限。
    s.round_timeout_ms = st.getInt(CfgTable::Agent, "agent.round", "round_timeout_ms",
                                   s.round_timeout_ms, kNoDiag, nullptr);
    // 「思考超长」上限（毫秒）：只吐思考、无正文无工具调用持续这么久 ⇒ 判死循环。<=0 = 关闭。
    s.think_timeout_ms = st.getInt(CfgTable::Agent, "agent.round", "think_timeout_ms",
                                   s.think_timeout_ms, kNoDiag, nullptr);
    s.stop_on_fail = st.getBool(CfgTable::Agent, "agent.round", "stop_on_fail",
                                 s.stop_on_fail, kNoDiag, nullptr);
}

// agent.mcp / agent.tool.* 段：MCP 服务端、文件与进程工具上限、工具说明策略。
void applyToolSection(Store& st, agent::AgentSettings& s) {
    s.mcp_server = st.getStr(CfgTable::Agent, "agent.mcp", "server_cmd",
                             s.mcp_server, kNoDiag, nullptr);
    s.file_read_per_page = st.getInt(CfgTable::Agent, "agent.tool.file", "read_per_page",
                                     s.file_read_per_page, kNoDiag, nullptr);
    s.file_read_max_chars = st.getInt(CfgTable::Agent, "agent.tool.file", "read_max_chars_kb",
                                      s.file_read_max_chars, kNoDiag, nullptr);
    s.max_write_chars = st.getInt(CfgTable::Agent, "agent.tool.file", "write_max_chars_kb",
                                   s.max_write_chars, kNoDiag, nullptr);
    // agent.tool.proc 段（进程输出保留上限，单位 KB）
    s.proc_output_max_kb = st.getInt(CfgTable::Agent, "agent.tool.proc", "output_max_kb",
                                     s.proc_output_max_kb, kNoDiag, nullptr);
    // agent.tool.desc 段（工具说明强制：是否必须有说明 / 最短字符数 / 不合规怎么处理）
    s.tool_desc_required = st.getBool(CfgTable::Agent, "agent.tool.desc", "required",
                                      s.tool_desc_required, kNoDiag, nullptr);
    s.tool_desc_min_len = st.getInt(CfgTable::Agent, "agent.tool.desc", "min_len",
                                    s.tool_desc_min_len, kNoDiag, nullptr);
    s.tool_desc_violation = st.getEnumStr(CfgTable::Agent, "agent.tool.desc", "violation",
                                          s.tool_desc_violation,
                                          {"skip", "error", "warn"}, kNoDiag, nullptr);
}

// agent.guard 段：循环守卫阈值（轮次/字符/工具连错）。
void applyGuardSection(Store& st, agent::AgentSettings& s) {
    s.guard_enabled = st.getBool(CfgTable::Agent, "agent.guard", "enabled",
                                 s.guard_enabled, kNoDiag, nullptr);
    s.guard_min_section_chars = toSize(st.getInt(CfgTable::Agent, "agent.guard", "min_section_chars",
                                             static_cast<int>(s.guard_min_section_chars), kNoDiag, nullptr));
    s.guard_max_number_of_cycles = st.getInt(CfgTable::Agent, "agent.guard", "max_number_of_cycles",
                                              s.guard_max_number_of_cycles, kNoDiag, nullptr);
    s.guard_min_text_chars = toSize(st.getInt(CfgTable::Agent, "agent.guard", "min_text_chars",
                                           static_cast<int>(s.guard_min_text_chars), kNoDiag, nullptr));
    s.guard_tool_cycle_max = st.getInt(CfgTable::Agent, "agent.guard", "tool_cycle_max",
                                        s.guard_tool_cycle_max, kNoDiag, nullptr);
    s.guard_tool_group_cycle_max = st.getInt(CfgTable::Agent, "agent.guard", "tool_group_cycle_max",
                                              s.guard_tool_group_cycle_max, kNoDiag, nullptr);
    s.guard_tool_max_consecutive_errors =
        st.getInt(CfgTable::Agent, "agent.guard", "tool_max_consecutive_errors",
                  s.guard_tool_max_consecutive_errors, kNoDiag, nullptr);
    s.guard_warn_threshold = st.getInt(CfgTable::Agent, "agent.guard", "warn_threshold",
                                       s.guard_warn_threshold, kNoDiag, nullptr);
    s.loop_exit_threshold = st.getInt(CfgTable::Agent, "agent.guard", "loop_exit_threshold",
                                      s.loop_exit_threshold, kNoDiag, nullptr);
    // 重复率检测：本轮文本行重复率超此值（百分比）⇒ 判「模型空转」。
    s.guard_repeat_ratio = st.getInt(CfgTable::Agent, "agent.guard", "repeat_ratio",
                                     s.guard_repeat_ratio, kNoDiag, nullptr);
    // 命中重复率后的自动重试次数：重试用尽仍重复才判本轮失败。
    s.guard_repeat_retries = st.getInt(CfgTable::Agent, "agent.guard", "repeat_retries",
                                       s.guard_repeat_retries, kNoDiag, nullptr);
    s.guard_log_path = st.getStr(CfgTable::Agent, "agent.guard", "log_path",
                                 s.guard_log_path, kNoDiag, nullptr);
}

// agent.llmlog 段：各路日志开关。
void applyLlmlogSection(Store& st, agent::AgentSettings& s) {
    s.llmlog_trace    = st.getBool(CfgTable::Agent, "agent.llmlog", "trace",    s.llmlog_trace,    kNoDiag, nullptr);
    s.llmlog_tool     = st.getBool(CfgTable::Agent, "agent.llmlog", "tool",     s.llmlog_tool,     kNoDiag, nullptr);
    s.llmlog_request  = st.getBool(CfgTable::Agent, "agent.llmlog", "request",  s.llmlog_request,  kNoDiag, nullptr);
    s.llmlog_response = st.getBool(CfgTable::Agent, "agent.llmlog", "response", s.llmlog_response, kNoDiag, nullptr);
    s.llmlog_content  = st.getBool(CfgTable::Agent, "agent.llmlog", "content",  s.llmlog_content,  kNoDiag, nullptr);
    s.llmlog_msg      = st.getBool(CfgTable::Agent, "agent.llmlog", "msg",      s.llmlog_msg,      kNoDiag, nullptr);
    s.llmlog_loop     = st.getBool(CfgTable::Agent, "agent.llmlog", "loop",     s.llmlog_loop,     kNoDiag, nullptr);
    s.llmlog_warn     = st.getBool(CfgTable::Agent, "agent.llmlog", "warn",     s.llmlog_warn,     kNoDiag, nullptr);
}

// agent.result 段：收尾统计文件与白名单（逗号分隔）。
void applyResultSection(Store& st, agent::AgentSettings& s) {
    s.result_file = st.getStr(CfgTable::Agent, "agent.result", "file",
                              s.result_file, kNoDiag, nullptr);
    const std::string wl = st.getStr(CfgTable::Agent, "agent.result", "whitelist", "", kNoDiag, nullptr);
    s.result_whitelist.clear();
    std::string cur;
    for (char c : wl) {
        if (c == ',') {
            if (!cur.empty()) s.result_whitelist.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) s.result_whitelist.push_back(cur);
}

}  // namespace

void applyAgentConfigToSettings(agent::AgentSettings& s) {
    // 库没开 → 运行参数保留上层传入的内置默认值，不解引用空 store。
    std::string e;
    if (!Store::instance().ensureOpen(&e)) return;
    Store& st = Store::instance();

    applyAgentLlmSection(st, s);
    applySubAgentSection(st, s);
    applyRoundSection(st, s);
    applyToolSection(st, s);
    applyGuardSection(st, s);
    applyLlmlogSection(st, s);
    applyResultSection(st, s);
}

}  // namespace midware

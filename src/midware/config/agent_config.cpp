// midware/config/agent_config.cpp —— memoc 端 Agent 配置单实现（新架构版）。
// 加载序：providers∪models → 默认模型回退 → agent_config 表 → 灌 LLMConfig → webview 段 + AgentDef。
// Agent 配置加载链已从分散头收敛到 midware/_util/midware_storage.h（适配层内部走新 Storage facade）。
#include "agent_config.h"
#include "agent_config_internal.h"   // TU 私有 helpers(路径解析 / config 源加载)
#include "midware/_util/midware_storage.h"   // midware::applyModelCatalogToSettings / applyAgentConfigToSettings / ConfigStore
#include "storage/product/bridge/facade/storage.h"   // agent::storage::Storage（agentlist：yaml 清单 → agentlist 表）
#include "../agent/infra/tool/toolsmanager/tools_manager.h"      // agent::infra::ToolsManager(per-session 基线)
#include "../agent/infra/tool/toolsmanager/tool_desc_policy.h"  // 工具说明强制策略(infra 纯函数)
#include "../agent/internal/internal.h"            // 内部机制注册表(压缩等,独立于用户会话)
#include "../agent/product/agent_registry.h"       // agent::product::syncAgentListFromYamlDir / markSubAgentRole
#include "../_util/midware.h"                       // DirU8 / WriteErrorLog / Log
#include "support/path_util.h"
#include "support/warn_log.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace midware {

// ==================== LogPaths -> AgentLogPaths ====================

agent::infra::AgentLogPaths LogPaths::toInfra() const {
    agent::infra::AgentLogPaths a;
    a.llm_trace    = llm_trace;
    a.llm_request  = llm_request;
    a.llm_response = llm_response;
    a.llm_tool     = llm_tool;
    a.llm_mcp      = llm_mcp;
    a.llm_content  = llm_content;
    a.llm_msg      = llm_msg;
    a.guard_log    = guard_log;
    a.warn_log     = warn_log;
    a.llmlog_dir   = llmlog_dir;
    return a;
}

// ==================== AgentConfig ====================

AgentConfig& AgentConfig::instance() {
    static AgentConfig inst;
    return inst;
}

void AgentConfig::ensureLoaded() {
    if (loaded_.load(std::memory_order_acquire)) return;
    // 🔴 2026-10-28：这里用**独立的 load_mu_**（不再与 defs_ / project_dir / baselines_ 共用一把）。
    //    共用时 loadImpl() 里的 setAgentDef() 会二次 lock 同一把 ⇒ 桌面端启动即崩
    //    （MSVC std::mutex 同线程二次 lock ⇒ system_error(EDEADLK) ⇒ 0xC0000409）。
    std::lock_guard<std::mutex> g(load_mu_);
    if (loaded_.load(std::memory_order_relaxed)) return;
    loadImpl();
    loaded_.store(true, std::memory_order_release);
}

namespace {

// (a) registry.db 的 providers ∪ models → AgentSettings 模型段(唯一真源)。
agent::AgentSettings readModelCatalog() {
    agent::AgentSettings s;
    // Worker-7:走 midware 适配层(内部走新 Storage::providers() 列 providers+endpoints+models
    // 并填 s.models / s.default_model_id)。
    midware::applyModelCatalogToSettings(s);
    if (s.models.empty()) {
        memoc::util::logWarn("registry.db 未配置模型(providers/models 为空)");
    }
    return s;
}

// (b) 默认模型回退(baseurl=http://127.0.0.1:8091/v1, model=qwen27B)。
agent::ModelDef selectDefaultModel(const agent::AgentSettings& s) {
    agent::ModelDef def;
    def.baseurl  = "http://127.0.0.1:8091/v1";
    def.modelid  = "qwen27B";
    def.apikey   = "";
    def.api_type = "openai";
    if (!s.default_model_id.empty()) {
        auto it = s.models.find(s.default_model_id);
        if (it != s.models.end()) def = it->second;
    }
    return def;
}

// (c) 把 AgentSettings 字段灌入 infra::LLMConfig(替代旧 LLMLoopConfig)。
//     LLMConfig 是新架构 ctx.llm 的字段,由 midware 在 chat_start 装配期写入 ctx;
//     max_rounds / timeout 走 max_rounds_ 字段(在 self 上),故 s 此处不用。
void mapIntoLlmConfig(const agent::AgentSettings& s, const agent::ModelDef& def,
                      agent::infra::LLMConfig& llm) {
    llm.base_url  = def.baseurl;
    // 端点路径（供应商默认端点）：空 = 没配 ⇒ 运行时回退 /chat/completions。
    llm.endpoint_path = def.endpoint_path;
    llm.model     = def.modelid;
    llm.api_key   = def.apikey;
    llm.api_type  = def.api_type.empty() ? std::string("openai_chat") : def.api_type;
    // 模型上下文限制（registry.db 的 models.context_window / max_output；0 = 未填 = 未知）。
    // 随 ctx.llm 进 agent ⇒ 写进 roundlist.usage 的 limits 段。
    llm.context_window = def.context_window;
    llm.max_output     = def.max_output;
    // 采样温度：模型级参数（models.extra 的 temperature）；0 = 没配 ⇒ 用请求默认 0.7。
    llm.temperature    = def.temperature;
    // jinja 模板变量（models.extra 的 chat_template_kwargs）；空 = 没配 ⇒ 不下发。
    llm.chat_template_kwargs = def.chat_template_kwargs;
    // 默认不开 vision(per-chat model_id 切到支持 vision 的模型时 midware 写 true)
    llm.support_vision = false;
    llm.images.clear();
    (void)s;
}

// 绑定地址只允许 loopback：非回环一律回落 127.0.0.1 并记 error.log（安全边界）。
std::string loopbackBind(const std::string& raw, const char* key) {
    std::string v = raw.empty() ? std::string("127.0.0.1") : raw;
    std::string b = v;
    for (auto& c : b) c = (char)std::tolower((unsigned char)c);
    if (b == "127.0.0.1" || b == "localhost" || b == "::1") return v;
    WriteErrorLog("[AgentConfig] webview.%s=%s 非 loopback → 回落 127.0.0.1(安全边界)", key, v.c_str());
    return "127.0.0.1";
}

// (d) 解析 webview 段 + llmlog.dir + ws_events_bind loopback 校验 + MCP 兜底。
void parseWebviewAndApply(const WebviewBlock& wb, AgentConfig& self) {
    self.project_dir             = wb.project_dir;
    self.webview_project_scope   = wb.project_scope.empty() ? std::string("shared") : wb.project_scope;
    self.webview_chat_stream     = wb.chat_stream;
    self.history_max_turns       = wb.history_max_turns;
    self.webview_cdp_port        = wb.cdp_port;
    self.llmlog_dir              = resolveLogDir(wb.llmlog_dir, cachedExeDir());

    // WS 事件通道（主通道）：一条连接承载全部会话，绑定同样只允许 loopback。
    self.webview_ws_events           = wb.ws_events;
    self.webview_ws_events_bind      = loopbackBind(wb.ws_events_bind, "ws_events_bind");
    self.webview_ws_buffer_frames    = wb.ws_buffer_frames > 0 ? wb.ws_buffer_frames : 2000;
    self.webview_ws_buffer_bytes     = wb.ws_buffer_bytes > 0 ? wb.ws_buffer_bytes : 2097152;
    self.webview_ws_ping_interval_sec = wb.ws_ping_interval_sec > 0 ? wb.ws_ping_interval_sec : 15;
    self.webview_ws_idle_timeout_sec = wb.ws_idle_timeout_sec >= 0 ? wb.ws_idle_timeout_sec : 90;

    self.mcp_server_cmd   = wb.mcp_server_cmd;
    self.mcp_server_scope = wb.mcp_server_scope.empty() ? std::string("per_session") : wb.mcp_server_scope;
}

// 扫 <exeDir>/.memoc/agent/*.yaml ⇒ registry.db.agentlist（会话/消息的 agent 归属存 agent_id）。
// cfg：出参，收集每个 yaml 的 AgentDef（按文件名索引）⇒ 主/子角色各有各的 prompt 与白名单；返回同步行数（<0 = 失败）。
static int syncAgentListFromYaml(const std::string& exeDir,
                                 AgentConfig* cfg,
                                 std::string* err) {
    const std::string agentDir = joinPath(exeDir,
        std::string(agent::kRuntimeConfigDirName) + "/agent");
    std::map<std::string, agent::AgentDef> defs;
    const int n = agent::product::syncAgentListFromYamlDir(agentDir, &defs, err);
    if (cfg) {
        for (const auto& kv : defs) cfg->setAgentDef(kv.first, kv.second);
    }
    return n;
}

// 把「可作子 Agent」的标记写进 registry.db agentlist.is_subagent。
// 真源 = registry 的 agent.agent.worker_agent（子 Agent 跑哪个 yaml）⇒ 换执行者只改配置不改代码；幂等（每次装配重写一次）。
// 参数：worker_agent = 子 Agent 执行者的 agent_name；err = 出错原因（可空）。
static void markWorkerAsSubAgent(const std::string& worker_agent, std::string* err) {
    agent::product::markSubAgentRole(worker_agent, err);
}

// 加载内部机制 yaml（独立于用户会话的功能性 LLM 对话）：每个机制一个 yaml，登记进内部注册表。
// 新增机制 = 加 yaml + 写它自己的 cpp（会话逻辑不动）。
// 参数：exeDir = 可执行文件目录（内部机制 yaml 在 <exeDir>/.memoc/agent/ 下）。
static void loadInternalMechanisms(const std::string& exeDir) {
    for (const char* name : {"compress"}) {
        const std::string path = joinPath(exeDir,
            std::string(agent::kRuntimeConfigDirName) + "/agent/" + name + ".yaml");
        std::string ierr;
        if (!agent::internal::InternalRegistry::instance().loadFromYaml(path, &ierr)) {
            Log("[AgentConfig] 内部机制 yaml 加载失败 %s: %s", path.c_str(), ierr.c_str());
        }
    }
}

// (e) 加载 AgentDef + 内部机制定义 + llmlog 开关 + warn.log 路径。
void loadAgentDefAndLogs(const std::string& exeDir, AgentConfig& self) {
    {
        std::string aerr;
        const int n = syncAgentListFromYaml(exeDir, &self, &aerr);
        if (n < 0) Log("[AgentConfig] agentlist 同步失败 %s", aerr.c_str());
    }
    if (!self.st.default_main_agent.empty()) {
        const std::string agentYamlPath = joinPath(exeDir,
            std::string(agent::kRuntimeConfigDirName) + "/agent/" +
            self.st.default_main_agent + ".yaml");
        self.ad = agent::AgentDef::loadFromYaml(agentYamlPath);
    }
    // 子角色：Agent 名 + 嵌套深度上限 + 并发上限 + 重开链深度上限（来自 registry 的 agent.agent / agent.subagent 段）。
    self.worker_agent            = self.st.worker_agent;
    self.subagent_depth          = self.st.subagent_depth;
    self.subagent_max_concurrent = self.st.subagent_max_concurrent;
    self.subagent_resume_max_depth = self.st.subagent_resume_max_depth;
    // 子 Agent 执行者标记为「可派」（is_subagent=1）⇒ agent_invoke/spawn 能用它。
    {
        std::string werr;
        markWorkerAsSubAgent(self.worker_agent, &werr);
        if (!werr.empty()) Log("[AgentConfig] worker 标记失败 %s", werr.c_str());
    }

    loadInternalMechanisms(exeDir);

    self.llmlog_trace    = self.st.llmlog_trace;
    self.llmlog_tool     = self.st.llmlog_tool;
    self.llmlog_request  = self.st.llmlog_request;
    self.llmlog_response = self.st.llmlog_response;
    self.llmlog_content  = self.st.llmlog_content;
    self.llmlog_msg      = self.st.llmlog_msg;
    self.llmlog_loop     = self.st.llmlog_loop;
    self.llmlog_warn     = self.st.llmlog_warn;

    memoc::util::setWarnLog(joinPath(self.llmlog_dir, "warn.log"));

    Log("[AgentConfig] baseurl=%s model=%s api_type=%s",
        self.llm.base_url.c_str(), self.llm.model.c_str(), self.llm.api_type.c_str());
    Log("[AgentConfig] llmlog_dir=%s timeout_sec=%d max_rounds=%d history_max_turns=%d "
        "cdp_port=%d ws_events=%d scope=%s",
        self.llmlog_dir.c_str(), self.timeout_sec, self.max_rounds,
        self.history_max_turns, self.webview_cdp_port, (int)self.webview_ws_events,
        self.webview_project_scope.c_str());
}

} // anonymous (loadImpl 子步骤)

void AgentConfig::loadImpl() {
    const std::string exeDir = cachedExeDir();

    st = readModelCatalog();
    agent::ModelDef def = selectDefaultModel(st);

    WebviewBlock wb;
    {
        // Worker-7:从 agent::db::registry() + ConfigStore(ch) 改到 midware::Store::instance()
        // + midware::ConfigStore（CfgTable::Agent）。ensureSchema 与 applyAgentConfigToSettings
        // 都通过适配层走新 Storage facade。
        const auto& st_ref = midware::Store::instance();
        if (!st_ref.ok()) {
            WriteErrorLog("[AgentConfig] 配置表打开失败，运行参数按内置默认值");
        }
        midware::ConfigStore cs(midware::CfgTable::Agent);
        std::string se;
        cs.ensureSchema(&se);
        midware::applyAgentConfigToSettings(st);
        wb = readWebviewBlockFromStore(cs);
    }

    // 新架构字段映射
    mapIntoLlmConfig(st, def, llm);
    // 多轮控制从 AgentSettings 拿(旧 LLMLoopConfig 里的字段)
    max_rounds  = st.max_rounds;
    max_steps   = st.max_steps_per_round;
    llm_max_retries = st.llm_max_retries;
    llm_msg_max_retries = st.llm_msg_max_retries;
    timeout_sec = st.timeout_sec;
    proc_output_max_kb = st.proc_output_max_kb;
    // 「任务完成」判定 + guard 阈值(agent.round.* / agent.guard.*)。
    completion_signal = st.completion_signal;
    completion_max_silent = st.completion_max_silent;
    round_timeout_ms = st.round_timeout_ms;
    think_timeout_ms = st.think_timeout_ms;
    guard.enabled = st.guard_enabled;
    guard.max_number_of_cycles = st.guard_max_number_of_cycles;
    guard.tool_cycle_max = st.guard_tool_cycle_max;
    guard.tool_group_cycle_max = st.guard_tool_group_cycle_max;
    guard.tool_max_consecutive_errors = st.guard_tool_max_consecutive_errors;
    guard.warn_threshold = st.guard_warn_threshold;
    guard.min_section_chars = st.guard_min_section_chars;
    guard.min_text_chars = st.guard_min_text_chars;
    guard.repeat_ratio = st.guard_repeat_ratio;
    guard_repeat_retries = st.guard_repeat_retries;
    parseWebviewAndApply(wb, *this);
    loadAgentDefAndLogs(exeDir, *this);
}

// ==================== ensureProjectDir / cwdFor / logPathsFor ====================

std::string AgentConfig::ensureProjectDir(const std::string& /*sid*/) {
    if (project_dir_ready_.load(std::memory_order_acquire)) return project_dir;
    std::lock_guard<std::mutex> g(state_mu_);
    if (project_dir_ready_.load(std::memory_order_relaxed)) return project_dir;
    const std::string exeDir = cachedExeDir();
    project_dir = resolveAndEnsureProjectDir(project_dir, exeDir);
    project_dir_ready_.store(true, std::memory_order_release);
    return project_dir;
}

std::string AgentConfig::cwdFor(const std::string& sid) {
    ensureProjectDir(sid);
    if (webview_project_scope == "per_session") {
        std::string p = joinPath(project_dir, std::string("sessions/") + sid);
        std::error_code ec;
        std::filesystem::create_directories(memoc::util::utf8Path(p), ec);
        if (ec) {
            WriteErrorLog("cwdFor 创建 per_session 目录失败 %s: %s",
                          p.c_str(), ec.message().c_str());
        }
        return p;
    }
    return project_dir;
}

// ==================== logPathsFor ====================

namespace {

std::string buildPerSidPath(bool enabled, const std::string& llmlog_dir,
                            const std::string& base, const std::string& sidS,
                            const std::string& ext) {
    if (!enabled) return {};
    return joinPath(llmlog_dir, base + "_" + sidS + ext);
}

std::string buildMcpPath(const std::string& llmlog_dir, const std::string& sidS) {
    return joinPath(llmlog_dir, std::string("llm_mcp_") + sidS + ".jsonl");
}

} // anonymous (logPathsFor 子步骤)

LogPaths AgentConfig::logPathsFor(const std::string& sid) {
    ensureLoaded();
    const std::string sidS = sid8(sid);
    LogPaths lp;
    lp.llmlog_dir   = llmlog_dir;
    lp.llm_trace    = buildPerSidPath(llmlog_trace,    llmlog_dir, "llm_trace",    sidS, ".jsonl");
    lp.llm_request  = buildPerSidPath(llmlog_request,  llmlog_dir, "llm_request",  sidS, ".jsonl");
    lp.llm_response = buildPerSidPath(llmlog_response, llmlog_dir, "llm_response", sidS, ".jsonl");
    lp.llm_tool     = buildPerSidPath(llmlog_tool,     llmlog_dir, "llm_tool",     sidS, ".jsonl");
    lp.llm_content  = buildPerSidPath(llmlog_content,  llmlog_dir, "llm_content",  sidS, ".log");
    lp.llm_msg      = buildPerSidPath(llmlog_msg,      llmlog_dir, "llm_msg",      sidS, ".log");
    lp.guard_log    = buildPerSidPath(llmlog_loop,     llmlog_dir, "llm.loop",     sidS, ".log");
    lp.warn_log     = buildPerSidPath(llmlog_warn,     llmlog_dir, "warn",         sidS, ".log");
    lp.llm_mcp      = buildMcpPath(llmlog_dir, sidS);
    return lp;
}

// ==================== 工具说明强制 ====================

namespace {

// registry 的 agent.tool.desc.violation 文本 → 策略动作。
agent::infra::ToolDescAction toolDescActionOf(const std::string& v) {
    if (v == "error") return agent::infra::ToolDescAction::Error;
    if (v == "warn")  return agent::infra::ToolDescAction::Warn;
    return agent::infra::ToolDescAction::Skip;
}

} // anonymous

// 按 agent.tool.desc.* 配置强制工具必须有说明（要说明「这个命令目的是要做什么」）。
// 不合规的工具：skip=不装配（模型看不到）/ error=记错误并保留 / warn=保留但补兜底说明。
void AgentConfig::enforceToolDescriptions(std::vector<agent::infra::ToolDef>& tools) {
    agent::infra::ToolDescPolicy policy;
    policy.required = st.tool_desc_required;
    policy.min_len = st.tool_desc_min_len;
    policy.action = toolDescActionOf(st.tool_desc_violation);
    auto res = agent::infra::applyToolDescPolicy(tools, policy);
    for (const auto& v : res.violations) {
        WriteErrorLog("[AgentConfig] 工具 %s 说明不合规：%s（violation=%s）",
                      v.name.c_str(), v.reason.c_str(), st.tool_desc_violation.c_str());
    }
    if (res.has_error) {
        WriteErrorLog("[AgentConfig] 工具说明强制失败：violation=error 且存在不合规工具");
    }
    tools = std::move(res.tools);
}

std::vector<agent::infra::ToolDef> AgentConfig::sharedToolBaseline() {
    return sharedToolBaseline(st.default_main_agent);
}

std::vector<agent::infra::ToolDef> AgentConfig::sharedToolBaseline(const std::string& agent_name) {
    // ==================== sharedToolBaseline ====================
    // 新架构:返回 agent::infra::ToolDef 列表(进程级 shared baseline),midware 在
    // chat_start 装配期调 ToolsManager::setBaseline(sid, copy(shared_baseline))。
    // 🔴 ensureLoaded() 内部会 lock(load_mu_) ⇒ 必须在**未持锁**时先调它(否则自死锁)。
    ensureLoaded();
    const std::string name = agent_name.empty() ? st.default_main_agent : agent_name;
    std::lock_guard<std::mutex> g(state_mu_);
    auto cached = baselines_.find(name);
    if (cached != baselines_.end()) return cached->second;
    // 工具清单的唯一真源在 infra（builtinToolBaseline），此处不再另写一份。
    std::vector<agent::infra::ToolDef> tools = agent::infra::builtinToolBaseline();
    // 按该 Agent 的 allowed_tools 过滤(空 = 全部)；查不到该 Agent ⇒ 不过滤。
    // 白名单过滤统一走 ToolsManager 的公共入口，不再各写一份 std::find。
    const agent::AgentDef* def = defFor(name);
    if (def) {
        tools = agent::infra::ToolsManager::filterByAllowed(tools, def->allowed_tools);
    }
    // 工具说明强制（registry 的 agent.tool.desc.* 配置）：没有说明的工具模型没法用。
    enforceToolDescriptions(tools);
    baselines_[name] = tools;
    return tools;
}

const agent::AgentDef* AgentConfig::defFor(const std::string& agent_name) const {
    if (agent_name.empty()) return nullptr;
    // 🔴 2026-10-28：defs_ 现在由 defs_mu_ 保护 ⇒ 读侧同样要加锁
    //    （此前读侧完全不加锁，是靠「写只发生在启动期」这个巧合才没出事）。
    //    ⚠️ 返回的是**元素指针**：锁在返回时已释放，调用方须立即使用。
    std::lock_guard<std::mutex> g(defs_mu_);
    auto it = defs_.find(agent_name);
    return it == defs_.end() ? nullptr : &it->second;
}

void AgentConfig::setAgentDef(const std::string& agent_name, const agent::AgentDef& def) {
    if (agent_name.empty()) return;
    // 🔴 独立 defs_mu_：这条路径会在 ensureLoaded()（持 load_mu_）期间被调到，
    //    与加载锁不是同一把 ⇒ 不会同线程二次 lock。
    std::lock_guard<std::mutex> g(defs_mu_);
    defs_[agent_name] = def;
}

// ==================== buildTask ====================

namespace {

std::string truncateOne(const std::string& in) {
    const size_t kSingleMaxBytes = 50 * 1024;
    if (in.size() > kSingleMaxBytes) {
        std::string s = in.substr(0, kSingleMaxBytes);
        s += "...(单条截断)";
        return s;
    }
    return in;
}

void trimToTotalMaxBytes(std::string& body) {
    const size_t kTotalMaxBytes = 100 * 1024;
    if (body.size() <= kTotalMaxBytes) return;
    size_t keep = kTotalMaxBytes;
    size_t drop = body.size() - keep;
    size_t sep = body.find("\n---\n", drop);
    if (sep != std::string::npos) drop = sep + 5;
    body.erase(0, drop);
}

} // anonymous (buildTask 子步骤)

std::string AgentConfig::buildTask(const std::string& user_text) const {
    std::string body;
    body.reserve(100 * 1024);
    body += truncateOne(user_text);
    trimToTotalMaxBytes(body);
    return body;
}

} // namespace midware

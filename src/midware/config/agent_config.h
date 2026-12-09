// midware/agent_config.h —— memoc 端 Agent 配置单例(新架构版)
// 配置真源 = registry.db(providers/models + base_config/agent_config)，键清单见
// storage/config_defaults.h；llm/log_paths/ad 三组字段由装配期灌进 ctx。
#pragma once

#include "../agent/infra/entity/guard_types.h"        // agent::infra::GuardSettings
#include "../agent/infra/entity/llm_config.h"        // agent::infra::LLMConfig
#include "../agent/infra/entity/log_paths.h"         // agent::infra::AgentLogPaths
#include "../agent/infra/entity/tool_def.h"          // agent::infra::ToolDef
#include "../utils/support/settings.h"               // agent::AgentSettings / ModelDef
#include "../agent/infra/prompt/agent.h"             // agent::AgentDef(已迁到 infra)

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace midware {

// Per-sid 日志路径集合(供 UI 展示,新架构字段为 agent::infra::AgentLogPaths,
// 本结构保留为 midware 端给 chat_assemble.cpp / bridge_chat_cmds.cpp 用的扁平形态)
struct LogPaths {
    std::string llm_trace;     // → <llmlog_dir>/llm_trace_<sid8>.jsonl
    std::string llm_request;   // → <llmlog_dir>/llm_request_<sid8>.jsonl
    std::string llm_response;  // → <llmlog_dir>/llm_response_<sid8>.jsonl
    std::string llm_tool;      // → <llmlog_dir>/llm_tool_<sid8>.jsonl
    std::string llm_mcp;       // → <llmlog_dir>/llm_mcp_<sid8>.jsonl
    std::string llm_content;   // → <llmlog_dir>/llm_content_<sid8>.log
    std::string llm_msg;       // → <llmlog_dir>/llm_msg_<sid8>.log
    std::string guard_log;     // → <llmlog_dir>/llm.loop_<sid8>.log
    std::string warn_log;      // → <llmlog_dir>/warn_<sid8>.log
    std::string llmlog_dir;    // 公共:完整目录(绝对、UTF-8)

    // 转新架构类型
    agent::infra::AgentLogPaths toInfra() const;
};

// 进程级单例。所有字段在 ensureLoaded() 后才可信,未加载时读到的为默认值。
struct AgentConfig {
    // 配置源数据
    agent::AgentSettings st;                  // 完整 AgentSettings(消费方可直接用)

    // ---- 新架构字段 ----
    agent::infra::LLMConfig llm;              // 由 AgentSettings 映射而来(替代旧 LLMLoopConfig)
    agent::AgentDef ad;                       // 主角色 AgentDef(default_main_agent 对应的 yaml)
    // 子角色 Agent 名(worker_agent):子 Agent 跑哪个 yaml。
    std::string worker_agent = "worker";
    // 子 Agent 嵌套深度上限(subagent_depth):1 = 子 Agent 不能再往下派。
    int subagent_depth = 1;
    // 同时在飞的子 Agent 上限(subagent_max_concurrent)。
    int subagent_max_concurrent = 4;
    // 子 Agent 重开链深度上限(subagent_resume_max_depth)。
    int subagent_resume_max_depth = 1;

    // webview 段
    std::string project_dir;
    std::string webview_project_scope;        // "shared" / "per_session"
    bool        webview_chat_stream = true;
    int         history_max_turns = 200;
    int         webview_cdp_port = 0;
    // WS 事件通道（主通道，取代 CEF JS 桥）：一条连接多路复用全部会话。
    bool        webview_ws_events = true;
    std::string webview_ws_events_bind = "127.0.0.1";
    int         webview_ws_buffer_frames = 2000;    // 每会话环形缓冲条数上限
    int         webview_ws_buffer_bytes = 2097152;   // 每会话环形缓冲字节上限
    int         webview_ws_ping_interval_sec = 15;   // 服务端心跳间隔（秒）
    int         webview_ws_idle_timeout_sec = 90;    // 连接空闲判死阈值（秒；0 = 不判死）

    // llmlog 段
    std::string llmlog_dir;
    bool        llmlog_trace    = true;
    bool        llmlog_tool     = true;
    bool        llmlog_request  = true;
    bool        llmlog_response = true;
    bool        llmlog_content  = true;
    bool        llmlog_msg      = true;
    bool        llmlog_loop     = true;
    bool        llmlog_warn     = true;

    // MCP 段(装配期 chat_assemble 用)
    std::string mcp_server_cmd;
    std::string mcp_server_scope = "per_session";

    // 多轮 / 守卫 段(真源 = registry.db 的 agent_config.agent.round.max_rounds;此处仅占位,值由 loadImpl 覆盖)
    int         max_rounds = 500;
    int         max_steps = 8;         // 每轮最多工具调用数(agent.round.max_steps_per_round)
    int         llm_max_retries = 3;   // LLM 调用失败重试次数(agent.round.llm_max_retries;口径=重试次数)
    // 同一消息跨轮累计的 LLM 重试上限(agent.msg.llm_max_retries)；超过即中断当前 agent 会话。
    int         llm_msg_max_retries = 20;
    int         timeout_sec = 0;
    // 「任务完成」判定(agent.round.*)：1=需要显式完成信号；0=零工具调用即完成(旧行为)。
    int         completion_signal = 1;
    int         completion_max_silent = 2;  // 连续几轮无完成信号 ⇒ 判提前收尾
    // 单轮 LLM 调用总时长上限(毫秒)：<=0 = 不限(agent.round.round_timeout_ms)。
    int         round_timeout_ms = 1200000;
    // 「思考超长」上限(毫秒)：单轮内只吐思考、无正文无工具调用持续这么久 ⇒ 判死循环。
    // 🔴 与 round_timeout_ms 分工：后者是整轮墙钟(20 分钟)，这个是思考段预算(15 分钟)。
    int         think_timeout_ms = 900000;

    // guard 循环检测阈值(agent.guard.*)：装配期灌进 AgentContext。
    agent::infra::GuardSettings guard;
    // 命中「重复率超限」后的自动重试次数(agent.guard.repeat_retries)。
    int         guard_repeat_retries = 3;

    // 进程工具段(装配期灌进 AgentContext;单位 KB)
    int         proc_output_max_kb = 64;  // 进程输出保留上限，超限只保留最新一段

    // 单例
    static AgentConfig& instance();
    void ensureLoaded();
    std::string ensureProjectDir(const std::string& sid);
    std::string cwdFor(const std::string& sid);
    LogPaths logPathsFor(const std::string& sid);

    // 取进程级 shared tool baseline(按 ad.allowed_tools 过滤白名单)
    std::vector<agent::infra::ToolDef> sharedToolBaseline();
    // 按 Agent 名取 shared tool baseline(按该 Agent 的 allowed_tools 过滤白名单)。
    // agent_name 为空 ⇒ 回落主角色。主/子角色各有各的白名单 ⇒ 基线必须按名缓存。
    std::vector<agent::infra::ToolDef> sharedToolBaseline(const std::string& agent_name);
    // 按 Agent 名取 AgentDef(.memoc/agent/<名>.yaml);查不到返回 nullptr。
    const agent::AgentDef* defFor(const std::string& agent_name) const;
    // 登记一个 AgentDef(装配期扫描 yaml 时调;按 yaml 文件名索引)。
    // 参数:agent_name = yaml 文件名(不含扩展名);def = 该 yaml 的解析结果。
    void setAgentDef(const std::string& agent_name, const agent::AgentDef& def);

    // 本轮提问 → task 文本（只带本轮提问：历史由 agent 的 DialogSession 从库里读成
    // 结构化消息，这里再拼一遍会让同一段对话在 prompt 里出现两次）。
    std::string buildTask(const std::string& user_text) const;

private:
    // 工具说明强制：按 agent.tool.desc.* 配置过滤/标记说明不合规的工具。
    void enforceToolDescriptions(std::vector<agent::infra::ToolDef>& tools);

    AgentConfig() = default;
    AgentConfig(const AgentConfig&) = delete;
    AgentConfig& operator=(const AgentConfig&) = delete;

    // 🔴 2026-10-28：一把 mu_ 同时保护 4 组互不相干的状态 ⇒ 加载流程里调任何
    //    「自己也要加锁」的成员函数就会**同线程二次 lock** 同一把锁 ⇒
    //    MSVC 的 std::mutex 在这种情况下抛 system_error(EDEADLK) ⇒ 未捕获 ⇒ 桌面端闪退。
    //    实际踩中的那条：ensureLoaded() 持 mu_ → loadImpl() → setAgentDef() 又 lock(mu_)。
    //    ⇒ 拆成三把互不重叠的锁：加载流程 / 派生状态 / AgentDef 表。
    //    锁序：load_mu_ → {state_mu_ | defs_mu_}（无反向路径 ⇒ 无死锁）。
    mutable std::mutex load_mu_;   // 加载流程（ensureLoaded）：保护 loaded_ / st
    mutable std::mutex state_mu_;  // 派生状态：project_dir / baselines_
    mutable std::mutex defs_mu_;   // AgentDef 表：defs_
    std::atomic<bool> loaded_{false};
    std::atomic<bool> project_dir_ready_{false};
    void loadImpl();

    // 已扫描到的 AgentDef(按 yaml 文件名)与按名缓存的工具基线。
    std::unordered_map<std::string, agent::AgentDef> defs_;
    std::unordered_map<std::string, std::vector<agent::infra::ToolDef>> baselines_;
};
} // namespace midware

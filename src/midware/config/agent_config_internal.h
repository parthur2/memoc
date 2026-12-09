// midware/agent_config_internal.h —— src/midware 内部私有头（agent_config TU 拆分辅助）
// Worker-7:ConfigStore 走 midware 适配层（类型 midware::ConfigStore）。
#pragma once

#include <string>
#include <vector>

#include "midware/_util/midware_storage.h"   // midware::ConfigStore（readWebviewBlockFromStore 形参）

namespace midware {

// ---- TU 私有：路径处理 helper ----
// 缓存进程内一次 DirU8() 调用的结果（midware::DirU8 内部 W 转换，多次调重复一次 UTF-8 转码）。
std::string cachedExeDir();
// 把路径统一为正斜杠 + 去尾部斜杠（便于比较/拼接）。
std::string normalizePath(std::string p);
// 路径按统一规范拼接（带或不带分隔符），结果做 normalizePath。
std::string joinPath(const std::string& a, const std::string& b);

// ---- TU 私有：解析 llmlog 目录（确保 create_directories 可达，失败回落到 LOCALAPPDATA / $XDG_DATA_HOME）----
std::string resolveLogDir(const std::string& cfgDir, const std::string& exeDir);

// ---- TU 私有：解析 webview.project_dir（weakly_canonical + create_directories + 失败回落）----
std::string resolveAndEnsureProjectDir(const std::string& cfgVal, const std::string& exeDir);

// ---- TU 私有：webview / mcp / llmlog.dir 配置块（仅 agent_config.cpp 与 support 共享）----
// 🔴 webview.* / mcp / llmlog.dir 全部从 **agent_config** 表读（ConfigStore cs(CfgTable::Agent)）；
//    base_config 表只归 ui_config.cpp 用（ui.* 键段）。
struct WebviewBlock {
    std::string project_dir;            // agent_config: webview.project_dir 原值（空由 AgentConfig 兜底）
    std::string project_scope;          // agent_config: webview.project_scope（默认 "shared"）
    bool        chat_stream = true;     // agent_config: webview.chat_stream
    int         history_max_turns = 50; // agent_config: webview.history_max_turns
    int         cdp_port = 9222;        // agent_config: webview.cdp_port（出厂默认 9222，见 config_defaults.h）
    bool        ws_events = true;       // agent_config: webview.ws_events（WS 事件通道，默认开）
    std::string ws_events_bind;         // agent_config: webview.ws_events_bind（空 → loadImpl 兜底 "127.0.0.1"）
    int         ws_buffer_frames = 2000;    // agent_config: webview.ws_buffer_frames（每会话环形缓冲条数上限）
    int         ws_buffer_bytes = 2097152;   // agent_config: webview.ws_buffer_bytes（每会话环形缓冲字节上限）
    int         ws_ping_interval_sec = 15;   // agent_config: webview.ws_ping_interval_sec（服务端心跳间隔）
    int         ws_idle_timeout_sec = 90;    // agent_config: webview.ws_idle_timeout_sec（连接空闲判死阈值）
    std::string llmlog_dir;             // agent_config: agent.llmlog.dir（空 → <exeDir>/logs 兜底）
    std::string mcp_server_cmd;         // agent_config: agent.mcp.server_cmd（空 = 不起 MCP）
    std::string mcp_server_scope;       // agent_config: agent.mcp.scope（默认 per_session）
};

// 从已 ensureSchema 的 ConfigStore 读 webview/mcp/llmlog.dir 段。
WebviewBlock readWebviewBlockFromStore(const midware::ConfigStore& cs);

// ---- TU 私有：sid → 前 8 位后缀（短 sid 整个用；空 sid 用 "default"）。仅消费方 AgentConfig::logPathsFor 用。
std::string sid8(const std::string& sid);

} // namespace midware

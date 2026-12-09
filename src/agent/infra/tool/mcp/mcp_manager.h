// tool/mcp/mcp_manager.h —— McpManager(MCP 客户端底层 + per-session 路由)
// per-session:每个 session 自己的 MCPClient 副本,状态串隔离。
// midware 装配期:startSession(sid, cmd) → listTools(sid) → 给 ToolsManager addToSession。
#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/tool_def.h"

namespace agent { class MCPClient; }  // forward decl,完整类型在 tool/mcp/mcp_client.h

namespace agent::infra {

class McpManager {
public:
    McpManager() = default;
    ~McpManager();
    McpManager(const McpManager&) = delete;
    McpManager& operator=(const McpManager&) = delete;

    static McpManager& instance();

    // ---- per-session MCP 生命周期 ----
    // 启动一个 session 的 MCP 客户端:spawn 子进程 + initialize 握手。
    // 返回 true=成功("on"),false=失败;失败时 *err 填 reason,status() 返回 "failed"。
    // 重复 startSession 同一 sid = no-op(返回现有状态)。
    bool startSession(const std::string& sid, const std::string& cmd, std::string* err);
    // 终止并销毁一个 session 的 MCP 客户端(析构前/BackgroundTeardown 调)。
    void stopSession(const std::string& sid);
    // 取 session 工具列表(MCP server 端 tools/list 结果,转 ToolDef)。
    std::vector<ToolDef> listTools(const std::string& sid, std::string* err);
    // 三态: "on" / "off"(未启动) / "failed"(启动失败)。
    std::string status(const std::string& sid) const;

    // ---- 旧 API(保持兼容,ctx 路由到 session_id)----
    bool startServer(const AgentContext& ctx, const std::string& cmd, std::string* err);
    void stopServer(const AgentContext& ctx);
    std::string callTool(const AgentContext& ctx,
                         const std::string& server_name,
                         const std::string& tool_name,
                         const std::string& args_json,
                         std::string* err);
    std::vector<ToolDef> listTools(const AgentContext& ctx,
                                   const std::string& server_name,
                                   std::string* err);

private:
    struct SessionEntry {
        std::shared_ptr<agent::MCPClient> client;
        std::string cmd;        // spawn 命令(失败时记下来,供 status="failed" 输出)
        std::string state;      // "on" / "off" / "failed"
    };

    mutable std::mutex mu_;
    std::unordered_map<std::string, SessionEntry> sessions_;
};

}  // namespace agent::infra

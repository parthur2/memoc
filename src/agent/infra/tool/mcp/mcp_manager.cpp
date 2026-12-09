// tool/mcp/mcp_manager.cpp —— McpManager per-session 实现
#include "infra/tool/mcp/mcp_manager.h"

#include "infra/tool/mcp/mcp_client.h"  // 完整类型:agent::MCPClient

namespace agent::infra {

McpManager::~McpManager() {
    std::lock_guard<std::mutex> g(mu_);
    for (auto& kv : sessions_) {
        if (kv.second.client) {
            try { kv.second.client->stop(); } catch (...) {}
        }
    }
}

McpManager& McpManager::instance() {
    static McpManager s;
    return s;
}

bool McpManager::startSession(const std::string& sid, const std::string& cmd, std::string* err) {
    if (sid.empty()) {
        if (err) *err = "session id empty";
        return false;
    }
    std::lock_guard<std::mutex> g(mu_);
    auto& e = sessions_[sid];
    // 重复 start = no-op
    if (e.state == "on" && e.client && e.client->running()) return true;
    e.client = std::make_shared<agent::MCPClient>(cmd);
    e.cmd = cmd;
    if (!e.client->start()) {
        e.state = "failed";
        if (err) *err = "MCPClient::start failed: " + cmd;
        return false;
    }
    e.state = "on";
    return true;
}

void McpManager::stopSession(const std::string& sid) {
    std::lock_guard<std::mutex> g(mu_);
    auto it = sessions_.find(sid);
    if (it == sessions_.end()) return;
    if (it->second.client) {
        try { it->second.client->stop(); } catch (...) {}
    }
    sessions_.erase(it);
}

std::vector<ToolDef> McpManager::listTools(const std::string& sid, std::string* err) {
    std::lock_guard<std::mutex> g(mu_);
    auto it = sessions_.find(sid);
    if (it == sessions_.end() || !it->second.client || it->second.state != "on") {
        if (err) *err = "session not running: " + sid;
        return {};
    }
    auto infos = it->second.client->listTools();
    std::vector<ToolDef> out;
    out.reserve(infos.size());
    for (const auto& i : infos) {
        out.push_back({i.name, i.description, i.input_schema});
    }
    return out;
}

std::string McpManager::status(const std::string& sid) const {
    std::lock_guard<std::mutex> g(mu_);
    auto it = sessions_.find(sid);
    if (it == sessions_.end()) return "off";
    return it->second.state;
}

bool McpManager::startServer(const AgentContext& ctx, const std::string& cmd, std::string* err) {
    const std::string sid = !ctx.session_id.empty() ? ctx.session_id
                                                    : std::to_string(ctx.conversation_id);
    return startSession(sid, cmd, err);
}

void McpManager::stopServer(const AgentContext& ctx) {
    const std::string sid = !ctx.session_id.empty() ? ctx.session_id
                                                    : std::to_string(ctx.conversation_id);
    stopSession(sid);
}

std::string McpManager::callTool(const AgentContext& ctx,
                                 const std::string& /*server_name*/,
                                 const std::string& tool_name,
                                 const std::string& args_json,
                                 std::string* err) {
    const std::string sid = !ctx.session_id.empty() ? ctx.session_id
                                                    : std::to_string(ctx.conversation_id);
    std::lock_guard<std::mutex> g(mu_);
    auto it = sessions_.find(sid);
    if (it == sessions_.end() || !it->second.client || it->second.state != "on") {
        if (err) *err = "session not running: " + sid;
        return {};
    }
    auto r = it->second.client->callTool(tool_name, args_json);
    if (!r.ok) {
        if (err) *err = r.error;
        return {};
    }
    return r.text;
}

std::vector<ToolDef> McpManager::listTools(const AgentContext& ctx,
                                            const std::string& /*server_name*/,
                                            std::string* err) {
    const std::string sid = !ctx.session_id.empty() ? ctx.session_id
                                                    : std::to_string(ctx.conversation_id);
    return listTools(sid, err);
}

}  // namespace agent::infra

// tool/toolsmanager/tools_manager.cpp —— ToolsManager 实现：per-session 工具集 + 按名分发的调用协调器。
// manager 不含任何工具的业务实现：内置工具在 tool/builtin/<工具名>/ 里自注册，调用按名查表转发。
#include "infra/tool/toolsmanager/tools_manager.h"

#include "infra/entity/defaults.h"
#include "infra/tool/builtin/proc/proc.h"
#include "infra/tool/mcp/mcp_manager.h"
#include "infra/tool/toolsmanager/tool_args.h"

#include "../../../../utils/support/json_mini.h"

#include <algorithm>
#include <chrono>
#include <string>

namespace agent::infra {

namespace {

// 入口归一：按工具自己的 schema 把「数字字符串 / 布尔字符串」转成对应类型。
// 参数：name/schema_json/args_json = 工具名 + 该工具的 schema + 模型给的参数；
//       out = 归一后的工具调用（参数 JSON 已重写）；err = 失败原因。返回：true = 可用。
bool normalizeToolArgs(const std::string& name, const std::string& schema_json,
                       const std::string& args_json, ToolCall* out, std::string* err) {
    json_mini::Value args;
    try {
        args = json_mini::parse(args_json.empty() ? "{}" : args_json);
    } catch (...) {
        return true;
    }
    const std::string nerr = tool_args::normalizeNumericArgs(name, schema_json, &args);
    if (!nerr.empty()) {
        if (err) *err = nerr;
        return false;
    }
    const std::string berr = tool_args::normalizeBooleanArgs(name, schema_json, &args);
    if (!berr.empty()) {
        if (err) *err = berr;
        return false;
    }
    out->arguments_json = json_mini::dump(args);
    return true;
}

// MCP 工具转发：服务端 name 原样透传；没有 MCP session ⇒ 返回 false（交回调用方兜底）。
bool callViaMcp(const AgentContext& ctx, const ToolCall& tc, ToolResult* out) {
    const std::string sid = !ctx.session_id.empty() ? ctx.session_id
                                                    : std::to_string(ctx.conversation_id);
    if (McpManager::instance().status(sid) != "on") return false;
    std::string err;
    const std::string text = McpManager::instance().callTool(ctx, "", tc.name, tc.arguments_json, &err);
    if (!err.empty() && text.empty()) {
        out->ok = false;
        out->error = err;
        return true;
    }
    out->ok = true;
    out->output = text;
    return true;
}

}  // namespace

// 进程级 builtin 工具基线（公共真源，midware 装配期也用它）。
std::vector<ToolDef> builtinToolBaseline() {
    std::vector<ToolDef> out;
    for (const tool_registry::Entry& e : tool_registry::all()) out.push_back(e.def);
    return out;
}

// 进程级基线里按名字查工具定义（历史路径没有 session 上下文时用）。
bool findBuiltinToolDef(const std::string& name, ToolDef* out) {
    if (!out) return false;
    tool_registry::Entry e;
    if (!tool_registry::find(name, &e)) return false;
    *out = e.def;
    return true;
}

ToolsManager& ToolsManager::instance() {
    static ToolsManager s;
    return s;
}

// 按白名单过滤工具清单(空 = 全部允许)；按原顺序返回命中项。
std::vector<ToolDef> ToolsManager::filterByAllowed(const std::vector<ToolDef>& tools,
                                                    const std::vector<std::string>& allowed) {
    if (allowed.empty()) return tools;
    std::vector<ToolDef> out;
    out.reserve(tools.size());
    for (const auto& t : tools) {
        if (std::find(allowed.begin(), allowed.end(), t.name) != allowed.end()) out.push_back(t);
    }
    return out;
}

void ToolsManager::setBaseline(const std::string& sid, std::vector<ToolDef> tools,
                               const std::vector<std::string>& allowed) {
    std::lock_guard<std::mutex> g(mu_);
    session_tools_[sid] = filterByAllowed(tools, allowed);
    session_allowed_[sid] = allowed;
}

void ToolsManager::addToSession(const std::string& sid, const ToolDef& tool) {
    std::lock_guard<std::mutex> g(mu_);
    auto& v = session_tools_[sid];
    auto it = std::find_if(v.begin(), v.end(),
        [&](const ToolDef& t) { return t.name == tool.name; });
    if (it != v.end()) *it = tool;
    else v.push_back(tool);
}

void ToolsManager::removeFromSession(const std::string& sid, const std::string& name) {
    std::lock_guard<std::mutex> g(mu_);
    auto it = session_tools_.find(sid);
    if (it == session_tools_.end()) return;
    auto& v = it->second;
    v.erase(std::remove_if(v.begin(), v.end(),
        [&](const ToolDef& t) { return t.name == name; }), v.end());
}

std::vector<ToolDef> ToolsManager::listForSession(const std::string& sid,
                                                  const std::vector<std::string>& allowed,
                                                  std::string* err) const {
    std::lock_guard<std::mutex> g(mu_);
    auto it = session_tools_.find(sid);
    if (it == session_tools_.end()) {
        // 🔴 会话没装配 ⇒ **不退回未过滤的 builtin 基线**（那会绕过 allowed_tools 白名单）。
        if (err) *err = "session tools not initialized";
        return {};
    }
    if (it->second.empty() && err) *err = "session tools empty";
    // 白名单：调用方给了就用它，没给就用本会话记下的那份（都空 = 全部允许）。
    const std::vector<std::string>* wl = &allowed;
    if (wl->empty()) {
        auto w = session_allowed_.find(sid);
        if (w != session_allowed_.end()) wl = &w->second;
    }
    return filterByAllowed(it->second, *wl);
}

void ToolsManager::clearSession(const std::string& sid) {
    std::lock_guard<std::mutex> g(mu_);
    session_tools_.erase(sid);
    session_allowed_.erase(sid);
}

void ToolsManager::addBuiltinTool(const ToolDef& tool) {
    tool_registry::upsert(tool, nullptr);
}

void ToolsManager::registerExecutor(const std::string& name, ToolExecutor fn) {
    tool_registry::upsert(ToolDef{name, "", "", "", "", false}, fn);
}

bool ToolsManager::findExecutor(const std::string& name, ToolExecutor* fn) const {
    tool_registry::Entry e;
    if (!tool_registry::find(name, &e) || !e.exec) return false;
    if (fn) *fn = e.exec;
    return true;
}

ToolResult ToolsManager::call(const AgentContext& ctx, const std::string& tool_name,
                              const ToolCall& tc) {
    ToolResult r;
    const auto t0 = std::chrono::steady_clock::now();
    ToolCall norm = tc;
    std::string nerr;
    if (!normalizeToolArgs(tool_name, schemaOf(ctx, tool_name), tc.arguments_json, &norm, &nerr)) {
        r.ok = false;
        r.error = nerr;
        return r;
    }
    tool_registry::Entry entry;
    if (tool_registry::find(tool_name, &entry) && entry.exec) {
        if (entry.builtin || sessionHasTool(ctx, tool_name)) {
            r = entry.exec(ctx, norm);
            const auto t1 = std::chrono::steady_clock::now();
            r.duration_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
            return r;
        }
    }
    if (callViaMcp(ctx, norm, &r)) return r;
    r.ok = false;
    r.error = "unknown builtin: " + tool_name;
    return r;
}

ToolResult ToolsManager::call(const AgentContext& ctx, const std::string& tool_name,
                              const std::string& args_json) {
    ToolCall tc;
    tc.name = tool_name;
    tc.arguments_json = args_json;
    return call(ctx, tool_name, tc);
}

ToolResult ToolsManager::execute(const AgentContext& ctx, const ToolCall& tc) {
    std::string err;
    const std::string sid = !ctx.session_id.empty() ? ctx.session_id
                                                    : std::to_string(ctx.conversation_id);
    const std::vector<ToolDef> tools = listForSession(sid, {}, &err);
    bool found = false;
    for (const auto& t : tools) {
        if (t.name == tc.name) { found = true; break; }
    }
    if (!found && !err.empty()) {
        ToolResult r;
        r.ok = false;
        r.error = "tool not in session: " + tc.name;
        return r;
    }
    return call(ctx, tc.name, tc);
}

// 这个工具的参数 schema：注册表优先（内置 + 产品层），没有就取会话里的（MCP 工具）。
std::string ToolsManager::schemaOf(const AgentContext& ctx, const std::string& name) const {
    tool_registry::Entry entry;
    if (tool_registry::find(name, &entry) && !entry.def.parameters_json.empty()) {
        return entry.def.parameters_json;
    }
    const std::string sid = !ctx.session_id.empty() ? ctx.session_id
                                                    : std::to_string(ctx.conversation_id);
    for (const ToolDef& t : listForSession(sid, {}, nullptr)) {
        if (t.name == name) return t.parameters_json;
    }
    return std::string();
}

// 该工具是否属于本会话的工具集（产品层注册的工具必须命中才允许执行）。
bool ToolsManager::sessionHasTool(const AgentContext& ctx, const std::string& name) const {
    const std::string sid = !ctx.session_id.empty() ? ctx.session_id
                                                    : std::to_string(ctx.conversation_id);
    const std::vector<ToolDef> tools = listForSession(sid, {}, nullptr);
    for (const ToolDef& t : tools) {
        if (t.name == name) return true;
    }
    return false;
}

std::vector<ToolDef> ToolsManager::listAll(const AgentContext& ctx, std::string* err) {
    const std::string key = !ctx.session_id.empty()
                                ? ctx.session_id
                                : std::to_string(ctx.conversation_id);
    return listForSession(key, {}, err);
}

// 当前会话仍在运行的子程序列表(供 prompt 的 processlist_block 渲染)。
std::vector<ProcInfo> ToolsManager::listProcesses(const std::string& sid) {
    if (!builtin::proc::enabled()) return {};
    return builtin::proc::collectRunning(sid);
}

}  // namespace agent::infra

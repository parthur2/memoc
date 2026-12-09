// tool/toolsmanager/tools_manager.h —— ToolsManager：per-session 工具集的持有者 + 调用协调器。
// 协调范围 = 全部工具：内置工具（builtin/，注册在 tool_registry）与 MCP 工具（mcp/，会话级注入）。
// manager 不含任何工具的业务实现：调用一律按工具名查注册表后转发。
#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/proc_info.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"  // ToolResult 现在放 entity 层(保持向后兼容 include)
#include "infra/tool/toolsmanager/tool_registry.h"

namespace agent::infra {

// 扩展工具执行器签名:产品层实现的工具(如子 Agent 调度工具)注册到 ToolsManager,
// infra 层只按工具名转发,不认识业务语义(infra 不允许反向依赖 product)。
using ToolExecutor = tool_registry::Executor;

// 进程级 builtin 工具基线（唯一真源）。
// ToolsManager 的 fallback 与 midware 装配期的 sharedToolBaseline 共用这一份，
// 避免两处各写一份工具清单导致描述/白名单漂移。
std::vector<ToolDef> builtinToolBaseline();

// 进程级基线里按名字查工具定义（历史路径没有 session 上下文时用）。
// 参数：name = 工具名；out = 命中时的定义（未命中不改）。
// 返回：命中返回 true。
bool findBuiltinToolDef(const std::string& name, ToolDef* out);

class ToolsManager {
public:
    ToolsManager() = default;
    ~ToolsManager() = default;
    ToolsManager(const ToolsManager&) = delete;
    ToolsManager& operator=(const ToolsManager&) = delete;

    static ToolsManager& instance();

    // ---- per-session 工具集 API ----
    // 覆写 session 全部工具(装配期调用)：按白名单过滤后存下，并记下该白名单。
    // 参数：sid = 会话号；tools = 候选工具(进程级基线)；allowed = 白名单(空 = 全部允许)。
    void setBaseline(const std::string& sid, std::vector<ToolDef> tools,
                     const std::vector<std::string>& allowed);
    // 单个注入(MCP 工具按 listTools 逐个 add；读侧按本会话白名单过滤)。
    void addToSession(const std::string& sid, const ToolDef& tool);
    // 单个移除(模型换了 / 工具下线)。
    void removeFromSession(const std::string& sid, const std::string& name);
    // 取 session 工具列表(供 Prompt.build / Round 注入 LLM)。
    // 参数：sid = 会话号；allowed = 白名单(空 = 用本会话记下的白名单)；err = 失败原因。
    std::vector<ToolDef> listForSession(const std::string& sid,
                                        const std::vector<std::string>& allowed,
                                        std::string* err) const;
    // session 销毁时调(BackgroundTeardown / Session 析构前)。
    void clearSession(const std::string& sid);

    // ---- 白名单(唯一收口入口) ----
    // 按白名单过滤工具清单(空 = 全部允许)；按原顺序返回命中项。
    static std::vector<ToolDef> filterByAllowed(const std::vector<ToolDef>& tools,
                                                const std::vector<std::string>& allowed);

    // ---- 进程级 builtin 工具基线 ----
    // 往进程级 builtin 基线追加一个工具(产品层注册调度工具用);同名替换;线程安全。
    // 追加后 builtinToolBaseline() 与 midware 的 sharedToolBaseline() 自动生效。
    static void addBuiltinTool(const ToolDef& tool);

    // ---- 扩展工具执行器(产品层实现,infra 只按名字转发)----
    // 注册(同名替换);线程安全。
    void registerExecutor(const std::string& name, ToolExecutor fn);
    // 查;找不到返回 false。
    bool findExecutor(const std::string& name, ToolExecutor* fn) const;

    // ---- 调用协调(全部工具走这里)----
    // 按工具名调用：先查进程级注册表(内置工具)→ 命中即执行；未命中则按 MCP 工具转发。
    // 参数：ctx = 会话上下文；tool_name = 工具名；tc = 工具调用。
    ToolResult call(const AgentContext& ctx, const std::string& tool_name, const ToolCall& tc);
    // 同上，但直接给参数 JSON（内部补成一次调用）。
    ToolResult call(const AgentContext& ctx, const std::string& tool_name,
                    const std::string& args_json);
    // 取一个工具的调用句柄：manager->tool("file_edit")(ctx, tc)。
    class Handle {
    public:
        Handle(ToolsManager* mgr, std::string name) : mgr_(mgr), name_(std::move(name)) {}
        ToolResult operator()(const AgentContext& ctx, const ToolCall& tc) const {
            return mgr_->call(ctx, name_, tc);
        }
        ToolResult operator()(const AgentContext& ctx, const std::string& args_json) const {
            return mgr_->call(ctx, name_, args_json);
        }

    private:
        ToolsManager* mgr_;
        std::string name_;
    };
    Handle tool(const std::string& name) { return Handle(this, name); }

    // ---- 旧 API(保持兼容,通过 ctx.conversation_id 路由)----
    ToolResult execute(const AgentContext& ctx, const ToolCall& tc);
    std::vector<ToolDef> listAll(const AgentContext& ctx, std::string* err);

    // 当前会话(sid)仍在运行的子程序列表(供 prompt 的 processlist_block 渲染)。
    std::vector<ProcInfo> listProcesses(const std::string& sid);

private:
    // 该工具是否属于本会话的工具集（产品层注册的工具必须命中才允许执行）。
    bool sessionHasTool(const AgentContext& ctx, const std::string& name) const;
    // 这个工具的参数 schema：注册表优先（内置 + 产品层），没有就取会话里的（MCP 工具）。
    std::string schemaOf(const AgentContext& ctx, const std::string& name) const;

    mutable std::mutex mu_;
    // session_id -> 工具列表(baseline 已合并)
    std::unordered_map<std::string, std::vector<ToolDef>> session_tools_;
    // session_id -> 该会话的白名单(读侧再过滤一次；空 = 全部允许)
    std::unordered_map<std::string, std::vector<std::string>> session_allowed_;
};

}  // namespace agent::infra

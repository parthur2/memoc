// midware.h — html ↔ C++ 通信中间件（CEF JS Bridge）
// 职责：render 进程注入 cppBridge；browser 进程处理 js_bridge 消息并分发执行；
// 桥接逻辑全部在此，窗口层（webview_window.cpp）只负责窗口/玻璃。
#pragma once
#include "include/cef_app.h"
#include "include/cef_client.h"
#include "include/cef_frame.h"
#include "include/cef_render_process_handler.h"
#include "include/cef_v8.h"
#include <string>
#include <memory>
#include <unordered_map>
#include <vector>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <atomic>

// 新架构头
#include "../../agent/infra/entity/context.h"           // AgentContext
#include "../../agent/infra/entity/llm_config.h"        // LLMConfig
#include "../../agent/infra/entity/log_paths.h"         // AgentLogPaths
#include "../../agent/infra/entity/tool_def.h"          // ToolDef
#include "../../agent/infra/tool/toolsmanager/tools_manager.h"       // ToolsManager(per-session)
#include "../../agent/infra/tool/mcp/mcp_manager.h"          // McpManager(per-session)
#include "../../agent/product/session/session.h"        // Session(per-chat session)
#include "../../agent/product/event/agent_event.h"      // AgentEvent
#include "../../agent/product/event/agent_event_bus.h"  // AgentEventBus
#include "../chat/chat_turns.h"                         // midware::ChatTurn

namespace midware {

// 日志：追加写 <exeDir>cef_app.log
void Log(const char* fmt, ...);
// 错误日志：追加写 <exeDir>logs\error.log（带本地时间戳）
void WriteErrorLog(const char* fmt, ...);

// JSON 工具
std::string JsonEscape(const std::string& s);
std::string JsonGet(const std::string& j, const std::string& key);

// 平台路径统一为 UTF-8 string（Windows 由 wstring 转码，Linux 直用）
std::string DirU8();

// ==================== Session Registry（单进程多 session）====================
// SessionEntry —— 一个 session 的元数据 + 事件流累加器。
// 新架构:planner/tools/mcp 句柄不再放这里(由 agent::product::Session / agent::infra::ToolsManager
// / agent::infra::McpManager 持有,midware 通过 Agent 注册表拿)。
struct SessionEntry {
    std::string session_id;     // 唯一标识；前端生成时拼 "<window_id>_<local>"
    std::string registry_sid;   // Agent::createSession key;默认=session_id
    std::vector<ChatTurn> history;
    std::string pending_task;                          // 当前在飞 user 文本
    std::string current_task;                          // 与 pending_task 同义(list_sessions 兼容读)
    long long started_at_ms = 0;
    int window_id = 0;
    int req_id = 0;
    // 取消标志：CEF 线程写（chat_cancel）、run 线程读（收口判定）⇒ 必须原子。
    std::atomic<bool> cancelled{false};

    // 本会话「有一轮在飞」标志：起轮时**同步**置位、收口时清零（midware 级，不等 agent 线程）。
    // 🔴 为什么不能只看 agent 的 Session::isRunning()：那是 run 线程起来后才置位的 ⇒
    //    「起轮决定」与「状态可见」之间有个窗口 ⇒ 队列续跑可能被判成不忙 ⇒ 同一个队首被起两轮；
    //    前端对账也可能看不到后端刚起的那一轮 ⇒ 接管不到。
    std::atomic<bool> round_active{false};

    // 本会话最近一次收口**是不是失败**（LLM 调用失败等）。
    // 🔴 队列消费的闸门：上次收口失败 ⇒ 当前任务没做完 ⇒ 排队消息不许抢占
    //    （等这次任务真正做完再消费）。成功收口时清零。
    std::atomic<bool> last_run_failed{false};

    // MCP 启动结果('on' / 'off' / 'failed'),chat_start 回包带
    std::string mcp_status = "off";

    // 数据库 id
    long long db_project_id = -1;
    long long db_session_id = 0;

    // 事件流累加器(done 收口落库用)
    std::string assistant_stream_text;       // TextDelta 累积(末轮正文)
    std::string latest_tasksteps_text;       // 工具步骤累积(供 tasksteps 落库)
    // 交接文本：失败收口时回填给用户的进度说明（优先压缩摘要）。
    std::string handoff_text;                // 空 = 没有可用交接信息

    // 对话页「模型下拉」
    // 🔴 model_mid = 模型行主键（registry.db models.mid，自增）—— 模型唯一标识。
    //    model_in_use / model_resolved 是**模型名字符串**（发给 LLM 的那个名字），不是标识。
    long long model_mid = 0;                    // 前端选中的模型行主键（0 = 用全局默认）
    std::string model_in_use;                   // 已灌进 Session ctx 的模型名
    std::string model_resolved;                 // 解析后的真实模型名

    // vision：本轮要下发的图片（绝对路径；装配期解析成 data URI 后进 ctx.images）。
    std::vector<std::string> pending_images;
    // 图片没下发时的说明（模型不支持视觉 / 读取失败）—— 并进本轮 task 文本，别让界面说谎。
    std::string images_note;

    // 消息队列（会话级待发用户消息）：本轮消费掉的队列行 id + 并入本轮的插入信息。
    std::vector<long long> queue_ids;      // 本轮消费的队列行（run 起来后删掉 ⇒ 不再出现在列表）
    std::string insert_msg;                // 用户「插入」的补充信息（并入上下文 + 落 roundlist.insert_msg）

    // 本会话最近一次起轮用的 CEF frame：后端自动续跑（队列消费）沿用它 ⇒ 同一窗口继续推事件。
    // WS 事件通道下用不到（事件走 publishEvent，不需要 frame）。
    CefRefPtr<CefFrame> last_frame;

    // 下一轮优先消费的队列行 id（用户「停止&插入」指定）；0 = 按 FIFO 队首。
    // 🔴 队列调度归后端 ⇒ 优先级也归后端（前端只提交意图，不自己消费队列）。
    long long priority_queue_id = 0;

    // LLM 交换计数累加(messagelist.usage_tokens/performtk 的数据源)
    long long acc_usage_tokens = 0;
    long long acc_completion_tokens = 0;
    long long acc_latency_ms = 0;

    // chat_start 透传的「本会话所属项目」
    long long chat_project_id = -1;
};

// 关窗/主动 destroy 时 cancel + reset 由后台线程处理。
// 入队 registry_sid + db ids,后台线程调 Agent::instance().destroySession(sid) + markClosed。
class BackgroundTeardown {
public:
    static BackgroundTeardown& instance();
    void enqueue(std::shared_ptr<SessionEntry> entry);
    void shutdown();
    size_t pending() const;
private:
    BackgroundTeardown();
    ~BackgroundTeardown();
    BackgroundTeardown(const BackgroundTeardown&) = delete;
    BackgroundTeardown& operator=(const BackgroundTeardown&) = delete;

    struct Item {
        std::string registry_sid;
        long long db_project_id = -1;
        long long db_session_id = 0;
    };

    void workerLoop();

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Item> queue_;
    std::thread worker_;
    bool stop_ = false;
};

// 全局单例：按 sessionId 存 SessionEntry。所有 js_bridge 命令按 sessionId 路由。
class SessionRegistry {
public:
    static SessionRegistry& instance();

    // 创建一个 session；返回新 sessionId。
    // 若 sessionId 已存在则直接返回已有 entry 的 sessionId（幂等）。
    std::string createSession(const std::string& session_id);

    // 取一个 session；找不到返回 nullptr。
    std::shared_ptr<SessionEntry> getSession(const std::string& session_id);

    // 销毁一个 session；返回是否真的删了一条。
    bool destroySession(const std::string& session_id);

    // 列出所有 session 的 sessionId（顺序：started_at 升序）。
    std::vector<std::shared_ptr<SessionEntry>> listSessions();

    // 按 window_id 批量清理（OnBeforeClose 兜底用）：同时匹配 entry->window_id
    // 与 session_id 前缀 "<window_id>_"，覆盖显式关联与前端自拼前缀两种协议。
    int destroyByWindow(int window_id);

    // 给已存在的 session 补打 window_id 标签；window_id 为 0 = 不更新。
    void setSessionWindow(const std::string& session_id, int window_id);

    // 同步触发:把 entry 的 Session 注销 + 落 markClosed。
    // 新架构:agent::product::Agent::instance().destroySession(sid) 内部 cancel + 析构。
    static void TeardownEntry(const std::shared_ptr<SessionEntry>& e);

private:
    SessionRegistry() = default;
    std::unordered_map<std::string, std::shared_ptr<SessionEntry>> sessions_;
};

// ==================== browser↔window_id 镜像表 ====================
// render 进程侧保存 cef_route_init 推来的映射，供 OnContextCreated 反查注入 window.__windowId。
// 下列接口分别做写入/覆盖、查询（未找到返回 0）、清除（OnBeforeClose 时调）。
void ProcClient_RegisterWindow(int browser_id, int window_id);
int  ProcClient_GetWindowId(int browser_id);
void ProcClient_UnregisterWindow(int browser_id);
// 返回当前所有 (browser_id, window_id) 映射（debug / list 用）
std::vector<std::pair<int,int>> ProcClient_ListWindows();

// render 进程侧应用：注入 cppBridge + 命令行处理（Linux 软件渲染开关）
class RenderApp : public CefApp {
public:
    RenderApp();
    virtual void OnBeforeCommandLineProcessing(const CefString& process_type,
        CefRefPtr<CefCommandLine> command_line) override;
    virtual CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override;
    IMPLEMENT_REFCOUNTING(RenderApp);
private:
    CefRefPtr<CefRenderProcessHandler> rh_;
};

// browser 进程侧 client 基类：处理 js_bridge 命令分发（get_status / exec / 长驻 / get_proc_tree 等）
class BridgeClient : public CefClient {
public:
    virtual bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
        CefRefPtr<CefFrame> frame, CefProcessId source_process,
        CefRefPtr<CefProcessMessage> message) override;
    IMPLEMENT_REFCOUNTING(BridgeClient);
};

} // namespace midware

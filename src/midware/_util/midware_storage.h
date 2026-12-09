// midware/_util/midware_storage.h —— midware 端存储适配层
// 目的:把 midware 端 TU 的 `midware::Store` / `midware::ConfigStore` 调用内部路由到
//      bridge facade(`agent::storage::Storage::instance()`),midware 不直连 storage / db 层。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "storage/db/db_manager.h"     // agent::storage::db::DbManager
#include "storage/model/manager/model_manager.h"  // model::ModelManager
#include "storage/model/read_model/log_read_model.h"  // SessionLogRow 真源（跨表日志流读模型）
#include "storage/product/bridge/facade/storage.h"   // agent::storage::Storage
#include "utils/support/settings.h"   // agent::AgentSettings / agent::ModelDef

#include "midware/_util/midware_session_tree.h"   // 会话树（Z2「日志」页层级视图）行类型

namespace midware {

// =====================================================================
// 1. 行类型(midware 业务方使用的形状;由 Store 内部从新 entity 翻译)
// =====================================================================

struct WorkspaceRow {
    long long   workspace_id = 0;
    std::string name;
    int         sort_order = 0;
    long long   created_at = 0;
    long long   last_open_at = 0;
};

struct ProjectRow {
    long long   project_id = 0;
    long long   workspace_id = 1;       // = schema::kDefaultWorkspaceId
    std::string path;
    std::string path_key;
    std::string display_name;
    std::string root_dir;
    int         session_count = 0;
    long long   created_at = 0;
    long long   last_open_at = 0;
    long long   last_session_at = 0;
    bool        missing = false;
};

struct ProviderRow {
    long long   id = 0;
    std::string name, display_name, icon;
    std::string api_type = "openai", base_url, api_key;
    std::string api_format = "chat_completions";
    int         status = 1, sort_order = 0;
    std::string extra = "{}";
    long long   created_at = 0, updated_at = 0;
};

struct EndpointRow {
    long long   id = 0, provider_id = 0;
    std::string path, label, api_type = "openai";
    int         is_default = 0, status = 1, sort_order = 0;
};

struct ModelRow {
    // 🔴 mid = 模型行主键（registry.db models.mid，自增）—— 全仓「模型唯一标识」。
    //    model_id 是**字符串模型名**（发给 LLM 用），与 mid 不可混。
    long long   mid = 0, provider_id = 0;
    std::string model_id, display_name;
    std::string model_type = "text";
    int         is_default = 0, status = 1;
    long long   context_window = 0, max_output = 0;
    std::string pricing = "{}", extra = "{}";
    int         sort_order = 0;
    long long   created_at = 0, updated_at = 0;
};

struct SessionRow {
    long long   session_id = 0;
    std::string conversation_id;
    long long   project_id = 0;
    std::string title;
    bool        title_locked = false;
    long long   agent_id = 0;   ///< 所属 Agent（registry.db.agentlist.agent_id；0 = 未指定）
    std::string cwd;
    std::string state;
    int         exit_code = 0;
    bool        has_exit_code = false;
    long long   round_count = 0;
    long long   created_at = 0;
    long long   updated_at = 0;
    long long   closed_at = 0;
    long long   window_id = 0;
    std::string mcp_status;
    long long   parent_id = 0;
    int         conv_status = 0;
    std::string config;      // conversationlist.config 原始 JSON
};

struct MessageRow {
    long long   session_id = 0;
    std::string conversation_id;
    long long   project_id = 0;
    long long   round_id = 0;
    std::string role;
    std::string content;
    long long   created_at = 0;
    std::string status;
    long long   message_row_id = 0;
};

// 队列表行（messagequeuelist）：会话里**待发**的用户消息。
// mid = registry.db models.mid（模型行自增主键）；msgflag 0=普通排队 / 1=插入模式。
struct QueueRow {
    long long   id = 0;
    long long   project_id = 0;
    long long   conv_id = 0;      // = conversationlist.id（会话行号）
    long long   mid = 0;
    int         msgtype = 1;      // 1=用户对话级专用
    int         msgflag = 0;      // 0=普通排队待发 / 1=插入模式
    std::string message;
    long long   created_at = 0;   // createts
    long long   last_update = 0;  // lastupdate
    long long   sort = 0;         // 会话内入队顺序（不插队）
};

struct RoundRow {
    long long   round_id = 0;
    std::string conversation_id;
    long long   project_id = 0;
    long long   message_id = 0;
    int         round_no = 0;
    std::string model_id;
    std::string system_msg;
    std::string user_msg;
    std::string think;
    std::string content;
    long long   created_at = 0;
    long long   lastupdate = 0;
    long long   usage_tokens = 0;
    double      performtk = 0.0;
};

// 一条 roundlist 行的「正文/思考」—— 历史回放还原实时气泡内容用。
// system_msg 保留：上层要靠它识别「旧版自动标题劫持」遗留轮（不是真实对话）。
struct RoundTextRow {
    long long   message_id = 0;   // roundlist.messageId（= messagelist.id）
    long long   round_id = 0;     // 会话累计轮号（会话内 roundlist 行序，1 起）
                                 // ⚠️ 不是 roundlist.id（项目内全局自增 PK，两者第 2 个会话起就错位）
    std::string system_msg;
    std::string think;
    std::string content;
    std::string usage;            // 本轮 token 用量明细 JSON 原文（roundlist.usage；空 = 该轮没落）
    std::string insert_msg;       // 用户「插入」的补充信息（roundlist.insert_msg；空 = 该轮无插入）
};

// 🔴 2026-10-25（B1a）：改为对 model 层读模型的类型别名 —— 真源 =
//   storage/model/read_model/log_read_model.h（跨表 UNION SQL 与行形状都在 model 层）。
//   保留 midware:: 前缀 ⇒ 调用方签名不变，但行类型从此只有一份。
using SessionLogRow = agent::storage::model::SessionLogRow;

struct ToolCallSpec {
    long long   message_id = 0;
    long long   round_id = 0;
    std::string tool_name;
    std::string input;          // JSON
    std::string output;
    long long   durations_ms = 0;
    std::string status = "done";
    std::string errormsg;
};

// 一条提示/事件日志行（registry.db.toast_log）。
// 🔴 前端 toast 已取消显示 ⇒ 所有提示文案改落这张表；渲染进程崩溃/恢复事件也落这里。
struct ToastLogRow {
    long long   id = 0;
    long long   ts = 0;
    std::string source;    // ui（前端 toast）/ render（渲染进程）/ cli
    std::string category;  // toast / render_crash / render_recover
    std::string level;     // info / warn / error
    std::string message;   // 提示正文（原样）
    std::string extra;     // 附加 JSON 文本
};

struct SessionSpec {
    long long   project_id = 0;
    std::string conversation_id;
    std::string title;
    long long   agent_id = 0;  ///< 所属 Agent（registry.db.agentlist.agent_id；0 = 未指定）
    std::string cwd;
    int         window_id = 0;
    std::string mcp_status = "off";
};

// =====================================================================
// 2. 枚举 / 配置
// =====================================================================

enum class DeleteWorkspaceStatus { Ok, DefaultWorkspace, NotFound, NotEmpty, Error };

struct RetentionConfig {
    int  keep_days = 30;     // closed_at 超 keep_days 的会话将清
    bool include_empty = true;
};

struct SweepReport {
    long long sessions_deleted = 0;
    long long messages_deleted = 0;
    long long rounds_deleted = 0;
    long long toolcalls_deleted = 0;
    long long oplogs_deleted = 0;
    long long projects_visited = 0;
    std::string error;
};

// CfgTable / CfgDiag —— 业务层使用的形状(由 ConfigStore 内部从新 entity 翻译)
struct CfgDiag {
    std::string source;        // "db: <registry.db 路径>"
    std::string present;       // dotted-key 形态("ui.session.scrolldelay")
    std::string fallback_used; // 取默认值时的原因
};

enum class CfgTable { Base, Agent };

// =====================================================================
// 3. 存储单例(门面)—— 暴露旧 Storage::instance() 的全部方法签名
// =====================================================================

class Store {
public:
    static Store& instance();

    // ---- 生命周期 ----
    bool        open(const std::string& root, std::string* err);
    // 幂等开库：库未开时按默认存储根打开。适配层职责——旧 API 调用方不感知谁开的库，
    // 且未开库时上层一访问 store 就是空指针解引用（0xC0000005）。
    bool        ensureOpen(std::string* err = nullptr);
    void        close();
    bool        ok() const;
    const std::string& root() const { return root_; }
    // 降级告警：建表部分失败但库仍可用时的说明（空 = 无降级）。
    const std::string& initWarn() const;

    // ---- 工作区(registry 库) ----
    long long   ensureWorkspace(std::string_view name, std::string* err);
    std::vector<WorkspaceRow> listWorkspaces();
    bool        renameWorkspace(long long workspace_id, std::string_view name, std::string* err);
    bool        touchWorkspace(long long workspace_id, std::string* err);
    DeleteWorkspaceStatus deleteWorkspace(long long workspace_id, long long* project_count,
                                          std::string* err);

    // ---- 项目(registry 库) ----
    long long   ensureProject(long long ws_id, const std::string& abs_path,
                              const std::string& display_name, std::string* err);
    bool        findProjectByPath(const std::string& path, ProjectRow* out, std::string* err);
    bool        getProject(long long pid, ProjectRow* out, std::string* err);
    std::vector<ProjectRow> listProjects(long long ws_id, std::string* err);
    bool        renameProject(long long pid, const std::string& name, std::string* err);
    bool        moveProject(long long pid, long long ws_id, std::string* err);
    bool        deleteProject(long long pid, std::string* err, bool warn = true);
    bool        markMissing(long long pid, bool missing, std::string* err);
    bool        touchProjectSession(long long pid, std::string* err);
    bool        syncSessionCount(long long pid, long long count, std::string* err);
    // 兼容:旧 storage_old API 形参是 std::nullptr_t(自动从 conversationlist 数),
    // midware 内部多处仍按 (pid, nullptr) 形态传;该重载自行统计本项目会话数。
    bool        syncSessionCount(long long pid, std::nullptr_t ignored, std::string* err = nullptr);
    struct ProjectStats {
        long long sessions = 0;
        long long messages = 0;
        long long bytes = 0;
    };
    ProjectStats projectStats(long long pid, std::string* err);

    // ---- providers/endpoints/models(registry 库) ----
    std::vector<ProviderRow> listProviders();
    std::vector<EndpointRow> listEndpoints(long long provider_id);
    std::vector<ModelRow>    listModels(long long provider_id);
    long long   saveProvider(ProviderRow* p, std::string* err);
    long long   saveEndpoint(EndpointRow* e, std::string* err);
    long long   saveModel(ModelRow* m, std::string* err);
    bool        updateProvider(ProviderRow* p, std::string* err);
    bool        updateEndpoint(EndpointRow* e, std::string* err);
    bool        updateModel(ModelRow* m, std::string* err);
    // 设为全局默认模型：清全库 is_default=1，再把本行置 1（全库仅 1 行为 1，ux_models_default 兜底）。
    bool        setModelDefault(long long mid, std::string* err);
    bool        deleteProvider(long long id, std::string* err);
    bool        deleteEndpoint(long long id, std::string* err);
    bool        deleteModel(long long mid, std::string* err);
    bool        providerById(long long id, ProviderRow* out);
    bool        endpointById(long long id, EndpointRow* out);
    bool        modelById(long long mid, ModelRow* out);
    long long   providerNameOwner(const std::string& name);
    ModelRow    resolveChatModel(long long provider_id, const std::string& model_id);

    // ---- base_config / agent_config(registry 库) ----
    bool        ensureSchema(std::string* err);
    // 5 个 typed 读(与旧 ConfigStore 等价)
    std::string getStr(CfgTable t, const std::string& keypath, const std::string& keyname,
                       const std::string& def, CfgDiag* diag = nullptr,
                       const char* label = nullptr);
    int         getInt(CfgTable t, const std::string& keypath, const std::string& keyname,
                       int def, CfgDiag* diag = nullptr, const char* label = nullptr);
    int         getIntClamped(CfgTable t, const std::string& keypath, const std::string& keyname,
                              int def, int lo, int hi, CfgDiag* diag = nullptr,
                              const char* label = nullptr);
    bool        getBool(CfgTable t, const std::string& keypath, const std::string& keyname,
                        bool def, CfgDiag* diag = nullptr, const char* label = nullptr);
    int         getEnum(CfgTable t, const std::string& keypath, const std::string& keyname,
                        int def, const std::vector<int>& allowed, CfgDiag* diag = nullptr,
                        const char* label = nullptr);
    // Worker-7 增:enum-as-string 形式(allowed 是字符串白名单,
    // 返回值是字符串字面量)。新 ConfigModel 没有 enum 字段,底层走 getStr + 校验。
    std::string getEnumStr(CfgTable t, const std::string& keypath, const std::string& keyname,
                           const std::string& def, const std::vector<std::string>& allowed,
                           CfgDiag* diag = nullptr, const char* label = nullptr);
    bool        getRaw(CfgTable t, const std::string& keypath, const std::string& keyname,
                       std::string* out, std::string* err);
    bool        setRaw(CfgTable t, const std::string& keypath, const std::string& keyname,
                       const std::string& val, const std::string& desc, std::string* err);
    std::vector<std::string> listPrefix(CfgTable t, const std::string& keypath_prefix);

    // ---- 会话(project 库) ----
    // 形参 sid 一律是 conversationlist.id(会话行 rowid,字符串形态);
    // 按业务 conversation_id 查用 findSessionByConversation。
    long long   createSession(const SessionSpec& spec, std::string* err);
    bool        renameSession(long long pid, const std::string& session_id,
                              const std::string& title, std::string* err);
    // 会话级联真删：会话行 + messagelist/roundlist/toolcalls/oplogs/subagentlist 的该会话行。
    bool        purgeSession(long long pid, const std::string& session_id, std::string* err);
    bool        getSession(long long pid, const std::string& session_id,
                           SessionRow* out, std::string* err);
    bool        findSessionByConversation(long long pid, const std::string& cid,
                                          SessionRow* out, std::string* err);
    // include_deleted=true 时连 is_delete=1 的历史软删会话一起列出（清空类操作用）。
    std::vector<SessionRow> listSessions(long long pid, std::string* err = nullptr,
                                         bool include_deleted = false);
    // 状态/编辑态:写 conversationlist.config JSON(读同源,见 SessionConfig)
    bool        setSessionState(long long pid, const std::string& session_id,
                                const std::string& state, std::string* err);
    bool        setSessionMcpStatus(long long pid, const std::string& session_id,
                                    const std::string& mcp, std::string* err);
    bool        setSessionComposer(long long pid, const std::string& session_id,
                                   const std::string& composer, std::string* err);
    bool        setSessionModelId(long long pid, const std::string& session_id,
                                  long long model_id, std::string* err);
    bool        sessionEditState(long long pid, const std::string& session_id,
                                 int state, std::string* err);
    bool        renameSessionIfEmpty(long long pid, const std::string& session_id,
                                     const std::string& title, std::string* err);
    bool        touchSession(long long pid, const std::string& session_id, std::string* err);
    // 写 conversationlist.status（0=挂起｜1=对话中｜2=已收口）—— 左栏「对话中」动态图标的数据源。
    bool        updateSessionStatus(long long pid, const std::string& session_id, int status,
                                    std::string* err);

    // ---- 消息(project 库) ----
    long long   appendMessage(long long pid, long long session_id,
                              const std::string& cid, int round_id, const std::string& role,
                              const std::string& content, const std::string& result_summary,
                              const std::string& model_id, std::string* err,
                              long long* out_id);
    bool        setMessageFileChanges(long long pid, const std::string& cid,
                                      long long message_id, const std::string& xml,
                                      std::string* err);
    bool        setMessageTaskSteps(long long pid, const std::string& cid,
                                    long long message_id, const std::string& xml,
                                    std::string* err);
    bool        setMessageUsage(long long pid, const std::string& cid, long long message_id,
                                long long usage_tokens, double performtk, std::string* err);
    // 消息级用量重算（主会话各轮 + 该消息派生的子 Agent）→ messagelist.usage_tokens / performtk。
    bool        recalcMessageUsage(long long pid, const std::string& cid, long long message_id,
                                   std::string* err);
    bool        setMessageResult(long long pid, const std::string& cid, long long message_id,
                                 const std::string& result, const std::string& result_summary,
                                 std::string* err);
    std::string latestMessageTaskSteps(long long pid, const std::string& cid, std::string* err);
    std::vector<MessageRow> listMessages(long long pid, const std::string& session_id,
                                          int limit, bool ascending, std::string* err);
    // 翻页:before_id > 0 时取 id < before_id 的最近 limit 行(升序返回);
    // has_more 非空时回填"是否还有更早的行"。
    std::vector<MessageRow> listMessagesPage(long long pid, const std::string& session_id,
                                              long long before_id, int limit,
                                              bool ascending, bool* has_more, std::string* err);
    // ---- 消息队列(project 库) ----
    // 会话里**待发**的用户消息队列：入队一律追加到队尾（不插队），
    // 消费时取出即删 ⇒ 已发生/正在发生的自然不在列表里。
    long long   addQueueItem(long long pid, long long conv_id, long long mid, int msgtype,
                              const std::string& message, std::string* err);
    std::vector<QueueRow> listQueueItems(long long pid, long long conv_id, std::string* err);
    bool        updateQueueItem(long long pid, long long conv_id, long long id,
                                const std::string& message, std::string* err);
    bool        setQueueFlag(long long pid, long long conv_id, long long id, int msgflag,
                             std::string* err);
    bool        removeQueueItem(long long pid, long long conv_id, long long id, std::string* err);
    bool        removeQueueItems(long long pid, long long conv_id,
                                 const std::vector<long long>& ids, std::string* err);
    // 用户「插入」的补充信息 → roundlist.insert_msg（写到该 user 行所属轮的第一行）。
    bool        setRoundInsertMsg(long long pid, long long conv_id, long long message_id,
                                  const std::string& insert_msg, std::string* err);
    // 按 messagelist.id 批量取轮次正文（历史回放还原「逐轮正文」用）；按 roundlist.id 升序。
    std::vector<RoundTextRow> listRoundTextsByMessageIds(long long pid,
                                                         const std::vector<long long>& message_ids,
                                                         std::string* err);
    std::vector<SessionLogRow> listSessionLogs(long long pid, const std::string& session_id,
                                                std::string* err);
    // 形参 (pid, conv_id, types, max, err) —— conv_id 是业务 conversation_id;
    // types 是 log_type 白名单(空 = 全部),max 是返回行数上限(max<=0 = 不限)。
    // 日志来源:oplogs + toolcalls + roundlist(think/content)合并成统一流。
    std::vector<SessionLogRow> listSessionLogs(long long pid, const std::string& conv_id,
                                                const std::vector<std::string>& types,
                                                int max, std::string* err);
    // 读会话树（Z2「日志」页层级视图）：消息 → 轮次 → 工具 + 运行事件，**保留父子关系**。
    // 与 listSessionLogs 的区别：那条命令把四张表拍平成统一流（父子已丢），
    //   这条命令按 messagelist.id / roundId 归位，供日志页画三级树。
    // 轮次行的轮号用**有效轮号**（round_no>0 取之；老行回落会话内行序）⇒ 与 toolcalls.roundid 同源。
    bool listSessionTree(long long pid, const std::string& conv_id, SessionTree* out, std::string* err);

    // ---- 轮次(project 库) ----
    // 建轮次行（model_id/systemmsg/usermsg 三列）：行不存在则建，存在则覆盖这三列。
    long long   ensureRoundLLM(long long pid, const std::string& cid, int round,
                               const std::string& model_id, const std::string& systemmsg,
                               const std::string& usermsg, std::string* err);
    long long   countRounds(long long pid, const std::string& cid, std::string* err);
    // 通用 round 落盘(log_type: think|content|tool|mcp|other)
    bool        appendSessionLog(long long pid, const std::string& cid, int round_no,
                                 const std::string& log_type, const std::string& content,
                                 long long message_id, std::string* err);

    // ---- 工具调用(project 库) ----
    long long   appendToolCall(long long pid, const std::string& cid, int round_no,
                               const ToolCallSpec& spec, std::string* err);

    // ---- 操作日志(project 库) ----
    long long   appendOpLog(long long pid, const std::string& cid, long long message_id, int round,
                            const std::string& logtype, const std::string& content,
                            std::string* err);
    bool        trimOpLogs(long long pid, long long keep, long long* deleted, std::string* err);

    // ---- 收尾:清扫 / 删除空会话 ----
    SweepReport sweep(const RetentionConfig& cfg, std::string* err);
    struct PurgeStat {
        long long sessions = 0;
        long long messages = 0;
        long long rounds   = 0;
        long long toolcalls = 0;
        long long oplogs   = 0;
    };
    bool        purgeDeletedSessions(const RetentionConfig& cfg, PurgeStat* out,
                                     std::string* err);

    // ---- 提示/事件日志(registry 库) ----
    // 落一条提示/事件：返回新行 id（<=0 = 失败）。参数含义见 toast_log_sink.h。
    long long   appendToastLog(std::string_view source, std::string_view category,
                               std::string_view level, std::string_view message,
                               std::string_view extra, std::string* err);
    // 查提示日志：limit<=0 = 不限；category 为空 = 不过滤；按 id 倒序（新的在前）。
    std::vector<ToastLogRow> listToastLogs(int limit, std::string_view category,
                                            std::string* err);

    // ---- 路径 / 工具 ----
    std::string projectDbPath(long long pid);
    std::string inboxDbPath();

    // ---- 活跃工作区(inbox(0) 语义)----
    void setActiveWorkspace(long long ws_id);
    long long   activeWorkspace();

    // ---- 内部通道(给需要 raw DB/SQL 的 midware TU 用)----
    agent::storage::db::DbManager& db() { return agent::storage::Storage::instance().db(); }
    agent::storage::model::ModelManager& models() { return agent::storage::Storage::instance().models(); }

private:
    Store() = default;
    std::string root_;
};

// =====================================================================
// 4. 工具函数 / 命名空间
// =====================================================================

long long nowMs();

// paths / schema 命名空间镜像
namespace paths {
std::string storageRoot();
std::string registryDb(const std::string& root);
// 原 storage_old::paths 镜像:tui 端调
std::string exeDir();
std::string logsRoot();
std::string logDirForProject(const std::string& log_root, const std::string& project_path,
                             const std::string& conversation_id);
}  // namespace paths

namespace schema {
inline constexpr long long kDefaultWorkspaceId = 1;
}  // namespace schema

// helpers
void applyModelCatalogToSettings(agent::AgentSettings& s);
void applyAgentConfigToSettings(agent::AgentSettings& s);

/**
 * 某供应商的**默认聊天端点路径**（api_endpoints 里 is_default=1 那条，已做版本段去重）。
 * 空串 = 没配默认端点、或默认端点不是 chat/completions ⇒ 调用方回退「base + /chat/completions」。
 * 参数：provider_id = 供应商行 id；base_url = 该供应商根地址（去重时用）。
 */
std::string defaultChatEndpointPath(long long provider_id, const std::string& base_url);

// =====================================================================
// 5. ConfigStore 兼容类 —— 让 ui_config.cpp 直接用 cfg.getStr(...) 等不破
// =====================================================================

class ConfigStore {
public:
    explicit ConfigStore(CfgTable t) : table_(t) {}
    // get-family methods are 读-only(内部走 Store::instance() 的只读 API),标 const 让上层
    // `const ConfigStore&` 形参也能调,避免 caller 拿掉 const。
    std::string getStr(const std::string& kp, const std::string& kn, const std::string& def,
                       CfgDiag* diag = nullptr, const char* label = nullptr) const {
        return Store::instance().getStr(table_, kp, kn, def, diag, label);
    }
    int getInt(const std::string& kp, const std::string& kn, int def,
               CfgDiag* diag = nullptr, const char* label = nullptr) const {
        return Store::instance().getInt(table_, kp, kn, def, diag, label);
    }
    int getIntClamped(const std::string& kp, const std::string& kn, int def, int lo, int hi,
                      CfgDiag* diag = nullptr, const char* label = nullptr) const {
        return Store::instance().getIntClamped(table_, kp, kn, def, lo, hi, diag, label);
    }
    bool getBool(const std::string& kp, const std::string& kn, bool def,
                 CfgDiag* diag = nullptr, const char* label = nullptr) const {
        return Store::instance().getBool(table_, kp, kn, def, diag, label);
    }
    int getEnum(const std::string& kp, const std::string& kn, int def,
                const std::vector<int>& allowed, CfgDiag* diag = nullptr,
                const char* label = nullptr) const {
        return Store::instance().getEnum(table_, kp, kn, def, allowed, diag, label);
    }
    std::string getEnum(const std::string& kp, const std::string& kn, const std::string& def,
                        const std::vector<std::string>& allowed, CfgDiag* diag = nullptr,
                        const char* label = nullptr) const {
        return Store::instance().getEnumStr(table_, kp, kn, def, allowed, diag, label);
    }
    bool getRaw(const std::string& kp, const std::string& kn, std::string* out,
                std::string* err = nullptr) const {
        return Store::instance().getRaw(table_, kp, kn, out, err);
    }
    bool setRaw(const std::string& kp, const std::string& kn, const std::string& val,
                const std::string& desc, std::string* err = nullptr) {
        return Store::instance().setRaw(table_, kp, kn, val, desc, err);
    }
    std::vector<std::string> listPrefix(const std::string& kp) const {
        return Store::instance().listPrefix(table_, kp);
    }
    bool ensureSchema(std::string* err = nullptr) {
        return Store::instance().ensureSchema(err);
    }
private:
    CfgTable table_;
};

}  // namespace midware

// 兼容类型别名 —— 让 midware 端 `midware::Foo` 直接用,不暴露底层 entity。
// 不放 namespace 旧 storage 头串 namespace(避免符号冲突)。

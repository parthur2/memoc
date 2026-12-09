// midware/registry_store.h —— 工作区 / 项目 / 会话行 → 共用 SQLite 的接缝层
// src/midware 里仅三个 TU 允许直接 include storage/*.h：本文件 / session_store / provider_store。
#pragma once

#include <string>
#include <vector>

// 会话树行类型（纯值语义，零依赖）—— Z2「日志」页层级视图的中间结构。
#include "midware/_util/midware_session_tree.h"

namespace midware::registry_store {

// ---------------- 数据行（纯值语义；头里不出现 storage 类型）----------------

struct WorkspaceInfo {
    long long   workspace_id = 0;
    std::string name;
    int         sort_order = 0;
    long long   created_at = 0;
    long long   last_open_at = 0;
};

struct ProjectInfo {
    long long   project_id = 0;
    long long   workspace_id = 0;
    std::string path;          // 规范化绝对路径（用户代码目录）
    std::string path_key;      // 小写判重键
    std::string display_name;
    std::string root_dir;      // 相对 storage.root 的目录名（= to_string(project_id)）
    int         session_count = 0;
    long long   created_at = 0;
    long long   last_open_at = 0;
    long long   last_session_at = 0;
    bool        missing = false;   // 项目路径已不存在
};

struct SessionInfo {
    long long   session_id = 0;
    std::string conversation_id;
    long long   project_id = 0;
    std::string title;
    bool        title_locked = false;
    long long   agent_id = 0;      ///< 所属 Agent（registry.db.agentlist.agent_id）
    std::string agent_name;        ///< Agent 名（由 agent_id 反查 agentlist 得出；回包用）
    std::string cwd;
    std::string state;         // active | closed | error（生命周期态，落库）
    int         round_count = 0;
    long long   created_at = 0;
    long long   updated_at = 0;
    bool        has_exit_code = false;
    int         exit_code = 0;
    int         window_id = 0;
    std::string mcp_status = "off";
    // conversationlist.status：0=挂起（没跑过对话）｜1=对话中｜2=已收口。
    // 🔴 原始定义见 src/storage/product/bridge/agent_api/session_lifecycle.h:22
    //    （status=2 closed;1 active;0 suspended）—— 本轮把 1（对话中）真正写上。
    int         conv_status = 0;
};

// 一条历史消息里的**执行轮**块（对话区「每个 round 一个段落」用）。
// round = 会话累计轮号（会话内 roundlist 行序）—— 与工具行（toolcalls.roundid）同源 ⇒ 前端能对上。
struct HistoryRound {
    long long   round = 0;
    std::string text;
    std::string reasoning;
    std::string usage;       // 该轮 token 用量明细 JSON 原文（空 = 没落；前端轮次徽标用）
    std::string insert_msg;  // 用户「插入」的补充信息（空 = 该轮无插入；对话区单独展示）
};

// 一条会话历史消息（Rail 点开会话 → 前端灌进 sessions store）。
// 字段与 webui/src/lib/sessions.js 的 message shape 对齐（role/content/time）；at_ms 由前端格式化。
// id = messagelist.id（翻页游标，前端「加载更早」时原样回传；非翻页路径可为 0）。
// reasoning = 仅 assistant：逐轮思考拼接（历史原本没有思考块，见 session_store::loadPage）。
// rounds = 逐执行轮拆分（仅 assistant；老数据/回退口径下为空 ⇒ 前端按整条正文渲染）。
struct HistoryTurn {
    long long   id = 0;
    std::string role;      // user | assistant | system
    std::string text;
    std::string reasoning;
    long long   at_ms = 0;
    std::vector<HistoryRound> rounds;
};

// 一条工具/日志行（toolcalls / roundlist；load_session_logs 回给前端，恢复工具执行行 / 日志页）。
// 字段 = 回包里 logs[] 的逐项（round/ts_ms/log_type/content/status/seq）；
// content 格式见 storage/tool_log_format.h，解析在 webui/src/lib/toolLogRows.js。
struct LogEntry {
    int         round = 0;        // 轮次序号（第几轮）；由 toolcalls.roundid 反查 roundlist 行序得到的 ordinal
    long long   ts_ms = 0;
    std::string log_type;         // think | content | tool | mcp | other
    std::string content;
    std::string status;           // ok | error | aborted | truncated | loop | pending
    int         seq = 0;
    // 工具行专用（历史工具卡片的数据源）：tool_name / 入参 JSON / 耗时 / 本轮变更清单 XML。
    std::string tool_name;
    std::string tool_input;
    long long   tool_ms = 0;
    std::string file_changes;
    // 工具行专用：失败原因（toolcalls.errormsg）—— 失败但 output 为空时，UI 只剩一个无解释的徽标。
    std::string errormsg;
    // 工具行专用：toolcalls.toolcall_id（父子关联键 —— 调度工具调用 → 它派生的子 Agent）。
    long long   toolcall_id = 0;
    // 工具行专用：toolcalls.tag（去重标签）—— 与实时事件里同一个标签 ⇒ 前端按标签去重。
    std::string tag;
};

// delete_workspace 的业务态。**不是错误**，要原样映射给前端 reason 字符串 ——
// 前端按 reason 弹不同提示（默认工作区不可删 / 还有 N 个项目 / 不存在）。
enum class DeleteWsResult { Ok, DefaultWorkspace, NotFound, NotEmpty, Error };

// ---------------- 生命周期 ----------------

// 惰性打开共用 storage（复用 session_store 的幂等 open；root 传 "" = paths::storageRoot()）。
bool ensureOpen(std::string* err);

// ---------------- 工作区 ----------------

std::vector<WorkspaceInfo> listWorkspaces();
// 同名已存在 → 返回既有的那一行（不是报错）。成功填 *out。
bool addWorkspace(const std::string& name, WorkspaceInfo* out, std::string* err);
bool renameWorkspace(long long workspace_id, const std::string& name);
// 只允许删空工作区；workspace_id=1（默认）不可删；不级联删项目。
// *project_count 在 NotEmpty 时填项目数（给前端拼提示）。
DeleteWsResult deleteWorkspace(long long workspace_id, long long* project_count, std::string* err);

// ---------------- 项目 ----------------

// 列出项目；workspace_id <= 0 = 全部。
std::vector<ProjectInfo> listProjects(long long workspace_id);
bool getProject(long long project_id, ProjectInfo* out);
// 路径已注册（path_key 判重）→ 返回既有行；否则新建（含 <root>/<id>/ 目录与 project.db）。
// 成功填 *out（**整行**，不是一个 id —— 前端 'project/add' 要整行）。
bool addProject(long long workspace_id, const std::string& path, const std::string& display_name,
                ProjectInfo* out, std::string* err);
// 只改 display_name，绝不动 path / path_key / last_open_at / last_session_at（后两者驱动排序）。
bool renameProject(long long project_id, const std::string& display_name);
// 只 UPDATE workspace_id；不搬目录、不动 path。
bool moveProject(long long project_id, long long workspace_id);
// 硬删（清库 + registry 行 + 目录进回收站 best-effort）。
// 目录被占用时降级为成功 + *warning（前端 toast 提示手动清理）。
bool deleteProject(long long project_id, std::string* err, std::string* warning = nullptr);
// 删除项目确认框用：会话数 / 消息数 / 库体积（字节）。库不存在返回 false 并填 err。
bool projectStats(long long project_id, long long* sessions, long long* messages, long long* bytes,
                  std::string* err);

// ---------------- 会话行（注册表视角，不是历史内容）----------------

// 列出会话行，按 updated_at 降序。include_deleted=true 时连 is_delete=1 的历史软删会话一起列。
std::vector<SessionInfo> listSessions(long long project_id, bool include_deleted = false);
bool findSessionByConversation(long long project_id, const std::string& conversation_id,
                               SessionInfo* out);
// 硬删（真删）：messagelist + roundlist + toolcalls + oplogs + subagentlist + conversationlist 行。
bool deleteSessionByConversation(long long project_id, const std::string& conversation_id,
                                 std::string* err);
// 用户手改标题 → title_locked=1（之后不再被自动标题覆盖）。
bool renameSessionByConversation(long long project_id, const std::string& conversation_id,
                                 const std::string& title);
// 写会话对话状态（conversationlist.status）：0=挂起｜1=对话中｜2=已收口。
// session_row_id = conversationlist.id（行号；见 SessionInfo::session_id）。
bool setSessionStatus(long long project_id, long long session_row_id, int status,
                      std::string* err);

// ---------------- 会话编辑态（config.$.composer / $.model_id）----------------
// 桌面 Composer 的「未发送输入」与「本会话选中的模型」，都存 conversationlist.config，
// 不占新列、不改 lastupdate（理由见 ProjectDb::setSessionComposer）。
// composer_json 空串 = 删除该键（发送成功 / 输入清空）；model_id 空串同理。
bool setSessionComposer(long long project_id, const std::string& conversation_id,
                        const std::string& composer_json, std::string* err);
// 会话绑定的模型 = **模型行主键**（registry.db models.mid，自增）。
bool setSessionModelId(long long project_id, const std::string& conversation_id,
                       long long mid, std::string* err);
// 读回：composer_json 缺失 → "{}"；model_mid 缺失 → 0。会话不存在返回 false。
bool sessionEditState(long long project_id, const std::string& conversation_id,
                      std::string* composer_json, long long* model_mid, std::string* err);

// 读会话历史（最近 max_turns 轮，<=0 = 不限），按时间正序。会话行不存在返回 false。
bool loadHistory(long long project_id, const std::string& conversation_id, int max_turns,
                 std::vector<HistoryTurn>* out, std::string* err);
// 分页读会话历史（load_session_history 翻页；口径见 session_store::loadPage）。
// before_id<=0 = 最新一页；max_msgs = 期望条数；*has_more = 更早还有没有。返回升序（行带 id）。
bool loadHistoryPage(long long project_id, const std::string& conversation_id,
                     long long before_id, int max_msgs, bool* has_more,
                     std::vector<HistoryTurn>* out, std::string* err);
// 读会话的工具/日志行（toolcalls / roundlist；types 空 = 全部 log_type；max<=0 = 不限，max>0 = 最近 max 行），
// 一律按 ts_ms,id 升序。会话行不存在返回 false（与 loadHistory 同口径，err 文案也同形）。
// 用途：切回历史会话时恢复工具执行行（命令 load_session_logs）。
bool loadSessionLogs(long long project_id, const std::string& conversation_id,
                     const std::vector<std::string>& types, int max,
                     std::vector<LogEntry>* out, std::string* err);
// 读会话树（Z2「日志」页层级视图）：消息 → 轮次 → 工具 + 运行事件，**保留父子关系**。
// 与 loadSessionLogs 的区别：那条命令把四张表拍平成统一流（父子已丢），这条按
// messageId / roundId 归位。会话行不存在返回 false（与 loadSessionLogs 同口径）。
bool loadSessionTree(long long project_id, const std::string& conversation_id,
                     midware::SessionTree* out, std::string* err);
// 在已注册项目下建会话行；conversation_id 已存在则复用（幂等）并填 *out。
// window_id 为所属窗口，agent_name / cwd / title 写入新行。
// 同时重算该项目的 registry.session_count（项目行「N 会话」的唯一来源）。
bool createSessionInProject(long long project_id, const std::string& conversation_id,
                            const std::string& title, const std::string& agent_name,
                            const std::string& cwd, int window_id,
                            SessionInfo* out, std::string* err);

// ---------------- reveal_project 用 ----------------

// 取项目路径 + missing 标志（给 ShellExecuteW 前的守卫：missing=1 不打开）。
bool projectPathForReveal(long long project_id, std::string* path, bool* missing);

// 项目库的绝对路径（<storage.root>\workspace\<projectId>\project.db），给 project_stats 回显。
std::string projectDbPathOf(long long project_id);

} // namespace midware::registry_store

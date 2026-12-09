// midware/session_store.h —— 桌面端会话历史 → 共用 SQLite 的接缝层
// src/midware 里仅三个 TU 允许直接 include storage/*.h：本文件 / registry_store / provider_store。
#pragma once

#include <string>
#include <vector>

#include "../chat/chat_turns.h"   // midware::ChatTurn

namespace midware::session_store {

// **绝对轮次序号**的唯一公式（全仓真源），三个调用点必须共用，禁止各写各的。
inline int absRoundOf(long long base, int round) {
    if (base < 0) return 0;
    return static_cast<int>(base + ((round > 0) ? round : 1));
}

// 惰性打开共用 storage（root 传 "" = paths::storageRoot()）。幂等：已 ok 直接返回 true。
bool ensureOpen(std::string* err);

// 把一个 session 挂到库里：按 conversation_id==sid 找既有会话行，无则建、有则置 active。
// 归属规则：命中已有行则复用（跨项目扫）；未命中 ⇒ 落「未指定项目」(pid=0)。
// cwd 为会话运行目录，window_id 为所属窗口，mcp_status / agent_name 写入会话配置；
// 成功填 *project_id（未指定项目 = 0）/ *session_id。
bool attach(const std::string& sid, const std::string& cwd,
            int window_id, const std::string& mcp_status, const std::string& agent_name,
            long long* project_id, long long* session_id, std::string* err);

// G1：把 MCP 启动结果回写 conversationlist.config.mcp_status（'on' | 'failed'）。
// create 时写的是 "off"，桌面真起了 MCP 后必须回写 —— 否则该列恒为永远错的值。
bool setMcpStatus(long long pid, long long session_id, const std::string& mcp_status,
                  std::string* err);

// 会话标题（conversationlist.title）。未接库（pid<0 / session_id<=0）或查询失败 → 空串 + err。
// 自动标题注入判据用：空串（含查询失败，err 非空区分）= 需要注入 settitle 指令。
std::string sessionTitle(long long pid, long long session_id, std::string* err);

// LLM 自动标题写入（`<section tp=settitle title=...>` 消费端），仅当 title 为空时落库。
// 返回 true = 实际写入；false = 已有标题 / 未接库 / 失败（失败时 err 非空）。
bool setSessionTitleIfEmpty(long long pid, long long session_id, const std::string& title,
                            std::string* err);

// 读回该 session 的**最近** max_turns 轮历史（轮,1 轮=2 条消息；max_turns<=0 = 不限），id 正序。
std::vector<ChatTurn> load(long long pid, long long session_id, int max_turns, std::string* err);

// 一条消息（= 一轮对话）里的**执行轮**块。
// round = 会话累计轮号（会话内 roundlist 行序，1 起）—— 与 toolcalls.roundid 同源
// ⇒ 前端能把工具行归到对应轮。
struct PageRound {
    long long   round = 0;
    std::string text;        // 该轮正文（已剥协议块）
    std::string reasoning;   // 该轮思考
    std::string usage;       // 该轮 token 用量明细 JSON 原文（空 = 没落）
    std::string insert_msg;  // 用户「插入」的补充信息（空 = 该轮无插入）
};
// 分页读消息（webui load_session_history 翻页；口径见 ProjectDb::listMessagesPage）。
// before_id<=0 = 最新一页；limit = 期望条数；*has_more = 更早还有没有。返回升序。
// id = messagelist.id（下一页游标，前端原样回传 before_id）。
// text = 助手消息时取该行**所有执行轮**的正文拼接（与实时气泡同口径，见 loadPage）；
// reasoning = 同口径的思考拼接（历史原本没有思考块）。
// rounds = 逐执行轮拆分（对话区「每个 round 一个段落」用；老数据/回退口径下为空）。
struct PageMsg {
    long long   id = 0;
    std::string role;      // user | assistant
    std::string text;
    std::string reasoning; // 仅 assistant：逐轮思考拼接
    long long   at_ms = 0;
    std::vector<PageRound> rounds;
};
std::vector<PageMsg> loadPage(long long pid, long long session_id, long long before_id,
                              int limit, bool* has_more, std::string* err);

// 追加一条消息（role 为 user/assistant/system，status ∈ ok|error|aborted）。
// out_id 回填新行的 messagelist.id；result_summary 写 assistant 行摘要，model_id 写 user 行模型名。
bool appendTurn(long long pid, long long session_id, const std::string& cid, int round_id,
                const std::string& role, const std::string& text, const std::string& status,
                std::string* err, long long* out_id = nullptr,
                const std::string& result_summary = {}, const std::string& model_id = {});

// 本轮文件变更清单（<changelist> XML，见 agent/core/dialog/changelist.h）→
//   messagelist.file_changes（按 message_id 覆盖写）—— 与 CLI 侧
//   SqliteRecordSink::onFileChanges 的同名落库点对齐。
bool setFileChanges(long long pid, const std::string& cid, long long message_id,
                    const std::string& xml, std::string* err);

// 最新一份 <section tp=tasksteps> 原文 → messagelist.tasksteps（按 message_id 覆盖写）。
// 与 setFileChanges 完全同口径（message_id = 本轮 user 行的 messagelist.id）。
bool setTaskSteps(long long pid, const std::string& cid, long long message_id,
                  const std::string& xml, std::string* err);

// 本轮（一次发布）聚合统计 → messagelist.usage_tokens / performtk（按 message_id 覆盖写）。
// usage_tokens = Σ total tokens；performtk = Σcompletion/Σlatency 秒（2 位小数，调用方先算好）。
// 与 setTaskSteps 完全同口径（message_id = 本轮预插 user 行 id）。
bool setTurnUsage(long long pid, const std::string& cid, long long message_id,
                  long long usage_tokens, double performtk, std::string* err);

// 消息级用量重算 → messagelist.usage_tokens / performtk（覆盖写）。
// 口径：usage_tokens = 主会话各轮 + 该消息派生的所有子 Agent；performtk = 各轮与各子 Agent 的平均速度。
bool recalcTurnUsage(long long pid, const std::string& cid, long long message_id,
                     std::string* err);

// 按本轮 user 行 id 收口 messagelist 行（result/result_summary + runstatus→2 + 会话 status）。
// message_id 为装配期预插 user 行的 id，随 ChatRunCtx::msg_id 传到收口点。
bool setTurnResult(long long pid, const std::string& cid, long long message_id,
                   const std::string& result, const std::string& result_summary,
                   std::string* err);

// 该会话最新一条非空 tasksteps 原文（请求组装时注入 user 消息）。无 → 空串。
std::string latestTaskSteps(long long pid, const std::string& cid, std::string* err);

// 本会话已落库的 roundlist 行数（= 最后轮次序号）= 「绝对轮次序号」的基准。
// 返回 -1 = 查询失败（未接库 / 会话不存在）：调用方按「本轮不落库」处理，不得按 0 基准。
long long countRounds(long long pid, const std::string& cid, std::string* err);

// 运行日志 → oplogs（message_id = 本轮 user 消息行 id，与 roundlist/toolcalls 同锚点）。
// round = 绝对轮次序号；oplogs.roundid → roundlist.id。
bool appendOpLog(long long pid, const std::string& cid, long long message_id, int round,
                 const std::string& logtype, const std::string& content, std::string* err);

// 把该项目 oplogs 裁剪到最近 keep 条（keep<=0 = 不限）；deleted 回填删除行数。
// best-effort：失败返回 false + err，调用方只 warn，不阻断 attach。
bool trimOpLogs(long long pid, int keep, long long* deleted, std::string* err);

// 按配置 ui.retention.oplogs_max_rows 裁剪该项目 oplogs，打开项目对话时调用。
// 唯一调用入口；best-effort，失败只写 error.log。
void trimOpLogsByConfig(long long pid);

// 会话收尾：setSessionState(..., "closed")。
bool markClosed(long long pid, long long session_id, std::string* err);

// 一次性导入老 jsonl（per-sid 文件优先，回退 legacy history.jsonl）。返回导入条数。
// 幂等判据 = 该 session 在库里已有 0 条 messages（不靠重命名文件）。
int importLegacyJsonl(const std::string& sid, const std::string& cwd, long long pid,
                      long long session_id, int max_turns, std::string* err);

// 桌面端保留期清扫，由 desktop_shell 的启动任务在后台线程调用。
// log_days / session_days / orphan_log_days 为各类保留天数；失败时 *err 非空且返回值全 0。
struct SweepResult {
    long long log_rows_deleted = 0;
    int       sessions_deleted = 0;
    int       log_dirs_trashed = 0;
    long long orphan_rows_deleted = 0;   // 软删会话（is_delete=1）残留子表行硬删数
    bool      vacuumed = false;
};
SweepResult sweepNow(int log_days, int session_days, int orphan_log_days, std::string* err);

// 硬清单项目的软删会话（is_delete=1）及其子表行（子表先删、会话行最后删，单事务）。
// drop_conversations 控制是否连会话行一起删；pid=0（inbox）合法。
struct PurgeStat {
    long long messagelist = 0, roundlist = 0, toolcalls = 0, oplogs = 0, subagentlist = 0;
    long long conversationlist = 0;   // 被清掉的软删会话行本身
    long long total() const {
        return messagelist + roundlist + toolcalls + oplogs + subagentlist + conversationlist;
    }
};
bool purgeDeletedSessions(long long project_id, bool drop_conversations, PurgeStat* out,
                          std::string* err);

// ---- 会话消息队列（project.db messagequeuelist）----
// 队列 = 会话里**待发**的用户消息：入队一律追加队尾（不插队），消费时取出即删
// ⇒ 已发生 / 正在发生的自然不在列表里、不可删。
// session_id = 会话行号（conversationlist.id）；业务 conversation_id 由上层换算。
struct QueueItem {
    long long   id = 0;
    long long   mid = 0;          // registry.db models.mid（模型行自增主键）
    int         msgtype = 1;      // 1=用户对话级专用
    int         msgflag = 0;      // 0=普通排队待发 / 1=插入模式（并入下一轮作为补充）
    std::string message;
    long long   createts = 0;
    long long   lastupdate = 0;
    long long   sort = 0;         // 会话内入队顺序
};
long long addQueueItem(long long pid, long long session_id, long long mid, int msgtype,
                       const std::string& message, std::string* err);
std::vector<QueueItem> listQueueItems(long long pid, long long session_id, std::string* err);
bool updateQueueItem(long long pid, long long session_id, long long id,
                     const std::string& message, std::string* err);
bool setQueueFlag(long long pid, long long session_id, long long id, int msgflag, std::string* err);
bool removeQueueItem(long long pid, long long session_id, long long id, std::string* err);
bool removeQueueItems(long long pid, long long session_id, const std::vector<long long>& ids,
                      std::string* err);
// 本轮「用户插入」的补充信息 → roundlist.insert_msg（写到该 user 行所属轮的第一行）。
bool setTurnInsertMsg(long long pid, long long session_id, long long message_id,
                       const std::string& insert_msg, std::string* err);

} // namespace midware::session_store

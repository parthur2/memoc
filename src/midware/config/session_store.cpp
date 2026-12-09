// midware/session_store.cpp —— 桌面端会话历史 ↔ 共用 SQLite 的唯一 storage 依赖点（WS-B）
// 🔴 桌面端会话历史写库只经本 TU。
// Worker-7 迁移:全部历史写库入口走 midware::*（适配层,内部走新 Storage facade）。
// SweepResult 字段名差异(旧 log_rows_deleted 等 → 新 sessions_deleted/messages_deleted 等)
// 在本 TU 内做映射,以保持 TUI/CLI 调用方契约不变。
#include "session_store.h"

#include "../_util/midware.h"            // Log / WriteErrorLog
#include "../_util/midware_internal.h"   // sanitizeSidForFilename（跨 cpp 复用的文件名清洗）
#include "../history/history_io.h"         // loadSessionHistory（一次性导入读取）
#include "ui_config.h"          // v1.15.4：oplogs 保留条数（ui.retention.oplogs_max_rows）
#include "support/path_util.h"

#include "midware/_util/midware_storage.h"   // midware::Store / MessageRow / SessionSpec / ToolCallSpec / toolInputJson
#include "storage/product/bridge/facade/storage.h"  // agent::storage::Storage（agentlist：名字 → agent_id）
#include "support/section_text.h"              // section 协议块剥除（与落库同口径）
#include "support/protocol_tag_filter.h"       // <resultsummary> 标签剥除（与推前端同口径）

#include <algorithm>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace midware::session_store {

namespace {

// 保护 Storage 首次 open（含其内部 `impl_ = new Impl()` 的分配）—— 不靠「实践上 UI 线程先跑完」。
// 所有 ensureOpen 调用串行化；open 完成后 impl_ 才稳定，之后的快路径读取有 happens-before。
std::mutex g_open_mu;

// 旧版「自动标题劫持」的专用提示词特征（2026-10-19 之前：把「生成会话标题」当唯一任务，
// 单独起一轮 LLM 调用，并把那一轮当普通聊天轮写进 messagelist ⇒ 历史里多出假对话轮）。
// 现行版本只把标题当「附加要求」注入首轮（见 midware/_util/section_util.cpp），不再单独起轮
// ⇒ 命中这个特征的轮都是**历史遗留数据**，不是真实对话，读历史时整行剔除。
constexpr char kLegacyTitlePromptMark[] = "为本次对话生成一个";

// 一条消息行（messagelist.id）的逐轮正文聚合。
// content/think = 该行各执行轮按 roundlist.id 升序**逐轮剥协议块后**顺次拼接（不加分隔符），
// 与实时运行时「所有轮次的增量累加进同一个气泡」同口径（实时气泡里的 section 块由前端隐去，
// 这里按落库口径在服务端剥掉 ⇒ 两侧正文一致）。
struct TurnText {
    std::string content;
    std::string think;
    int  rounds = 0;       // 参与聚合的真实执行轮数
    int  legacy = 0;       // 其中「旧版标题劫持」轮数
    bool legacy_only = false;  // 全部轮都是旧版标题轮 ⇒ 整行不是真实对话
};

} // anonymous

bool ensureOpen(std::string* err) {
    std::lock_guard<std::mutex> lk(g_open_mu);
    auto& st = midware::Store::instance();
    if (st.ok()) return true;
    std::string e;
    if (!st.open(std::string(), &e)) {
        if (err) *err = e.empty() ? std::string("storage open failed") : e;
        return false;
    }
    return true;
}

static bool reuseExistingSession(midware::Store& st, const std::string& sid,
                                 long long& pid, long long& session_id) {
    // 先按 conversation_id 跨项目定位既有会话行 —— create_session_in_project 已把会话建进指定项目的库
    // （含 pid=0 未指定项目），attach 必须复用那一行，而不是按「会话工作目录」再 ensureProject：
    // AgentConfig 推导的工作目录与会话真实项目无关（桌面端恒为默认目录）⇒ ensureProject 会命中/新建
    // 错误的注册项目行（display_name="default"），同一 cid 建了两行、消息全落错库。
    // 命中即把状态拨回 active（重开语义）：不 ensureProject、不建新行、不动 session_count。
    // Worker-7:locateSessionByConversation 旧 API 不在 midware 适配层（没暴露）;
    //          简化版:走 findSessionByConversation + cross-pid 扫描。
    midware::SessionRow row;
    bool found = false;
    long long hp = 0;
    // ① 未指定项目库（pid=0）：它**没有 projectlist 行**（不是注册项目）⇒ 扫 listProjects
    //    永远扫不到 ⇒ 必须先查，否则落在未指定项目的会话会被判「不存在」⇒ 重复建行。
    if (st.findSessionByConversation(0, sid, &row, nullptr) && row.session_id > 0) {
        hp = 0;
        found = true;
    }
    // ② 全部注册项目（当前活跃工作区；旧代码写死 ws=1 ⇒ 切了工作区就找不到别的区的会话）。
    if (!found) {
        const long long ws = st.activeWorkspace();
        for (const auto& pr : st.listProjects(ws > 0 ? ws : 1, nullptr)) {
            if (st.findSessionByConversation(pr.project_id, sid, &row, nullptr) && row.session_id > 0) {
                hp = pr.project_id;
                found = true;
                break;
            }
        }
    }
    if (!found) return false;
    std::string e2;
    st.setSessionState(hp, std::to_string(row.session_id), "active", &e2);
    trimOpLogsByConfig(hp);
    pid = hp;
    session_id = row.session_id;
    return true;
}

// 未命中 ⇒ 落「未指定项目」库（pid=0）；不再 ensureProject(project_root)（那会插重复项目组）。
// 🔴 agent_name 是**名字**（如 default）；落库存 **agent_id**（registry.db.agentlist 的自增 id）。
static bool ensureSessionRow(midware::Store& st, const std::string& sid,
                             const std::string& cwd, int window_id,
                             const std::string& mcp_status, const std::string& agent_name,
                             long long& pid, long long& session_id, std::string* err) {
    pid = 0;
    auto sessions = st.listSessions(pid, nullptr);
    for (const auto& row : sessions) {
        if (row.conversation_id != sid) continue;
        st.setSessionState(pid, std::to_string(row.session_id), "active", err);
        session_id = row.session_id;
        return true;
    }
    // 名字 → id：查 registry.db.agentlist；查不到 ⇒ 0（会话照建，归属留空，不编 id）。
    const long long agentId = agent::storage::Storage::instance()
        .agents().agentIdByName(agent_name);
    midware::SessionSpec spec;
    spec.project_id      = pid;
    spec.conversation_id = sid;
    spec.title           = "";
    spec.agent_id        = agentId;
    spec.cwd             = cwd;
    spec.window_id       = window_id;
    spec.mcp_status      = mcp_status;
    session_id = st.createSession(spec, err);
    if (session_id <= 0) return false;
    st.syncSessionCount(pid, nullptr);
    return true;
}

bool attach(const std::string& sid, const std::string& cwd,
            int window_id, const std::string& mcp_status, const std::string& agent_name,
            long long* project_id, long long* session_id, std::string* err) {
    if (project_id) *project_id = -1;
    if (session_id) *session_id = 0;
    if (sid.empty()) {
        if (err) *err = "attach: empty sid";
        return false;
    }
    if (!ensureOpen(err)) return false;
    auto& st = midware::Store::instance();
    long long pid = -1, srow = 0;
    if (!reuseExistingSession(st, sid, pid, srow) &&
        !ensureSessionRow(st, sid, cwd, window_id, mcp_status, agent_name, pid, srow, err)) {
        return false;
    }
    if (project_id) *project_id = pid;
    if (session_id) *session_id = srow;
    return true;
}

std::vector<ChatTurn> load(long long pid, long long session_id, int max_turns, std::string* err) {
    std::vector<ChatTurn> out;
    if (!ensureOpen(err)) return out;
    // midware 适配层的会话级接口统一按行号(session_id = conversationlist.id)寻址,
    // 业务 conversation_id 由适配层内部换算,调用方只传行号。
    auto& st = midware::Store::instance();
    midware::SessionRow sess;
    if (!st.getSession(pid, std::to_string(session_id), &sess, nullptr)) return out;
    const std::string& sid_str = std::to_string(sess.session_id);
    std::vector<midware::MessageRow> rows;
    if (max_turns <= 0) {
        rows = st.listMessages(pid, sid_str, 0, true, err);
    } else {
        // max_turns = 轮数上限(一行 messagelist = 一轮);读回展开成 user/assistant 两条。
        // 🔴 必须**升序**取，且**不能**再 reverse：展开后的列表是 [user1,asst1,user2,asst2]，
        //   reverse 会把每一对的 user/assistant 拆反（旧实现正是这样 ⇒ 历史里只剩 user，
        //   assistant 被挤掉，LLM 看到的上下文只剩孤立的提问）。
        rows = st.listMessages(pid, sid_str, max_turns, true, err);
    }
    out.reserve(rows.size());
    for (const auto& r : rows) {
        ChatTurn t;
        t.role  = r.role;
        t.text  = r.content;
        t.at_ms = r.created_at;
        out.push_back(std::move(t));
    }
    // 对齐:首条必须是 user,否则上下文从孤立的 assistant 开始(LLM 看不到对应提问)。
    size_t head = 0;
    while (head < out.size() && out[head].role != "user") ++head;
    if (head > 0) out.erase(out.begin(), out.begin() + head);
    return out;
}

namespace {

// 一页消息的**执行轮块**集合：key = messagelist.id（一条消息行 = 一轮）。
// round = 会话累计轮号 —— 与 toolcalls.roundid / uipc 的 ev.r 同源 ⇒ 前端拿工具行
// 的轮号就能对上块（对话区「每个 round 一个段落」）。
using RoundBlocks = std::map<long long, std::vector<PageRound>>;

// 取该页各消息行的执行轮块（roundlist）并聚合逐轮正文/思考。
// 🔴 messagelist.result 只存**末轮**正文（累加器每轮清空，见 midware.h 的
// assistant_stream_text 说明）⇒ 历史回放必须回 roundlist 取各执行轮的正文/思考。
void collectRoundBlocks(long long pid, const std::vector<long long>& ids,
                        std::map<long long, TurnText>* by_msg, RoundBlocks* blocks) {
    auto& st = midware::Store::instance();
    std::string rerr;
    auto rows = st.listRoundTextsByMessageIds(pid, ids, &rerr);
    if (!rerr.empty()) {
        // 取轮次失败 ⇒ 回落「只显示末轮正文」（老口径），**不阻断**会话打开。
        Log("[hist] listRoundTextsByMessageIds 失败（回落末轮正文）: %s", rerr.c_str());
        return;
    }
    for (const auto& t : rows) {
        TurnText& agg = (*by_msg)[t.message_id];
        if (t.system_msg.find(kLegacyTitlePromptMark) != std::string::npos) {
            agg.legacy += 1;
            continue;
        }
        agg.rounds += 1;
        // 🔴 **逐轮**剥，不拼完再剥：落库口径是「每轮单独」stripAll(stripProtocolTags(raw))
        // （见 chat_assemble_run.cpp::persistTurn）⇒ 先拼后剥会把上一轮收尾的 ``` 围栏
        // 标记与下一轮正文粘成同一行、整行删掉 ⇒ 下一轮正文整句丢失（实测真实长任务）。
        //   ① <resultsummary> 标签剥掉（内容保留）—— roundlist 存的是**原文**；
        //   ② section 协议块（含 ```json 围栏标记）整体剥掉 —— 不剥围栏会变成空代码块。
        const std::string txt = memoc::util::section::stripAll(
            memoc::util::stripProtocolTags(t.content, {"resultsummary"}));
        agg.content += txt;
        agg.think += t.think;
        PageRound blk;
        blk.round = t.round_id;
        blk.text = txt;
        blk.reasoning = t.think;
        // 该轮 token 用量明细（前端轮次徽标算上下文占用用）
        blk.usage = t.usage;
        // 用户「插入」的补充信息（对话区单独展示）
        blk.insert_msg = t.insert_msg;
        (*blocks)[t.message_id].push_back(std::move(blk));
    }
    for (auto& kv : *by_msg) {
        kv.second.legacy_only = (kv.second.rounds == 0 && kv.second.legacy > 0);
    }
}

// 建一条对话区消息（角色/正文/思考/轮块）。
PageMsg buildPageMsg(const midware::MessageRow& r, const TurnText* agg, const RoundBlocks& blocks) {
    PageMsg m;
    m.id    = r.message_row_id;
    m.role  = r.role;
    m.text  = r.content;
    m.at_ms = r.created_at;
    if (m.role != "assistant") return m;
    const auto bit = blocks.find(r.message_row_id);
    if (bit != blocks.end()) m.rounds = bit->second;
    if (agg && !agg->content.empty()) {
        // 逐轮正文（= 实时气泡正文）/ 逐轮思考（历史原本完全没有）
        m.text = agg->content;
        m.reasoning = agg->think;
    }
    return m;
}

// 助手正文为空 ⇒ 消息展开层只回了 user 一条（见 message_model.cpp::expandTurn）
// ⇒ 该行的执行轮无处可挂 ⇒ 前端 covered 为空 ⇒ 工具卡全被当成孤儿（用户 2026-10-25 报障）。
// 这里把缺的那条 assistant 行补出来（正文取逐轮聚合，轮块挂上去）。
bool synthAssistantMsg(const std::vector<midware::MessageRow>& rows, size_t i,
                        const midware::MessageRow& r, const TurnText* agg,
                        const RoundBlocks& blocks, PageMsg* out) {
    if (r.role != "user") return false;
    if (i + 1 < rows.size() && rows[i + 1].role == "assistant" &&
        rows[i + 1].message_row_id == r.message_row_id) return false;
    const auto bit = blocks.find(r.message_row_id);
    if (bit == blocks.end() || bit->second.empty()) return false;
    PageMsg m;
    m.id = r.message_row_id;
    m.role = "assistant";
    m.at_ms = r.created_at;
    if (agg && !agg->content.empty()) {
        m.text = agg->content;
        m.reasoning = agg->think;
    }
    m.rounds = bit->second;
    *out = std::move(m);
    return true;
}

} // anonymous

std::vector<PageMsg> loadPage(long long pid, long long session_id, long long before_id, int limit, bool* has_more, std::string* err) {
    std::vector<PageMsg> out;
    if (has_more) *has_more = false;
    if (!ensureOpen(err)) return out;
    auto& st = midware::Store::instance();
    midware::SessionRow sess;
    if (!st.getSession(pid, std::to_string(session_id), &sess, nullptr)) return out;
    // limit = 消息条数上限;一行 = 一轮(展开成 2 条消息)→ 取 ceil(limit/2) 行。
    const int row_limit = limit > 0 ? (limit + 1) / 2 : 0;
    auto rows = st.listMessagesPage(pid, std::to_string(sess.session_id), before_id, row_limit,
                                    true, has_more, err);
    std::vector<long long> ids;
    ids.reserve(rows.size());
    for (const auto& r : rows) {
        if (std::find(ids.begin(), ids.end(), r.message_row_id) == ids.end())
            ids.push_back(r.message_row_id);
    }
    std::map<long long, TurnText> byMsg;
    RoundBlocks blocksByMsg;
    collectRoundBlocks(pid, ids, &byMsg, &blocksByMsg);
    out.reserve(rows.size() * 2);
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        const auto it = byMsg.find(r.message_row_id);
        const TurnText* agg = (it == byMsg.end()) ? nullptr : &it->second;
        // 旧版「标题劫持」遗留轮不是真实对话
        if (agg && agg->legacy_only) continue;
        out.push_back(buildPageMsg(r, agg, blocksByMsg));
        PageMsg synth;
        if (synthAssistantMsg(rows, i, r, agg, blocksByMsg, &synth))
            out.push_back(std::move(synth));
    }
    return out;
}

bool appendTurn(long long pid, long long session_id, const std::string& cid, int round_id,
                const std::string& role, const std::string& text, const std::string& status,
                std::string* err, long long* out_id, const std::string& result_summary,
                const std::string& model_id) {
    if (!ensureOpen(err)) { if (out_id) *out_id = 0; return false; }
    return midware::Store::instance().appendMessage(
        pid, session_id, cid, round_id, role, text, result_summary, model_id, err, out_id);
}

// 本轮文件变更清单（<changelist> XML）→ messagelist.file_changes。
// 转调 midware Store::setMessageFileChanges。
bool setFileChanges(long long pid, const std::string& cid, long long message_id,
                    const std::string& xml, std::string* err) {
    if (pid < 0 || cid.empty() || message_id <= 0) {
        if (err) *err = "setFileChanges: invalid pid/cid/message_id";
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().setMessageFileChanges(pid, cid, message_id, xml, err);
}

bool setTaskSteps(long long pid, const std::string& cid, long long message_id,
                  const std::string& xml, std::string* err) {
    if (pid < 0 || cid.empty() || message_id <= 0) {
        if (err) *err = "setTaskSteps: invalid pid/cid/message_id";
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().setMessageTaskSteps(pid, cid, message_id, xml, err);
}

bool setTurnUsage(long long pid, const std::string& cid, long long message_id,
                  long long usage_tokens, double performtk, std::string* err) {
    if (pid < 0 || cid.empty() || message_id <= 0) {
        if (err) *err = "setTurnUsage: invalid pid/cid/message_id";
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().setMessageUsage(pid, cid, message_id,
                                                       usage_tokens, performtk, err);
}

bool recalcTurnUsage(long long pid, const std::string& cid, long long message_id,
                     std::string* err) {
    if (pid < 0 || cid.empty() || message_id <= 0) {
        if (err) *err = "recalcTurnUsage: invalid pid/cid/message_id";
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().recalcMessageUsage(pid, cid, message_id, err);
}

bool setTurnResult(long long pid, const std::string& cid, long long message_id,
                   const std::string& result, const std::string& result_summary,
                   std::string* err) {
    if (pid < 0 || cid.empty() || message_id <= 0) {
        if (err) *err = "setTurnResult: invalid pid/cid/message_id";
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().setMessageResult(pid, cid, message_id, result,
                                                        result_summary, err);
}

std::string latestTaskSteps(long long pid, const std::string& cid, std::string* err) {
    if (pid < 0 || cid.empty()) {
        if (err) *err = "latestTaskSteps: invalid pid/cid";
        return std::string();
    }
    if (!ensureOpen(err)) return std::string();
    return midware::Store::instance().latestMessageTaskSteps(pid, cid, err);
}

bool appendOpLog(long long pid, const std::string& cid, long long message_id, int round,
                 const std::string& logtype, const std::string& content, std::string* err) {
    if (pid < 0 || cid.empty()) {
        if (err) *err = "appendOpLog: invalid pid/cid";
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().appendOpLog(pid, cid, message_id, round, logtype, content, err);
}

long long countRounds(long long pid, const std::string& cid, std::string* err) {
    if (pid < 0 || cid.empty()) {
        if (err) *err = "countRounds: invalid pid/cid";
        return -1;
    }
    if (!ensureOpen(err)) return -1;
    return midware::Store::instance().countRounds(pid, cid, err);
}

bool trimOpLogs(long long pid, int keep, long long* deleted, std::string* err) {
    if (deleted) *deleted = 0;
    if (pid < 0) { if (err) *err = "trimOpLogs: invalid pid"; return false; }
    if (keep <= 0) return true;
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().trimOpLogs(pid, keep, deleted, err);
}

void trimOpLogsByConfig(long long pid) {
    if (pid < 0) return;
    const int keep = UiConfig::loadOrDefault().retention_oplogs_max_rows;
    if (keep <= 0) return;
    std::string e;
    long long deleted = 0;
    if (!trimOpLogs(pid, keep, &deleted, &e)) {
        WriteErrorLog("oplogs trim 失败 pid=%s : %s", std::to_string(pid).c_str(), e.c_str());
        return;
    }
    if (deleted > 0) {
        Log("oplogs trim pid=%s keep=%d deleted=%s", std::to_string(pid).c_str(), keep,
            std::to_string(deleted).c_str());
    }
}

bool markClosed(long long pid, long long session_id, std::string* err) {
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().setSessionState(pid, std::to_string(session_id), "closed", err);
}

bool setMcpStatus(long long pid, long long session_id, const std::string& mcp_status,
                  std::string* err) {
    if (pid <= 0 || session_id <= 0) {
        if (err) *err = "setMcpStatus: invalid pid/session_id";
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().setSessionMcpStatus(pid, std::to_string(session_id), mcp_status, err);
}

std::string sessionTitle(long long pid, long long session_id, std::string* err) {
    if (pid < 0 || session_id <= 0) return "";
    if (!ensureOpen(err)) return "";
    midware::SessionRow row;
    if (!midware::Store::instance().getSession(pid, std::to_string(session_id), &row, nullptr)) {
        if (err) *err = "sessionTitle: 会话行不存在 pid=" + std::to_string(pid)
                      + " sid=" + std::to_string(session_id);
        return "";
    }
    return row.title;
}

bool setSessionTitleIfEmpty(long long pid, long long session_id, const std::string& title,
                            std::string* err) {
    if (title.empty() || pid < 0 || session_id <= 0) {
        if (err) *err = "setSessionTitleIfEmpty: invalid args pid=" + std::to_string(pid)
                      + " sid=" + std::to_string(session_id)
                      + " title_len=" + std::to_string(title.size());
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().renameSessionIfEmpty(pid, std::to_string(session_id), title, err);
}

int importLegacyJsonl(const std::string& sid, const std::string& cwd, long long pid,
                      long long session_id, int max_turns, std::string* err) {
    if (pid <= 0 || session_id <= 0) return 0;
    if (!ensureOpen(err)) return 0;

    auto& st = midware::Store::instance();
    {
        midware::SessionRow sess;
        if (!st.getSession(pid, std::to_string(session_id), &sess, nullptr)) return 0;
        std::vector<midware::MessageRow> probe =
            st.listMessages(pid, std::to_string(sess.session_id), 1, true, nullptr);
        if (!probe.empty()) return 0;
    }

    std::string path = cwd + "/history_" + sanitizeSidForFilename(sid) + ".jsonl";
    std::error_code ec;
    if (!std::filesystem::exists(memoc::util::utf8Path(path), ec)) {
        path = cwd + "/history.jsonl";
    }
    std::vector<ChatTurn> hist = loadSessionHistory(path, max_turns);
    if (hist.empty()) return 0;

    int n = 0;
    for (size_t i = 0; i < hist.size(); ++i) {
        const int round_id = static_cast<int>(i / 2) + 1;
        if (appendTurn(pid, session_id, sid, round_id, hist[i].role, hist[i].text,
                                  "ok", nullptr)) {
            ++n;
        }
    }

    std::error_code rec;
    std::filesystem::rename(memoc::util::utf8Path(path),
                            memoc::util::utf8Path(path + ".imported"), rec);

    Log("[midware] importLegacyJsonl sid=%s path=%s imported=%d", sid.c_str(), path.c_str(), n);
    return n;
}

SweepResult sweepNow(int log_days, int session_days, int /*orphan_log_days*/, std::string* err) {
    // M11：桌面端保留期清扫。Worker-7 适配:
    // RetentionConfig 字段集(log_days / session_days / orphan_log_days → keep_days / include_empty)
    // 字段语义不同;本 TU 把 max(log_days, session_days) → keep_days;include_empty=true。
    // 旧 SweepReport(log_rows_deleted / sessions_deleted / log_dirs_trashed / orphan_rows_deleted / vacuumed)
    // 新 SweepReport(sessions_deleted / messages_deleted / rounds_deleted / toolcalls_deleted /
    //   oplogs_deleted / projects_visited) —— 字段差异在本 TU 做映射。
    SweepResult r;
    if (err) err->clear();
    if (!ensureOpen(err)) return r;

    midware::RetentionConfig cfg;
    cfg.keep_days    = std::max(log_days, session_days);
    cfg.include_empty = true;

    const midware::SweepReport rep = midware::Store::instance().sweep(cfg, err);
    r.log_rows_deleted  = rep.oplogs_deleted + rep.toolcalls_deleted + rep.rounds_deleted;
    r.sessions_deleted  = rep.sessions_deleted;
    r.log_dirs_trashed  = rep.projects_visited;
    r.orphan_rows_deleted = rep.messages_deleted;
    // 新 sweep 不返 vacuumed 标志
    r.vacuumed          = 0;
    return r;
}

// 清理已删会话：cfg.keep_days=0 表示全部；PurgeStat 新旧字段按表名映射（旧六表 ↔ 新计数：
// sessions_deleted/messages_deleted/rounds_deleted/toolcalls_deleted/oplogs_deleted/projects_visited）。
// project_id：项目 id；out：出参（统计，subagentlist 新版未追踪恒 0）；err：出参（错误描述）。
bool purgeDeletedSessions(long long project_id, bool /*drop_conversations*/, PurgeStat* out,
                          std::string* err) {
    if (err) err->clear();
    if (!ensureOpen(err)) return false;
    midware::Store::PurgeStat st;
    midware::RetentionConfig cfg;
    cfg.keep_days    = 0;
    cfg.include_empty = true;
    const bool ok = midware::Store::instance().purgeDeletedSessions(cfg, &st, err);
    if (ok && out) {
        out->messagelist     = st.messages;
        out->roundlist       = st.rounds;
        out->toolcalls       = st.toolcalls;
        out->oplogs          = st.oplogs;
        out->subagentlist    = 0;
        out->conversationlist = st.sessions;
    }
    return ok;
}

// ---- 会话消息队列（messagequeuelist）----
// 入队追加队尾（不插队）；消费取出即删 ⇒ 已发生/正在发生的自然不在列表里。
long long addQueueItem(long long pid, long long session_id, long long mid, int msgtype,
                       const std::string& message, std::string* err) {
    if (pid < 0 || session_id <= 0) {
        if (err) *err = "addQueueItem: invalid pid/session_id";
        return 0;
    }
    if (!ensureOpen(err)) return 0;
    return midware::Store::instance().addQueueItem(pid, session_id, mid, msgtype, message, err);
}

std::vector<QueueItem> listQueueItems(long long pid, long long session_id, std::string* err) {
    std::vector<QueueItem> out;
    if (pid < 0 || session_id <= 0) {
        if (err) *err = "listQueueItems: invalid pid/session_id";
        return out;
    }
    if (!ensureOpen(err)) return out;
    const auto rows = midware::Store::instance().listQueueItems(pid, session_id, err);
    out.reserve(rows.size());
    for (const auto& r : rows) {
        QueueItem q;
        q.id          = r.id;
        q.mid         = r.mid;
        q.msgtype     = r.msgtype;
        q.msgflag     = r.msgflag;
        q.message     = r.message;
        q.createts    = r.created_at;
        q.lastupdate  = r.last_update;
        q.sort        = r.sort;
        out.push_back(std::move(q));
    }
    return out;
}

bool updateQueueItem(long long pid, long long session_id, long long id,
                     const std::string& message, std::string* err) {
    if (pid < 0 || session_id <= 0 || id <= 0) {
        if (err) *err = "updateQueueItem: invalid args";
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().updateQueueItem(pid, session_id, id, message, err);
}

bool setQueueFlag(long long pid, long long session_id, long long id, int msgflag, std::string* err) {
    if (pid < 0 || session_id <= 0 || id <= 0) {
        if (err) *err = "setQueueFlag: invalid args";
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().setQueueFlag(pid, session_id, id, msgflag, err);
}

bool removeQueueItem(long long pid, long long session_id, long long id, std::string* err) {
    if (pid < 0 || session_id <= 0 || id <= 0) {
        if (err) *err = "removeQueueItem: invalid args";
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().removeQueueItem(pid, session_id, id, err);
}

bool removeQueueItems(long long pid, long long session_id, const std::vector<long long>& ids,
                      std::string* err) {
    if (pid < 0 || session_id <= 0) {
        if (err) *err = "removeQueueItems: invalid args";
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().removeQueueItems(pid, session_id, ids, err);
}

bool setTurnInsertMsg(long long pid, long long session_id, long long message_id,
                       const std::string& insert_msg, std::string* err) {
    if (pid < 0 || session_id <= 0 || message_id <= 0) {
        if (err) *err = "setTurnInsertMsg: invalid args";
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().setRoundInsertMsg(pid, session_id, message_id, insert_msg, err);
}

} // namespace midware::session_store
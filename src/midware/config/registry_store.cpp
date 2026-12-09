// midware/registry_store.cpp —— 工作区 / 项目 / 会话行 → 共用 SQLite（见 registry_store.h 纪律块）
// Worker-7 迁移:全部 Storage 入口走 midware::Store::instance()。
#include "registry_store.h"

#include "session_store.h"  // ensureOpen（复用同一个幂等 open）

#include "midware/_util/midware_storage.h"   // midware::Store / WorkspaceRow / ProjectRow / SessionRow
#include "storage/product/bridge/facade/storage.h"  // agent::storage::Storage（agentlist：agent_id → 名字）
#include "utils/support/json_mini.h"         // 读 conversationlist.config 里的 model_id（= mid）

#include <string>
#include <vector>

namespace midware::registry_store {

// ---------------- 行翻译 ----------------
// 三个 translate* 是「storage 类型 → 本头纯值类型」的唯一转换点；别在调用处手抄字段。

namespace {

WorkspaceInfo toWs(const midware::WorkspaceRow& r) {
    WorkspaceInfo w;
    w.workspace_id = r.workspace_id;
    w.name         = r.name;
    w.sort_order   = r.sort_order;
    w.created_at   = r.created_at;
    w.last_open_at = r.last_open_at;
    return w;
}

ProjectInfo toProj(const midware::ProjectRow& r) {
    ProjectInfo p;
    p.project_id      = r.project_id;
    p.workspace_id    = r.workspace_id;
    p.path            = r.path;
    p.path_key        = r.path_key;
    p.display_name    = r.display_name;
    p.root_dir        = r.root_dir;
    p.session_count   = r.session_count;
    p.created_at      = r.created_at;
    p.last_open_at    = r.last_open_at;
    p.last_session_at = r.last_session_at;
    p.missing         = r.missing;
    return p;
}

SessionInfo toSess(const midware::SessionRow& r) {
    SessionInfo s;
    s.session_id     = r.session_id;
    s.conversation_id = r.conversation_id;
    s.project_id     = r.project_id;
    s.title          = r.title;
    s.title_locked   = r.title_locked;
    s.agent_id       = r.agent_id;
    // 🔴 agent_name 是**派生值**：由 agent_id 反查 registry.db.agentlist 得出（回包给前端用）。
    //    查不到 ⇒ 空串（不编名字）。
    if (s.agent_id > 0) {
        agent::storage::model::entity::AgentRow arow;
        std::string aerr;
        if (agent::storage::Storage::instance().agents().getAgent(s.agent_id, &arow, &aerr)) {
            s.agent_name = arow.agent_name;
        }
    }
    s.cwd            = r.cwd;
    s.state          = r.state;
    s.round_count    = r.round_count;
    s.created_at     = r.created_at;
    s.updated_at     = r.updated_at;
    s.has_exit_code  = r.has_exit_code;
    s.exit_code      = r.exit_code;
    s.window_id      = r.window_id;
    s.mcp_status     = r.mcp_status;
    s.conv_status    = r.conv_status;
    return s;
}

} // anonymous

// ---------------- 生命周期 ----------------

    // 复用 session_store 的幂等 open（内含串行化 mutex）—— 两个 TU 必须开**同一个** Storage，
    // 各自建锁会在首次并发 open 时双重 open（registry 连接被 close 又重开）。
bool ensureOpen(std::string* err) {
    return session_store::ensureOpen(err);
}

// ---------------- 工作区 ----------------

std::vector<WorkspaceInfo> listWorkspaces() {
    std::vector<WorkspaceInfo> out;
    if (!ensureOpen(nullptr)) return out;
    for (const auto& r : midware::Store::instance().listWorkspaces())
        out.push_back(toWs(r));
    return out;
}

bool addWorkspace(const std::string& name, WorkspaceInfo* out, std::string* err) {
    if (name.empty()) { if (err) *err = "addWorkspace: 空名称"; return false; }
    if (!ensureOpen(err)) return false;
    auto& st = midware::Store::instance();
    const long long id = st.ensureWorkspace(name, err);
    if (id <= 0) return false;
    if (!out) return true;
    for (const auto& r : st.listWorkspaces()) {
        if (r.workspace_id == id) { *out = toWs(r); return true; }
    }
    if (err) *err = "addWorkspace: 创建后回读不到工作区行";
    return false;
}

bool renameWorkspace(long long workspace_id, const std::string& name) {
    if (workspace_id <= 0 || name.empty()) return false;
    if (!ensureOpen(nullptr)) return false;
    return midware::Store::instance().renameWorkspace(workspace_id, name, nullptr);
}

DeleteWsResult deleteWorkspace(long long workspace_id, long long* project_count, std::string* err) {
    if (project_count) *project_count = 0;
    if (!ensureOpen(err)) return DeleteWsResult::Error;
    long long cnt = 0;
    const auto s = midware::Store::instance().deleteWorkspace(workspace_id, &cnt, err);
    if (project_count) *project_count = cnt;
    switch (s) {
        case midware::DeleteWorkspaceStatus::Ok:               return DeleteWsResult::Ok;
        case midware::DeleteWorkspaceStatus::DefaultWorkspace: return DeleteWsResult::DefaultWorkspace;
        case midware::DeleteWorkspaceStatus::NotFound:         return DeleteWsResult::NotFound;
        case midware::DeleteWorkspaceStatus::NotEmpty:         return DeleteWsResult::NotEmpty;
        case midware::DeleteWorkspaceStatus::Error:            break;
    }
    return DeleteWsResult::Error;
}

// ---------------- 项目 ----------------

std::vector<ProjectInfo> listProjects(long long workspace_id) {
    std::vector<ProjectInfo> out;
    if (!ensureOpen(nullptr)) return out;
    for (const auto& r : midware::Store::instance().listProjects(workspace_id, nullptr))
        out.push_back(toProj(r));
    return out;
}

bool getProject(long long project_id, ProjectInfo* out) {
    if (!out || project_id <= 0) return false;
    if (!ensureOpen(nullptr)) return false;
    midware::ProjectRow r;
    if (!midware::Store::instance().getProject(project_id, &r, nullptr)) return false;
    *out = toProj(r);
    return true;
}

bool addProject(long long workspace_id, const std::string& path, const std::string& display_name,
                ProjectInfo* out, std::string* err) {
    if (path.empty()) { if (err) *err = "addProject: 空路径"; return false; }
    if (!ensureOpen(err)) return false;
    auto& st = midware::Store::instance();
    const long long id = st.ensureProject(workspace_id, path, display_name, err);
    if (id <= 0) return false;
    if (!out) return true;
    midware::ProjectRow r;
    if (!st.getProject(id, &r, err)) {
        if (err) *err = "addProject: 创建后回读不到项目行";
        return false;
    }
    *out = toProj(r);
    return true;
}

bool renameProject(long long project_id, const std::string& display_name) {
    if (project_id <= 0 || display_name.empty()) return false;
    if (!ensureOpen(nullptr)) return false;
    return midware::Store::instance().renameProject(project_id, display_name, nullptr);
}

bool moveProject(long long project_id, long long workspace_id) {
    if (project_id <= 0 || workspace_id <= 0) return false;
    if (!ensureOpen(nullptr)) return false;
    return midware::Store::instance().moveProject(project_id, workspace_id, nullptr);
}

bool deleteProject(long long project_id, std::string* err, std::string* /*warning*/) {
    if (project_id <= 0) { if (err) *err = "deleteProject: 无效 project_id"; return false; }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().deleteProject(project_id, err);
}

bool projectStats(long long project_id, long long* sessions, long long* messages, long long* bytes,
                  std::string* err) {
    if (sessions) *sessions = 0;
    if (messages) *messages = 0;
    if (bytes) *bytes = 0;
    if (project_id <= 0) { if (err) *err = "projectStats: 无效 project_id"; return false; }
    if (!ensureOpen(err)) return false;
    auto s = midware::Store::instance().projectStats(project_id, err);
    if (sessions) *sessions = s.sessions;
    if (messages) *messages = s.messages;
    if (bytes) *bytes = s.bytes;
    return true;
}

// ---------------- 会话行 ----------------

std::vector<SessionInfo> listSessions(long long project_id, bool include_deleted) {
    std::vector<SessionInfo> out;
    if (project_id < 0 || !ensureOpen(nullptr)) return out;
    for (const auto& r : midware::Store::instance().listSessions(project_id, nullptr, include_deleted))
        out.push_back(toSess(r));
    return out;
}

bool findSessionByConversation(long long project_id, const std::string& conversation_id,
                               SessionInfo* out) {
    if (!out || project_id < 0 || conversation_id.empty()) return false;
    if (!ensureOpen(nullptr)) return false;
    midware::SessionRow r;
    if (!midware::Store::instance().findSessionByConversation(project_id, conversation_id, &r, nullptr))
        return false;
    *out = toSess(r);
    return true;
}

bool deleteSessionByConversation(long long project_id, const std::string& conversation_id,
                                 std::string* err) {
    if (project_id < 0 || conversation_id.empty()) {
        if (err) *err = "deleteSession: 缺 project_id 或 conversation_id";
        return false;
    }
    if (!ensureOpen(err)) return false;
    auto& st = midware::Store::instance();
    midware::SessionRow r;
    if (!st.findSessionByConversation(project_id, conversation_id, &r, nullptr)) {
        if (err) *err = "deleteSession: 该 conversation_id 在本项目下不存在";
        return false;
    }
    // sid 在适配层是 string 类型(由 conversationId 字符串给出)
    std::string sid_str = std::to_string(r.session_id);
    // 真删：会话行 + 5 张子表行（messagelist/roundlist/toolcalls/oplogs/subagentlist）。
    const bool ok = st.purgeSession(project_id, sid_str, err);
    if (ok) st.syncSessionCount(project_id, nullptr);
    return ok;
}

bool renameSessionByConversation(long long project_id, const std::string& conversation_id,
                                 const std::string& title) {
    if (project_id < 0 || conversation_id.empty() || title.empty()) return false;
    if (!ensureOpen(nullptr)) return false;
    auto& st = midware::Store::instance();
    midware::SessionRow r;
    if (!st.findSessionByConversation(project_id, conversation_id, &r, nullptr)) return false;
    return st.renameSession(project_id, std::to_string(r.session_id), title, nullptr);
}

// 写会话对话状态（conversationlist.status）：0=挂起｜1=对话中｜2=已收口。
// session_row_id = conversationlist.id（行号；见 SessionInfo::session_id）。
bool setSessionStatus(long long project_id, long long session_row_id, int status,
                      std::string* err) {
    if (project_id < 0) {
        if (err) *err = "setSessionStatus: 无效 project_id";
        return false;
    }
    if (session_row_id <= 0) {
        if (err) *err = "setSessionStatus: 无效会话行号";
        return false;
    }
    if (!ensureOpen(err)) return false;
    return midware::Store::instance().updateSessionStatus(
        project_id, std::to_string(session_row_id), status, err);
}

bool setSessionComposer(long long project_id, const std::string& conversation_id,
                        const std::string& composer_json, std::string* err) {
    if (project_id < 0 || conversation_id.empty()) {
        if (err) *err = "setSessionComposer: 缺 project_id 或 conversation_id";
        return false;
    }
    if (!ensureOpen(err)) return false;
    auto& st = midware::Store::instance();
    midware::SessionRow r;
    if (!st.findSessionByConversation(project_id, conversation_id, &r, nullptr)) {
        if (err) *err = "setSessionComposer: 该 conversation_id 在本项目下不存在";
        return false;
    }
    return st.setSessionComposer(project_id, std::to_string(r.session_id), composer_json, err);
}

// 会话绑定的模型：**模型行主键**（registry.db models.mid，自增）。
// 🔴 键名仍叫 config["model_id"]（历史数据兼容），但值语义是 mid（整数），不是模型名字符串。
bool setSessionModelId(long long project_id, const std::string& conversation_id,
                       long long mid, std::string* err) {
    if (project_id < 0 || conversation_id.empty()) {
        if (err) *err = "setSessionModelId: 缺 project_id 或 conversation_id";
        return false;
    }
    if (!ensureOpen(err)) return false;
    auto& st = midware::Store::instance();
    midware::SessionRow r;
    if (!st.findSessionByConversation(project_id, conversation_id, &r, nullptr)) {
        if (err) *err = "setSessionModelId: 该 conversation_id 在本项目下不存在";
        return false;
    }
    return st.setSessionModelId(project_id, std::to_string(r.session_id), mid, err);
}

namespace {

// config.$.composer ⇒ 草稿 JSON 文本。
// 写侧：空草稿 = **删键**；非空 = 存对象/数组。
// 读侧：键不存在 / 值是空串 / 值不是合法 JSON 对象 ⇒ 一律回 "{}"（不是空串 —— 空串会被读侧当非法 JSON ⇒ 每次打开会话刷一条 warn）。
std::string composerJsonOf(const std::string& config) {
    try {
        const json_mini::Value cfg = json_mini::parse(config);
        const json_mini::Value* cv = cfg.get("composer");
        if (!cv) return "{}";
        if (cv->type == json_mini::Value::Obj || cv->type == json_mini::Value::Arr) {
            std::string out;
            json_mini::dump(*cv, out);
            return out;
        }
        // 历史数据里 composer 可能是「普通字符串」（老 setJsonOrStr 的兜底分支）⇒
        // 只有它本身是合法 JSON 对象时才当草稿，否则一律当空草稿。
        if (cv->type == json_mini::Value::String && !cv->str.empty()) {
            const json_mini::Value inner = json_mini::parse(cv->str);
            if (inner.isObject() || inner.isArray()) {
                std::string out;
                json_mini::dump(inner, out);
                return out;
            }
        }
        return "{}";
    } catch (...) {
        return "{}";
    }
}

// config.$.model_id ⇒ 模型行主键 mid（缺失 / 非法 ⇒ 0）。
long long modelIdOf(const std::string& config) {
    try {
        const json_mini::Value cfg = json_mini::parse(config);
        const json_mini::Value* mv = cfg.get("model_id");
        if (mv && mv->type == json_mini::Value::Number) return static_cast<long long>(mv->num);
    } catch (...) {
    }
    return 0;
}

}  // namespace

bool sessionEditState(long long project_id, const std::string& conversation_id,
                      std::string* composer_json, long long* model_mid, std::string* err) {
    if (project_id < 0 || conversation_id.empty()) {
        if (err) *err = "sessionEditState: 缺 project_id 或 conversation_id";
        return false;
    }
    if (!ensureOpen(err)) return false;
    auto& st = midware::Store::instance();
    midware::SessionRow r;
    if (!st.findSessionByConversation(project_id, conversation_id, &r, nullptr)) {
        if (err) *err = "sessionEditState: 该 conversation_id 在本项目下不存在";
        return false;
    }
    // midware 适配层 composer / model_id 是分开 setter(write-through 到 conversationlist.config),
    // 不再调 sessionEditState(pid,sid,state) —— 该 API 只写"会话状态"列,
    // 而本 wrapper 的语义是"同时更新 composer 和 model_id"。
    // 🔴 调用方传了非空草稿 = 「要写」；传空 = 「要读」—— 两种语义不能混，否则读回会覆盖写入值。
    const bool want_write = composer_json && !composer_json->empty();
    if (want_write) {
        if (!st.setSessionComposer(project_id, std::to_string(r.session_id), *composer_json, err)) {
            return false;
        }
    } else if (composer_json) {
        // 🔴 出参**必须回填**（历史实现从未赋值 ⇒ load_session_draft 的草稿恒空 ⇒ 每次打开会话刷 warn）。
        *composer_json = composerJsonOf(r.config);
    }
    if (model_mid) {
        *model_mid = modelIdOf(r.config);
    }
    return true;
}

bool loadHistory(long long project_id, const std::string& conversation_id, int max_turns,
                 std::vector<HistoryTurn>* out, std::string* err) {
    if (out) out->clear();
    if (project_id < 0 || conversation_id.empty()) {
        if (err) *err = "loadHistory: 缺 project_id / conversation_id";
        return false;
    }
    SessionInfo s;
    if (!findSessionByConversation(project_id, conversation_id, &s)) {
        if (err) *err = "loadHistory: 该 conversation_id 在本项目下不存在";
        return false;
    }
    if (!out) return true;
    for (const auto& t : session_store::load(project_id, s.session_id, max_turns, nullptr)) {
        HistoryTurn h;
        h.role  = t.role;
        h.text  = t.text;
        h.at_ms = t.at_ms;
        out->push_back(std::move(h));
    }
    return true;
}

// 读历史分页：按 before_id 取一页消息 + 轮次明细（usage = 该轮 token 用量明细，
// 供前端轮次徽标算上下文占用；insert_msg = 用户「插入」的补充信息，对话区单独展示）。
// project_id/conversation_id：定位会话；before_id：游标；max_msgs：条数；has_more：出参。
bool loadHistoryPage(long long project_id, const std::string& conversation_id,
                     long long before_id, int max_msgs, bool* has_more,
                     std::vector<HistoryTurn>* out, std::string* err) {
    if (out) out->clear();
    if (has_more) *has_more = false;
    if (project_id < 0 || conversation_id.empty()) {
        if (err) *err = "loadHistoryPage: 缺 project_id / conversation_id";
        return false;
    }
    SessionInfo s;
    if (!findSessionByConversation(project_id, conversation_id, &s)) {
        if (err) *err = "loadHistoryPage: 该 conversation_id 在本项目下不存在";
        return false;
    }
    if (!out) return true;
    for (const auto& m : session_store::loadPage(project_id, s.session_id, before_id,
                                                 max_msgs, has_more, nullptr)) {
        HistoryTurn h;
        h.id    = m.id;
        h.role  = std::move(m.role);
        h.text  = std::move(m.text);
        h.reasoning = std::move(m.reasoning);
        h.at_ms = m.at_ms;
        h.rounds.reserve(m.rounds.size());
        for (const auto& r : m.rounds) {
            HistoryRound hr;
            hr.round = r.round;
            hr.text = std::move(r.text);
            hr.reasoning = std::move(r.reasoning);
            hr.usage = std::move(r.usage);
            hr.insert_msg = std::move(r.insert_msg);
            h.rounds.push_back(std::move(hr));
        }
        out->push_back(std::move(h));
    }
    return true;
}

// 读会话日志：listSessionLogs 按 conversationId + types + max 取（与旧签名对齐）。
// project_id/conversation_id：定位会话；types：日志类型过滤；max：条数上限。
// midware SessionLogRow 无 seq 字段 ⇒ l.seq 固定 0。
bool loadSessionLogs(long long project_id, const std::string& conversation_id,
                     const std::vector<std::string>& types, int max,
                     std::vector<LogEntry>* out, std::string* err) {
    if (out) out->clear();
    if (project_id < 0 || conversation_id.empty()) {
        if (err) *err = "loadSessionLogs: 缺 project_id / conversation_id";
        return false;
    }
    SessionInfo s;
    if (!findSessionByConversation(project_id, conversation_id, &s)) {
        if (err) *err = "loadSessionLogs: 该 conversation_id 在本项目下不存在";
        return false;
    }
    if (!out) return true;
    std::string e;
    // midware 适配层 listSessionLogs 用 conversationId + types + max,与旧签名对齐
    auto rows = midware::Store::instance().listSessionLogs(
        project_id, conversation_id, types, max, &e);
    if (!e.empty()) {
        if (err) *err = e;
        return false;
    }
    out->reserve(rows.size());
    for (const auto& r : rows) {
        LogEntry l;
        l.round    = r.round_id;
        l.ts_ms    = r.ts_ms;
        l.log_type = r.log_type;
        l.content  = r.content;
        l.status   = r.status;
        l.tool_name = r.tool_name;
        l.tool_input = r.tool_input;
        l.tool_ms = r.tool_ms;
        l.file_changes = r.file_changes;
        l.errormsg = r.errormsg;
        l.seq      = 0;
        l.toolcall_id = r.toolcall_id;
        l.tag = r.tag;
        out->push_back(std::move(l));
    }
    return true;
}

// 读会话树：会话行不存在 ⇒ false（与 loadSessionLogs 同口径，err 文案同形）。
bool loadSessionTree(long long project_id, const std::string& conversation_id,
                     midware::SessionTree* out, std::string* err) {
    if (out) { out->messages.clear(); out->rounds.clear(); out->tools.clear(); out->events.clear(); }
    if (project_id < 0 || conversation_id.empty()) {
        if (err) *err = "loadSessionTree: 缺 project_id / conversation_id";
        return false;
    }
    SessionInfo s;
    if (!findSessionByConversation(project_id, conversation_id, &s)) {
        if (err) *err = "loadSessionTree: 该 conversation_id 在本项目下不存在";
        return false;
    }
    if (!out) return true;
    std::string e;
    if (!midware::Store::instance().listSessionTree(project_id, conversation_id, out, &e)) {
        if (!e.empty() && err) *err = e;
        return false;
    }
    return true;
}

    // 🔴 project_id=0 合法 —— 未指定项目（活跃工作区的未指定项目库 <root>/<ws>/0/project.db）。
bool createSessionInProject(long long project_id, const std::string& conversation_id,
                            const std::string& title, const std::string& agent_name,
                            const std::string& cwd, int window_id,
                            SessionInfo* out, std::string* err) {
    if (project_id < 0 || conversation_id.empty()) {
        if (err) *err = "createSessionInProject: 缺 project_id 或 conversation_id";
        return false;
    }
    if (!ensureOpen(err)) return false;
    auto& st = midware::Store::instance();

    midware::SessionRow existing;
    if (st.findSessionByConversation(project_id, conversation_id, &existing, nullptr)) {
        std::string e;
        st.setSessionState(project_id, std::to_string(existing.session_id), "active", &e);
        st.touchProjectSession(project_id, nullptr);
        if (out) {
            midware::SessionRow fresh;
            if (st.findSessionByConversation(project_id, conversation_id, &fresh, nullptr)) existing = fresh;
            *out = toSess(existing);
        }
        return true;
    }

    midware::SessionSpec spec;
    spec.project_id      = project_id;
    spec.conversation_id = conversation_id;
    spec.title           = title;
    // 🔴 agent_name 是**名字**；落库存 **agent_id**（registry.db.agentlist 的自增 id）。
    spec.agent_id        = agent::storage::Storage::instance().agents().agentIdByName(agent_name);
    spec.cwd             = cwd;
    spec.window_id       = window_id;
    spec.mcp_status      = "off";
    const long long sid = st.createSession(spec, err);
    if (sid <= 0) return false;
    st.syncSessionCount(project_id, nullptr);
    st.touchProjectSession(project_id, nullptr);
    if (!out) return true;
    midware::SessionRow r;
    if (!st.getSession(project_id, std::to_string(sid), &r, nullptr)) {
        if (err) *err = "createSessionInProject: 创建后回读不到会话行";
        return false;
    }
    *out = toSess(r);
    return true;
}

// ---------------- reveal_project 用 ----------------

bool projectPathForReveal(long long project_id, std::string* path, bool* missing) {
    if (path) path->clear();
    if (missing) *missing = false;
    ProjectInfo p;
    if (!getProject(project_id, &p)) return false;
    if (path) *path = p.path;
    if (missing) *missing = p.missing;
    return true;
}

std::string projectDbPathOf(long long project_id) {
    if (project_id < 0 || !ensureOpen(nullptr)) return std::string();
    if (project_id == 0) {
        return midware::Store::instance().inboxDbPath();
    }
    return midware::Store::instance().projectDbPath(project_id);
}

} // namespace midware::registry_store
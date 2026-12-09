// session_registry.cpp —— SessionRegistry 实现（会话行落共用 SQLite）
#include "../_util/midware.h"
#include "agent_config.h"
#include "session_store.h"      // WS-B：接共用 SQLite（attach/load/importLegacyJsonl）
#include "../_util/midware_internal.h"   // tryParseWindowIdPrefix
#include "../_util/session_teardown.h"    // teardownSessionScopedState（各层 per-session 状态统一回收）
#include "../http/http_events.h"          // HttpEventsServer::clearSessionStream（释放 WS 环形缓冲）
#include <chrono>
#include <algorithm>
#include <string>

namespace midware {

// ==================== Session Registry（单进程多 session） ====================
// 全局单例；midware 内唯一。按 sessionId 存 SessionEntry。
SessionRegistry& SessionRegistry::instance() {
    static SessionRegistry inst;
    return inst;
}

std::string SessionRegistry::createSession(const std::string& session_id) {
    if (session_id.empty()) return "";
    auto it = sessions_.find(session_id);
    if (it != sessions_.end()) {
        if (it->second) session_store::trimOpLogsByConfig(it->second->db_project_id);
        return session_id;
    }
    auto e = std::make_shared<SessionEntry>();
    e->session_id = session_id;
    e->registry_sid = session_id;
    e->started_at_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    {
        AgentConfig& cfg = AgentConfig::instance();
        cfg.ensureLoaded();
        const std::string cwd = cfg.cwdFor(session_id);
        int wid = 0;
        tryParseWindowIdPrefix(session_id, wid);
        const std::string agent_name = cfg.st.default_main_agent;
        std::string err;
        if (session_store::attach(session_id, cwd, wid, "off", agent_name,
                                  &e->db_project_id, &e->db_session_id, &err)) {
            e->history = session_store::load(e->db_project_id, e->db_session_id,
                                             cfg.history_max_turns, &err);
            int imported = session_store::importLegacyJsonl(session_id, cwd, e->db_project_id,
                                                            e->db_session_id,
                                                            cfg.history_max_turns, &err);
            if (imported > 0) {
                e->history = session_store::load(e->db_project_id, e->db_session_id,
                                                 cfg.history_max_turns, &err);
            }
            Log("[midware] create_session 接库 sid=%s pid=%lld sid_int=%lld imported=%d history=%zu",
                session_id.c_str(), e->db_project_id, e->db_session_id, imported,
                e->history.size());
        } else {
            Log("[midware] create_session 接库失败 sid=%s err=%s（回退内存历史为空）",
                session_id.c_str(), err.c_str());
        }
    }
    sessions_[session_id] = e;
    return session_id;
}

std::shared_ptr<SessionEntry> SessionRegistry::getSession(const std::string& session_id) {
    if (session_id.empty()) return nullptr;
    auto it = sessions_.find(session_id);
    if (it == sessions_.end()) return nullptr;
    return it->second;
}

bool SessionRegistry::destroySession(const std::string& session_id) {
    if (session_id.empty()) return false;
    auto it = sessions_.find(session_id);
    if (it == sessions_.end()) return false;
    TeardownEntry(it->second);
    // 各层 per-session 状态的统一回收（收集器表 / 队列泵计数）—— 会话销毁的唯一出口。
    teardownSessionScopedState(session_id);
    sessions_.erase(it);
    // 会话没了 ⇒ 它的 WS 环形缓冲也该释放（否则 2000 帧 / 2MB 一直挂着）。
    // 🔴 clear 不重置 seq 计数器 ⇒ 同 sid 被复用时序号继续单调，客户端不会误判跳号。
    HttpEventsServer::instance().clearSessionStream(session_id);
    return true;
}

std::vector<std::shared_ptr<SessionEntry>> SessionRegistry::listSessions() {
    std::vector<std::shared_ptr<SessionEntry>> out;
    out.reserve(sessions_.size());
    for (auto& kv : sessions_) out.push_back(kv.second);
    std::sort(out.begin(), out.end(), [](const std::shared_ptr<SessionEntry>& a,
                                         const std::shared_ptr<SessionEntry>& b) {
        return a->started_at_ms < b->started_at_ms;
    });
    return out;
}

int SessionRegistry::destroyByWindow(int window_id) {
    if (window_id <= 0) return 0;
    std::string prefix = std::to_string(window_id) + "_";
    int n = 0;
    for (auto it = sessions_.begin(); it != sessions_.end(); ) {
        bool match = (it->second->window_id == window_id);
        if (!match && it->first.size() > prefix.size() &&
            it->first.compare(0, prefix.size(), prefix) == 0) {
            match = true;
        }
        if (match) {
            Log("destroyByWindow window=%d sid=%s", window_id, it->first.c_str());
            TeardownEntry(it->second);
            teardownSessionScopedState(it->first);
            HttpEventsServer::instance().clearSessionStream(it->first);
            it = sessions_.erase(it);
            n++;
        } else {
            ++it;
        }
    }
    return n;
}

void SessionRegistry::setSessionWindow(const std::string& session_id, int window_id) {
    if (session_id.empty() || window_id <= 0) return;
    auto it = sessions_.find(session_id);
    if (it == sessions_.end()) return;
    it->second->window_id = window_id;
}

void SessionRegistry::TeardownEntry(const std::shared_ptr<SessionEntry>& e) {
    if (!e) return;
    BackgroundTeardown::instance().enqueue(e);
    // 新架构:planner/tools/mcp 句柄不在 SessionEntry,改由 BackgroundTeardown worker
    // 调 Agent::instance().destroySession(sid) 注销。
    e->pending_task.clear();
    e->current_task.clear();
    e->req_id = 0;
    e->cancelled = false;
}

} // namespace midware

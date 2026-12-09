// product/agent.cpp —— Agent 总入口实现(session 注册表)
#include "product/agent.h"

#include "infra/infra.h"
#include "product/core/core.h"
#include "product/dialog/dialog.h"
#include "product/dialog/dialog_session.h"
#include "product/prompt/prompt.h"
#include "product/round/round.h"
#include "product/subagent/sub_agent_registry.h"
#include "product/subagent/sub_agent_tools.h"

namespace agent::product {

// 本线程的 active session:每个 run 线程各指各的(并发会话不串台)。
thread_local std::string Agent::active_sid_;

Agent& Agent::instance() {
    static Agent s;
    return s;
}

// 析构只收 session:Infra 静态对象后构造先析构,此时再 shutdown() 会二次释放 Manager
Agent::~Agent() { shutdownSessions(); }

bool Agent::init(std::string* err) {
    if (!agent::infra::Infra::instance().ok()) {
        if (!agent::infra::Infra::instance().init(err)) return false;
    }
    // 注册 10 个子 Agent 调度工具:执行器挂到 ToolsManager,定义进进程级 builtin 基线。
    // 🔴 必须在 Infra.init 之后(tools() 在未初始化时是空指针)。
    subagent::registerSubAgentTools();
    ok_ = true;
    return true;
}

void Agent::shutdown() {
    // 🔴 **顺序必须是「先取消子 Agent，再销毁 session」**。
    //    反过来会 use-after-free：shutdownSessions() 把子 Agent 的 child session
    //    析构掉，而子 Agent 线程还在跑（正拿着那个 Session 调 Core/LLM）
    //    ⇒ 访问已释放对象 ⇒ 0xC0000005（真 LLM 并行场景实测崩过）。
    //    先 shutdownSubAgents() 会「取消 + join 全部 worker 线程」⇒ 线程都退了再销毁才安全。
    subagent::shutdownSubAgents();
    shutdownSessions();
    agent::infra::Infra::instance().shutdown();
    ok_ = false;
}

void Agent::shutdownSessions() {
    std::unordered_map<std::string, std::unique_ptr<Session>> dump;
    {
        std::lock_guard<std::mutex> g(sessions_mu_);
        dump.swap(sessions_);
        active_sid_.clear();
    }
    // 🔴 shutdown() 会 join worker 线程,worker 又会回调 Agent(取 session)
    //    ⇒ 必须在锁外做,否则自死锁。
    for (auto& kv : dump) {
        if (kv.second) kv.second->shutdown();
    }
}

Session& Agent::createSession(const std::string& sid) {
    std::lock_guard<std::mutex> g(sessions_mu_);
    auto it = sessions_.find(sid);
    if (it == sessions_.end()) {
        std::string err;
        auto s = std::make_unique<Session>(sid);
        s->init(&err);
        auto [ins, _] = sessions_.emplace(sid, std::move(s));
        it = ins;
    }
    active_sid_ = sid;
    return *it->second;
}

Session* Agent::getSession(const std::string& sid) {
    std::lock_guard<std::mutex> g(sessions_mu_);
    auto it = sessions_.find(sid);
    return it == sessions_.end() ? nullptr : it->second.get();
}

void Agent::destroySession(const std::string& sid) {
    std::unique_ptr<Session> victim;
    {
        std::lock_guard<std::mutex> g(sessions_mu_);
        auto it = sessions_.find(sid);
        if (it == sessions_.end()) return;
        victim = std::move(it->second);
        sessions_.erase(it);
    }
    // 🔴 同 shutdownSessions:shutdown() 会 join worker(worker 回调 Agent)⇒ 锁外做。
    if (victim) victim->shutdown();
    if (active_sid_ == sid) active_sid_.clear();
}

std::vector<std::string> Agent::listSessionIds() const {
    std::lock_guard<std::mutex> g(sessions_mu_);
    std::vector<std::string> out;
    out.reserve(sessions_.size());
    for (const auto& kv : sessions_) out.push_back(kv.first);
    return out;
}

// 把本线程的 active session 指到 sid:并发会话各自在自己的 run 线程里调一次。
void Agent::activateSession(const std::string& sid) {
    if (sid.empty()) return;
    if (!getSession(sid)) return;
    active_sid_ = sid;
}

// 本线程当前 active session 的 sid(空 = 无)。
std::string Agent::activeSessionId() const { return active_sid_; }

Session& Agent::ensureActive() {
    if (active_sid_.empty()) {
        return createSession("__default__");
    }
    if (Session* s = getSession(active_sid_)) return *s;
    // active_sid 指向不存在的 session(异常),重置
    return createSession("__default__");
}

// 给外部(包括 midware)显式拿 active session 的 bus 句柄;
// 这是 publish/subscribe 必须走的路径,不能直接用 Agent::events() (虽然结果相同)
AgentEventBus& Agent::activeSessionBus() {
    return ensureActive().events();
}

// ---- 旧 API 转发 ----
void Agent::bindContext(const agent::infra::AgentContext& ctx) {
    Session& s = ensureActive();
    s.bindContext(ctx);
    active_sid_ = s.id();
}
void Agent::bindProject(long long pid)      { ensureActive().bindProject(pid); }
void Agent::bindConversation(long long cid) { ensureActive().bindConversation(cid); }
void Agent::bindMessage(long long msg_id)   { ensureActive().bindMessage(msg_id); }
void Agent::bindRound(long long rid)        { ensureActive().bindRound(rid); }

const agent::infra::AgentContext& Agent::context() const {
    // 旧 API 无 const-correct 的 active 访问:走 non-const 路径取 active
    return const_cast<Agent*>(this)->ensureActive().context();
}

Core&   Agent::core()   { return ensureActive().core();   }
Round&  Agent::round()  { return ensureActive().round();  }
Dialog& Agent::dialog() { return ensureActive().dialog(); }
Prompt& Agent::prompt() { return ensureActive().prompt(); }
AgentEventBus& Agent::events() {
    // 旧 API:拿**本线程** active session 的 bus(per-session 隔离)。
    // 运行期的事件发布不走这里(round.cpp 按 ctx.session_id 定位 bus);
    // 保留它是为了 agent_chat.cpp / CLI 这类旧路径不破坏。
    return ensureActive().events();
}

}  // namespace agent::product

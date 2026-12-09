// product/agent.h —— Agent 业务层总入口(session 注册表 + 兼容接口)
// midware 用 Agent::createSession/getSession/destroySession 拿 per-session 句柄。
// 旧 API(Agent::core()/bindContext/...)重定向到"active session"(本线程最近一次 createSession 的 sid)。
// 这样已有的 agent_chat.cpp / agent_smoke.cpp 等不破坏,新代码走 per-session 路径。
//
// 🔴 active session 是**线程级**而不是进程级:两个会话并发跑时,进程级单槽会被后一个
//    会话抢走 ⇒ 前一个会话的事件被投到别人的总线(流式内容跨会话串台)。
#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "infra/entity/context.h"
#include "infra/infra.h"
#include "product/event/agent_event_bus.h"
#include "product/session/session.h"

namespace agent::product {

class Core;
class Round;
class Dialog;
class Prompt;

class Agent {
public:
    static Agent& instance();

    // ---- 全局生命周期 ----
    bool init(std::string* err);
    // 显式关闭:收 session + 关 Infra(运行期调用)
    void shutdown();
    bool ok() const { return ok_; }

    // ---- Session 注册表(新 API,midware 主路径)----
    // 创建一个 session;sid 已存在则返回现有 Session&(并把 active_sid 指向它)。
    Session& createSession(const std::string& sid);
    Session* getSession(const std::string& sid);
    void     destroySession(const std::string& sid);
    std::vector<std::string> listSessionIds() const;

    // ---- 旧 API(向后兼容,重定向到 active session)----
    // 未 createSession 时,自动创建一个 "__default__" session 作为 active。
    void bindContext(const agent::infra::AgentContext& ctx);
    void bindProject(long long pid);
    void bindConversation(long long cid);
    void bindMessage(long long msg_id);
    void bindRound(long long rid);
    const agent::infra::AgentContext& context() const;

    // 把**本线程**的 active session 指向 sid(sid 不存在则不激活)。
    // 并发会话各自在自己的 run 线程里调一次 ⇒ 线程级 active 互不干扰。
    void activateSession(const std::string& sid);
    // 本线程当前 active session 的 sid(空 = 无)。
    // 🔴 子 Agent 在**同一线程**里建/销 Session 会覆盖 active 槽 ⇒ 用它存取还原。
    std::string activeSessionId() const;

    Core&   core();
    Round&  round();
    Dialog& dialog();
    Prompt& prompt();
    AgentEventBus& events();
    // 显式拿 active session 的 bus 句柄(publish/subscribe 一致走 active session)
    AgentEventBus& activeSessionBus();

    agent::infra::Infra& infra() { return agent::infra::Infra::instance(); }

private:
    Agent() = default;
    ~Agent();
    Agent(const Agent&) = delete;
    Agent& operator=(const Agent&) = delete;

    // 确保存在一个 active session(用于兼容旧 API)
    Session& ensureActive();
    // 只收 session:析构期专用(Infra 静态对象可能已析构,不能再碰)
    void shutdownSessions();

    std::unordered_map<std::string, std::unique_ptr<Session>> sessions_;
    // 会话表是多线程共享的(UI 线程 createSession / run 线程 getSession / 收尾线程 destroySession)
    mutable std::mutex sessions_mu_;
    // 本线程的 active session(sid)。进程级单槽会让并发会话串台 ⇒ 线程级。
    static thread_local std::string active_sid_;
    bool ok_ = false;
};

}  // namespace agent::product

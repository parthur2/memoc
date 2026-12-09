// midware/chat/session_status_watch.cpp —— 会话对话状态巡检 + 周期 WS 批量推送
// 真源 = 进程内运行态；库里 conversationlist.status 只是快照 ⇒ 巡检按真源重置并广播。
#include "session_status_watch.h"

#include "../_util/midware.h"
#include "../_util/util.h"
#include "../config/registry_store.h"
#include "../http/http_events.h"
#include "../../agent/product/agent.h"
#include "../../agent/product/session/session.h"
#include "../../agent/product/subagent/sub_agent_registry.h"
#include "../../agent/product/subagent/sub_agent_types.h"
#include "../../agent/product/support/error_oplog.h"
#include "storage/product/bridge/facade/storage.h"
#include "support/error_detail.h"
#include "utils/ws/ws_protocol.h"
#include "utils/support/thread_guard.h"

#include <algorithm>
#include <chrono>
#include <set>
#include <utility>

namespace midware {

namespace {

// 全部会话归属范围：所有工作区下的项目 + 未指定项目（inbox，pid=0）。
// 🔴 必须逐工作区取项目：listProjects(0) 会走 WHERE workspace_id=0 ⇒ 恒空。
std::vector<long long> allSessionScopes() {
    std::vector<long long> out;
    for (const auto& ws : registry_store::listWorkspaces())
        for (const auto& p : registry_store::listProjects(ws.workspace_id))
            out.push_back(p.project_id);
    out.push_back(0);
    return out;
}

// 目标状态：真源在跑 ⇒ 1；不在跑但库里还留着 1（陈旧，进程崩过）⇒ 2（已收口）；其余保持原值。
int targetStatusOf(bool running, int current) {
    if (running) return kConvStatusActive;
    if (current == kConvStatusActive) return kConvStatusClosed;
    return current;
}

}  // namespace

// 采集真源：逐个会话注册项问 Agent 的 Session::isRunning()。
RunningSessionList collectRunningSessions() {
    RunningSessionList out;
    auto& agent = agent::product::Agent::instance();
    for (const auto& entry : SessionRegistry::instance().listSessions()) {
        if (!entry) continue;
        auto* sess = agent.getSession(entry->registry_sid);
        if (!sess || !sess->isRunning()) continue;
        out.push_back(entry->session_id);
    }
    return out;
}

// 按真源重置库里的陈旧状态（只改「与真源不一致」的行 ⇒ 常态零写入）。
int reconcileSessionStatus(const RunningSessionList& running) {
    const std::set<std::string> want(running.begin(), running.end());
    int changed = 0;
    for (long long pid : allSessionScopes()) {
        for (const auto& s : registry_store::listSessions(pid)) {
            const int target = targetStatusOf(want.count(s.conversation_id) > 0, s.conv_status);
            if (target == s.conv_status) continue;
            std::string err;
            if (!registry_store::setSessionStatus(pid, s.session_id, target, &err)) {
                WriteErrorLog("[session_status] 重置失败 pid=%lld cid=%s : %s",
                              pid, s.conversation_id.c_str(), err.c_str());
                continue;
            }
            ++changed;
        }
    }
    return changed;
}

// 一次性广播：只列正在对话的会话（不在表里 = 不在对话中 ⇒ 前端据此自愈）。
void broadcastSessionStatus(const RunningSessionList& running) {
    std::vector<std::pair<std::string, int>> items;
    items.reserve(running.size());
    for (const auto& cid : running) items.emplace_back(cid, kConvStatusActive);
    HttpEventsServer::instance().broadcastFrame(ws::makeSessionStatus(items));
}

// 僵尸子 Agent ⇒ 落 errordata + runstatus 改失败。
// 参数：pid = 项目 id；row = 子 Agent 行；reason = 僵尸原因。返回：写成功。
bool markZombieSubAgent(long long pid, const agent::storage::model::entity::SubAgentRow& row,
                         const std::string& reason) {
    memoc::util::errdetail::ErrorDetail d;
    d.reason = reason;
    d.module = "session_status_watch";
    d.project_id = pid;
    d.conversation_id = std::to_string(row.conv_id);
    d.msg_id = row.msg_id;
    d.subid = row.subid;
    std::string e;
    auto& store = agent::storage::Storage::instance().subagents(pid);
    store.setErrorData(pid, row.subid, memoc::util::errdetail::encode(d), &e);
    store.setState(pid, row.subid, agent::product::subagent::kSubAgentFailed, reason, &e);
    // 🔴 僵尸回收原先**只写 errordata，不写 oplogs** ⇒ 错误页签里看不到。
    //    中断=是 —— 该子 Agent 已被判死，它原本承担的任务没跑完。
    agent::product::support::logErrorById(pid, row.conv_id, row.msg_id, 0,
                                           "session_status_watch.zombie", reason, true);
    return true;
}

int reconcileZombieSubAgents() {
    int fixed = 0;
    for (long long pid : allSessionScopes()) {
        std::string e;
        const auto rows = agent::storage::Storage::instance().subagents(pid).listBy(pid, 0, &e);
        if (!e.empty()) {
            WriteErrorLog("[session_status] 读子 Agent 行失败 pid=%lld : %s", pid, e.c_str());
            continue;
        }
        for (const auto& row : rows) {
            // 只处理「运行中」的僵尸：runstatus=1 但进程内注册表里没有它。
            if (row.runstatus != agent::product::subagent::kSubAgentRunning) continue;
            if (!agent::product::subagent::SubAgentRegistry::instance().statusOf(row.subid).empty()) continue;
            const std::string reason = "子 Agent 僵尸行：进程重启前遗留的运行中状态（本次进程内无此子 Agent）";
            markZombieSubAgent(pid, row, reason);
            ++fixed;
            WriteErrorLog("[session_status] 回收僵尸子 Agent pid=%lld subid=%lld conv=%lld : %s",
                          pid, row.subid, row.conv_id, reason.c_str());
        }
    }
    return fixed;
}

SessionStatusWatch& SessionStatusWatch::instance() {
    static SessionStatusWatch inst;
    return inst;
}

// 启巡检线程：幂等（已在跑则原样返回）；立刻先跑一次 tick。
void SessionStatusWatch::start(int interval_sec) {
    if (running_.load(std::memory_order_acquire)) return;
    interval_sec_ = interval_sec > 0 ? interval_sec : 30;
    running_.store(true, std::memory_order_release);
    th_ = std::thread([this] { runLoop(); });
}

// 停巡检线程：置停止位 + 唤醒等待 + join（幂等）。
void SessionStatusWatch::stop() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) return;
    {
        std::lock_guard<std::mutex> g(mu_);
    }
    cv_.notify_all();
    if (th_.joinable()) th_.join();
}

// 跑一轮巡检：采集真源 → 重置陈旧 → 回收僵尸子 Agent → 广播。
void SessionStatusWatch::tick() {
    const RunningSessionList running = collectRunningSessions();
    const int changed = reconcileSessionStatus(running);
    const int zombies = reconcileZombieSubAgents();
    broadcastSessionStatus(running);
    Log("[session_status] 巡检完成 running=%zu 重置=%d 回收僵尸子Agent=%d",
        running.size(), changed, zombies);
}

// 巡检线程主循环：每轮跑一次 tick，然后按间隔等待（可被 stop 立刻唤醒）。
void SessionStatusWatch::runLoop() {
    while (running_.load(std::memory_order_acquire)) {
        // 🔴 **必须捕获所有异常**：巡检线程里逃出去的异常 ⇒ std::terminate ⇒ **整个 memoc 进程崩**
        //   （不是巡检失败，是整个程序没了）—— 与 2026-11-01 02:53 崩溃同一条路径。
        //   兜住后：记 warn 日志 ⇒ 巡检下一轮继续跑、进程活着。
        memoc::util::thread_guard::Context gctx;
        gctx.module = "session_status_watch";
        gctx.detail = "tick";
        memoc::util::thread_guard::run(gctx, [this]() { tick(); },
            [](const std::string& module, const std::string& what) {
                WriteErrorLog("[%s] 巡检异常已兜住（进程未崩）: %s",
                              module.c_str(), what.c_str());
            });
        std::unique_lock<std::mutex> lk(mu_);
        cv_.wait_for(lk, std::chrono::seconds(interval_sec_), [this] {
            return !running_.load(std::memory_order_acquire);
        });
    }
}

}  // namespace midware

// product/subagent/sub_agent_registry.cpp —— 在飞子 Agent 注册表实现
// 注册表是进程级单例:子 Agent 在独立线程跑,父会话按 sid 找到它们并级联取消。
#include "product/subagent/sub_agent_registry.h"

#include <algorithm>
#include <chrono>

namespace agent::product::subagent {

SubAgentRegistry& SubAgentRegistry::instance() {
    static SubAgentRegistry s;
    return s;
}

void SubAgentRegistry::registerAgent(const SubAgentEntry& entry) {
    {
        std::lock_guard<std::mutex> g(mu_);
        agents_[entry.subid] = entry;
        reserved_.erase(entry.subid);
    }
    cv_.notify_all();
}

bool SubAgentRegistry::reserveSlot(long long subid, const std::string& parent_sid, int limit) {
    std::lock_guard<std::mutex> g(mu_);
    // 上限判定与占位在同一把锁内 ⇒ 两次并发 spawn 不会同时放行(TOCTOU 消除)。
    if (limit > 0 && (int)(agents_.size() + reserved_.size()) >= limit) return false;
    reserved_[subid] = parent_sid;
    return true;
}

void SubAgentRegistry::unregisterAgent(long long subid) {
    {
        std::lock_guard<std::mutex> g(mu_);
        agents_.erase(subid);
    }
    cv_.notify_all();
}

std::string SubAgentRegistry::statusOf(long long subid) const {
    std::lock_guard<std::mutex> g(mu_);
    auto it = agents_.find(subid);
    return it == agents_.end() ? std::string() : it->second.status;
}

int SubAgentRegistry::runningCount() const {
    std::lock_guard<std::mutex> g(mu_);
    // 🔴 含「已预留未登记」的名额(agent_spawn 起线程前的占位)⇒ 并发上限才是真上限。
    return (int)agents_.size() + (int)reserved_.size();
}

std::vector<long long> SubAgentRegistry::runningByParent(const std::string& parent_sid) const {
    std::lock_guard<std::mutex> g(mu_);
    std::vector<long long> out;
    for (const auto& kv : agents_) {
        if (kv.second.parent_sid == parent_sid) out.push_back(kv.first);
    }
    // 🔴 含「已预留未登记」的：agent_spawn 起线程到 registerAgent 之间有窗口期，
    //    漏了它 ⇒ agent_wait 不传 subids 时目标集合为空 ⇒ 直接空返回。
    for (const auto& kv : reserved_) {
        if (kv.second == parent_sid) out.push_back(kv.first);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<SubAgentEntry> SubAgentRegistry::runningEntriesByParent(
    const std::string& parent_sid) const {
    std::lock_guard<std::mutex> g(mu_);
    std::vector<SubAgentEntry> out;
    for (const auto& kv : agents_) {
        if (kv.second.parent_sid != parent_sid) continue;
        SubAgentEntry entry;
        entry.subid = kv.second.subid;
        entry.parent_sid = kv.second.parent_sid;
        entry.child_sid = kv.second.child_sid;
        entry.title = kv.second.title;
        entry.status = kv.second.status;
        out.push_back(entry);
    }
    return out;
}

bool SubAgentRegistry::requestCancel(long long subid, int reason) {
    std::lock_guard<std::mutex> g(mu_);
    auto it = agents_.find(subid);
    if (it == agents_.end()) return false;
    it->second.cancel_requested = true;
    it->second.cancel_reason = reason;
    if (it->second.cancel_hook) it->second.cancel_hook();
    cv_.notify_all();
    return true;
}

bool SubAgentRegistry::isCancelRequested(long long subid) const {
    std::lock_guard<std::mutex> g(mu_);
    auto it = agents_.find(subid);
    if (it == agents_.end()) return false;
    return it->second.cancel_requested;
}

int SubAgentRegistry::cancelReason(long long subid) const {
    std::lock_guard<std::mutex> g(mu_);
    auto it = agents_.find(subid);
    if (it == agents_.end()) return kCancelNone;
    return it->second.cancel_reason;
}

int SubAgentRegistry::cancelByParent(const std::string& parent_sid) {
    int n = 0;
    std::lock_guard<std::mutex> g(mu_);
    for (auto& kv : agents_) {
        if (kv.second.parent_sid != parent_sid) continue;
        kv.second.cancel_requested = true;
        kv.second.cancel_reason = kCancelByParent;
        if (kv.second.cancel_hook) kv.second.cancel_hook();
        ++n;
    }
    cv_.notify_all();
    return n;
}

bool SubAgentRegistry::waitFor(const std::vector<long long>& subids, bool wait_any, int timeout_sec) {
    std::unique_lock<std::mutex> lk(mu_);
    // 🔴 「到达终态」= 既不在飞表里、也不在预留表里。
    //    只查 agents_ ⇒ 刚 spawn 还没 registerAgent 的子 Agent 被误判成「已完成」⇒ wait 立刻返回。
    const auto reached = [&](long long id) {
        return agents_.find(id) == agents_.end() && reserved_.find(id) == reserved_.end();
    };
    const auto anyDone = [&]() {
        for (long long id : subids) if (reached(id)) return true;
        return false;
    };
    const auto allDone = [&]() {
        for (long long id : subids) if (!reached(id)) return false;
        return true;
    };
    return cv_.wait_for(lk, std::chrono::seconds(timeout_sec > 0 ? timeout_sec : 0),
                         [&]() { return wait_any ? anyDone() : allDone(); });
}

void SubAgentRegistry::addSpawnTask(long long subid, std::shared_ptr<std::atomic<bool>> done,
                                    std::thread worker) {
    std::lock_guard<std::mutex> g(mu_);
    spawned_.push_back(SpawnTask{subid, std::move(done), std::move(worker)});
}

int SubAgentRegistry::reapSpawnedThreads() {
    std::vector<SpawnTask> finished;
    {
        std::lock_guard<std::mutex> g(mu_);
        auto it = spawned_.begin();
        while (it != spawned_.end()) {
            const bool done = it->done && it->done->load();
            if (!done) { ++it; continue; }
            finished.push_back(std::move(*it));
            it = spawned_.erase(it);
        }
    }
    for (auto& t : finished) {
        if (t.worker.joinable()) t.worker.join();
    }
    return (int)finished.size();
}

void SubAgentRegistry::shutdownAll() {
    {
        std::lock_guard<std::mutex> g(mu_);
        // 🔴 必须**同时调 cancel_hook**：只设 cancel_requested 标志，子 Agent 的 Core 收不到
        //    requestCancel() ⇒ 它会继续跑完整个 LLM 往返才退出 ⇒ 下面的 join 要等几十秒～几分钟
        //    （真 LLM 下实测退出被拖住）。cancel_hook 就是 child.requestCancel()。
        for (auto& kv : agents_) {
            kv.second.cancel_requested = true;
            if (kv.second.cancel_hook) kv.second.cancel_hook();
        }
    }
    cv_.notify_all();
    std::vector<SpawnTask> rest;
    {
        std::lock_guard<std::mutex> g(mu_);
        rest.swap(spawned_);
    }
    for (auto& t : rest) {
        if (t.worker.joinable()) t.worker.join();
    }
}

}  // namespace agent::product::subagent

namespace agent::product::subagent {

int cancelSubAgentsOf(const std::string& parent_sid) {
    return SubAgentRegistry::instance().cancelByParent(parent_sid);
}

void shutdownSubAgents() {
    SubAgentRegistry::instance().shutdownAll();
}

}  // namespace agent::product::subagent

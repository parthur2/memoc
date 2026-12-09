// background_teardown.cpp —— BackgroundTeardown 后台清理线程(新架构版)
// Session 注册表由 agent::product::Agent 持有，workerLoop 调
//   Agent::instance().destroySession(sid) 触发 Session::shutdown() (内部 cancel + 析构)。
#include "../_util/midware.h"
#include "../config/session_store.h"   // markClosed
#include "../../agent/product/agent.h"
#include "../../agent/product/session/session.h"
#include "../../agent/infra/tool/mcp/mcp_manager.h"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <unordered_map>

#ifdef _WIN32
#include <process.h>
#endif

namespace midware {

BackgroundTeardown& BackgroundTeardown::instance() {
    static BackgroundTeardown inst;
    return inst;
}

BackgroundTeardown::BackgroundTeardown() {
    worker_ = std::thread([this] { workerLoop(); });
}

BackgroundTeardown::~BackgroundTeardown() {
    shutdown();
}

void BackgroundTeardown::enqueue(std::shared_ptr<SessionEntry> entry) {
    if (!entry) return;
    Item item;
    item.registry_sid = entry->registry_sid;
    item.db_project_id = entry->db_project_id;
    item.db_session_id = entry->db_session_id;
    {
        std::lock_guard<std::mutex> g(mu_);
        queue_.push_back(std::move(item));
    }
    cv_.notify_one();
}

size_t BackgroundTeardown::pending() const {
    std::lock_guard<std::mutex> g(mu_);
    return queue_.size();
}

void BackgroundTeardown::shutdown() {
    {
        std::lock_guard<std::mutex> g(mu_);
        if (stop_) return;
        stop_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void BackgroundTeardown::workerLoop() {
    for (;;) {
        Item item;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [this] { return stop_ || !queue_.empty(); });
            if (queue_.empty()) {
                if (stop_) return;
                continue;
            }
            item = std::move(queue_.front());
            queue_.pop_front();
        }
        if (item.db_project_id >= 0 && item.db_session_id > 0) {
            try {
                std::string e;
                if (!session_store::markClosed(item.db_project_id, item.db_session_id, &e)) {
                    WriteErrorLog("BackgroundTeardown: markClosed 失败 sid=%s pid=%lld sid_int=%lld : %s",
                                  item.registry_sid.c_str(), item.db_project_id,
                                  item.db_session_id, e.c_str());
                }
            } catch (...) {
                WriteErrorLog("BackgroundTeardown: markClosed 异常 sid=%s",
                              item.registry_sid.c_str());
            }
        }
        if (!item.registry_sid.empty()) {
            // 新架构:Agent 持有 session 注册表,destroySession 触发 Session::shutdown()
            // (内部 cancel + reset 全部 unique_ptr; bus 自然析构)
            try { agent::product::Agent::instance().destroySession(item.registry_sid); }
            catch (...) {  }
        }
    }
}

// ==================== C 步:browser→window_id 镜像表(render 进程侧)================
namespace {
struct WindowMap {
    std::mutex mu;
    std::unordered_map<int, int> browser2window;
};
WindowMap& Wm() { static WindowMap w; return w; }
} // anonymous

void ProcClient_RegisterWindow(int browser_id, int window_id) {
    if (browser_id <= 0 || window_id <= 0) return;
    auto& w = Wm();
    std::lock_guard<std::mutex> g(w.mu);
    w.browser2window[browser_id] = window_id;
}

int ProcClient_GetWindowId(int browser_id) {
    if (browser_id <= 0) return 0;
    auto& w = Wm();
    std::lock_guard<std::mutex> g(w.mu);
    auto it = w.browser2window.find(browser_id);
    return (it == w.browser2window.end()) ? 0 : it->second;
}

void ProcClient_UnregisterWindow(int browser_id) {
    auto& w = Wm();
    std::lock_guard<std::mutex> g(w.mu);
    w.browser2window.erase(browser_id);
}

std::vector<std::pair<int,int>> ProcClient_ListWindows() {
    auto& w = Wm();
    std::vector<std::pair<int,int>> out;
    out.reserve(w.browser2window.size());
    {
        std::lock_guard<std::mutex> g(w.mu);
        for (const auto& kv : w.browser2window) out.push_back(kv);
    }
    return out;
}

} // namespace midware

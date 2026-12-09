// project_bridge_async.cpp —— 重读命令的后台化通道：DB 读 + JSON 拼装挪到后台线程池。
#include "project_bridge_async.h"

#include "project_bridge_internal.h"
#include "../_util/midware.h"
#include "../_util/midware_internal.h"
#include "../../utils/support/thread_guard.h"

#include "include/cef_task.h"

#include <cctype>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace midware {

namespace {

// 后台读任务：一条重读命令的全部上下文（入参已序列化成 JSON 串）。
struct ReadTask {
    std::string        cmd;
    std::string        argsJson;
    std::string        sessionId;
    int                reqId = 0;
    CefRefPtr<CefFrame> frame;
};

// 线程池并发上限：读任务只吃 IO 与 CPU、不吃锁 ⇒ 4 条够用（别开太多抢 CPU）。
constexpr int kReadWorkers = 4;

// 后台读线程池：固定 worker + 任务队列（延迟可以，但不许堵住 UI 线程）。
class ReadPool {
public:
    // 单例故意**泄漏**：进程退出时静态析构会先毁掉 mutex/condvar，
    // 而 worker 还阻塞在上面等着 ⇒ 退出瞬间踩已销毁对象。泄漏即免疫。
    static ReadPool& instance() {
        static ReadPool* p = new ReadPool();
        return *p;
    }
    void submit(ReadTask t);

private:
    void workerLoop();
    std::mutex              mu_;
    std::condition_variable cv_;
    std::deque<ReadTask>    queue_;
    bool                    started_ = false;
};

// 跑一条读命令 → 拼回包 → 把回包投回 UI 线程（前端在 UI 线程上 settle pending）。
// 参数：t = 读任务。返回：void（回包走 window.onCppResult）。
void runReadTask(const ReadTask& t) {
    std::string result;
    dispatchProjectCmdFromArgs(t.cmd, t.argsJson, t.sessionId, t.reqId, result);
    if (result.empty()) {
        result = "{\"ok\":false,\"reqId\":" + std::to_string(t.reqId) +
                 ",\"msg\":\"后台读没有产出回包\"}";
    }
    const std::string finalObj = InjectSessionId(t.sessionId, result);
    const std::string js = "window.onCppResult && window.onCppResult(" + finalObj + ")";
    CefPostTask(TID_UI, new ExecResultTask(js, t.frame));
}

// worker 线程体：取一条任务跑完；异常由护栏兜住（逃出去就是 std::terminate ⇒ 进程崩）。
void ReadPool::workerLoop() {
    for (;;) {
        ReadTask t;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [this] { return !queue_.empty(); });
            t = std::move(queue_.front());
            queue_.pop_front();
        }
        memoc::util::thread_guard::Context gctx;
        gctx.module = "async_read";
        gctx.detail = "cmd=" + t.cmd;
        memoc::util::thread_guard::run(
            gctx, [&t] { runReadTask(t); },
            [](const std::string& module, const std::string& what) {
                WriteErrorLog("[%s] 后台读线程异常已兜住: %s", module.c_str(), what.c_str());
            });
    }
}

// 投递任务：首次投递时把 worker 线程拉起来（之后复用）。
void ReadPool::submit(ReadTask t) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        queue_.push_back(std::move(t));
        if (!started_) {
            started_ = true;
            for (int i = 0; i < kReadWorkers; ++i)
                std::thread([this] { workerLoop(); }).detach();
        }
    }
    cv_.notify_one();
}

}  // namespace

// 自检开关的取值：环境变量 MEMOC_ASYNC_READ 置 0/off/false/no ⇒ 关掉后台读通道。
static bool asyncReadSwitchOn() {
    const char* v = std::getenv("MEMOC_ASYNC_READ");
    if (!v || !*v) return true;
    std::string s(v);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return !(s == "0" || s == "off" || s == "false" || s == "no");
}

// 后台读通道总开关（自检用）：闸门 verify_async_load.py 靠它做红/绿对照。
static bool asyncReadChannelEnabled() {
    static const bool on = asyncReadSwitchOn();
    return on;
}

// 重读命令白名单：只读 + 数据量随历史增长（切会话 / 切日志消息时会被触发）。
bool IsAsyncReadCmd(const std::string& cmd) {
    if (!asyncReadChannelEnabled()) return false;
    static const char* kCmds[] = {
        "list_projects", "list_sessions_db",
        "load_session_history", "load_session_logs", "load_session_tree",
        "load_session_subagents", "load_session_msgdetail", "load_session_tasksteps",
    };
    for (const char* c : kCmds) {
        if (cmd == c) return true;
    }
    return false;
}

// 把一条重读命令丢进后台池：回包由后台线程跑完后自己投回 UI 线程。
bool DispatchAsyncRead(const std::string& cmd, const std::string& argsJson,
                       const std::string& sessionId, int reqId, CefRefPtr<CefFrame> frame) {
    ReadTask t;
    t.cmd = cmd;
    t.argsJson = argsJson;
    t.sessionId = sessionId;
    t.reqId = reqId;
    t.frame = frame;
    ReadPool::instance().submit(std::move(t));
    return true;
}

}  // namespace midware

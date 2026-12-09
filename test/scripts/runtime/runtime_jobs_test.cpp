// runtime_jobs_test.cpp —— 后台任务表与异步刷新：起任务立即返回 job_id，任务在后台跑完。
// 被测对象 = src/midware/runtime/runtime_jobs.* + runtime_manager_jobs.cpp（异步入口）。
#include "../../../src/midware/runtime/runtime_catalog.h"
#include "../../../src/midware/runtime/runtime_jobs.h"
#include "../../../src/midware/runtime/runtime_manager.h"
#include "../../../src/utils/support/http_transport.h"
#include "../../../src/utils/support/path_util.h"
#include "runtime_test_shared.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>
#include <thread>

namespace {

using memoc_test::g_fail;
using memoc_test::g_pass;
using midware::runtime::JobState;
using midware::runtime::RuntimeJobs;
using midware::runtime::RuntimeManager;

/// 断言一条；失败会把名字打出来（与其它 runtime 场景同一套计数）。
void check(bool ok, const std::string& name) {
    if (ok) {
        g_pass += 1;
        std::printf("[PASS] %s\n", name.c_str());
    } else {
        g_fail += 1;
        std::printf("[FAIL] %s\n", name.c_str());
    }
}

/// 写一个文本文件（UTF-8 路径安全）。
void writeFile(const std::string& path, const std::string& text) {
    std::ofstream out(memoc::util::utf8Path(path), std::ios::binary | std::ios::trunc);
    out << text;
}

/// 只 accept 不回包的监听 socket：客户端发完请求会一直等到对端断开。
class BlackholeServer {
public:
    ~BlackholeServer() { stop(); }

    /// 起服务；返回端口（0 = 失败）。
    int start(int holdMs) {
        listenFd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listenFd_ == agent::http::detail::kInvalidSocket) return 0;
        int one = 1;
        ::setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR,
                     reinterpret_cast<const char*>(&one), sizeof(one));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (::bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) return 0;
        if (::listen(listenFd_, 8) != 0) return 0;
        socklen_t len = sizeof(addr);
        if (::getsockname(listenFd_, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return 0;
        port_ = ::ntohs(addr.sin_port);
        holdMs_ = holdMs;
        running_ = true;
        worker_ = std::thread([this] { loop(); });
        return port_;
    }

    /// 停服务并回收线程。
    void stop() {
        running_ = false;
        if (listenFd_ != agent::http::detail::kInvalidSocket) {
            ::closesocket(listenFd_);
            listenFd_ = agent::http::detail::kInvalidSocket;
        }
        if (worker_.joinable()) worker_.join();
    }

private:
    /// 收连接后按住 holdMs_ 毫秒再断开（客户端 ⇒ 请求失败）。
    void loop() {
        while (running_) {
            const agent::http::detail::Socket client = ::accept(listenFd_, nullptr, nullptr);
            if (client == agent::http::detail::kInvalidSocket) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(holdMs_));
            ::closesocket(client);
        }
    }

    agent::http::detail::Socket listenFd_ = agent::http::detail::kInvalidSocket;
    int port_ = 0;
    int holdMs_ = 0;
    std::atomic<bool> running_{false};
    std::thread worker_;
    agent::http::detail::WsaGuard wsa_;
};

/// 场景 A：任务表契约（起任务立即回 job_id；跑完前 done=false；跑完后 done=true）。
void scenarioJobTable() {
    const long long jobId = RuntimeJobs::instance().start([]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        JobState st;
        st.ok = true;
        st.updated.push_back("demo");
        return st;
    });
    check(jobId > 0, "起任务返回 job_id");
    JobState st;
    check(RuntimeJobs::instance().get(jobId, &st), "按 job_id 查得到任务");
    check(!st.done, "任务没跑完时 done=false");
    for (int i = 0; i < 60 && !st.done; i += 1) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        RuntimeJobs::instance().get(jobId, &st);
    }
    check(st.done, "任务跑完后 done=true");
    check(st.ok, "任务跑完后 ok=true");
    check(!st.updated.empty() && st.updated[0] == "demo", "任务结果带回 updated");
    JobState none;
    check(!RuntimeJobs::instance().get(999999, &none), "查不存在的 job 返回 false");
}

/// 场景 B：刷新走后台任务（起任务不等网络；任务在后台跑完并回报失败原因）。
void scenarioAsyncRefresh(RuntimeManager& mgr, const std::string& exeDir) {
    BlackholeServer srv;
    const int port = srv.start(2000);
    check(port > 0, "黑洞服务器起来了");
    if (port <= 0) return;
    // 换一份 catalog：只有 slowlang 一门语言，版本源指向黑洞（服务端不回包 ⇒ 客户端一直等）。
    const std::string base = "http://127.0.0.1:" + std::to_string(port);
    const std::string yaml = std::string("languages:\n  slowlang:\n") +
                             "    name: SlowLang\n    order: 1\n    default_enabled: true\n" +
                             "    versions_url: " + base + "/versions.json\n" +
                             "    versions_format: json_array\n    version_field: version\n" +
                             "    install_kind: zip\n" +
                             "    archive_url: " + base + "/{ver}.zip\n" +
                             "    bin_rel: bin/slow\n";
    writeFile(exeDir + "/.memoc/runtime_catalog.yaml", yaml);
    std::string err;
    check(midware::runtime::Catalog::instance().reload(exeDir, &err), "换成慢源 catalog 成功");

    const auto t0 = std::chrono::steady_clock::now();
    const long long jobId = mgr.startRefresh("slowlang", "zh");
    const auto dt = std::chrono::steady_clock::now() - t0;
    check(jobId > 0, "起刷新任务返回 job_id");
    check(dt < std::chrono::milliseconds(800), "起刷新任务不等网络就返回");
    JobState st;
    RuntimeJobs::instance().get(jobId, &st);
    check(!st.done, "刷新任务在后台跑（发起时还没完成）");
    for (int i = 0; i < 120 && !st.done; i += 1) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        RuntimeJobs::instance().get(jobId, &st);
    }
    check(st.done, "刷新任务最终结束");
    check(!st.failed.empty() && st.failed[0].lang == "slowlang",
          "刷新失败的语言记进 failed");
    srv.stop();
}

/// 场景 C：删除 / 清理也走后台任务（起任务立即返回；失败原因与删除数都带回来）。
void scenarioAsyncRemove(RuntimeManager& mgr) {
    const long long rmId = mgr.startRemove("nosuchlang", "1.0.0");
    check(rmId > 0, "起删除任务返回 job_id");
    JobState st;
    for (int i = 0; i < 60 && !st.done; i += 1) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        RuntimeJobs::instance().get(rmId, &st);
    }
    check(st.done, "删除任务跑完");
    check(!st.ok && !st.err.empty(), "删除不存在的语言会失败并带回原因");
    const long long clId = mgr.startCleanup();
    check(clId > 0, "起清理任务返回 job_id");
    JobState cst;
    for (int i = 0; i < 120 && !cst.done; i += 1) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        RuntimeJobs::instance().get(clId, &cst);
    }
    check(cst.done, "清理任务跑完");
    check(cst.ok, "清理任务成功");
    check(cst.removed >= 0, "清理任务带回删除数");
}

}  // namespace

void runJobScenarios(RuntimeManager& mgr, const std::string& exeDir) {
    scenarioJobTable();
    scenarioAsyncRemove(mgr);
    scenarioAsyncRefresh(mgr, exeDir);
}

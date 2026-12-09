// runtime_jobs.cpp —— 语言与版本的后台任务表：起任务（独立线程）/ 收结果。
#include "runtime_jobs.h"

#include "utils/support/thread_guard.h"
#include "utils/support/warn_log.h"

#include <thread>

namespace midware::runtime {

namespace {

// 任务表最多留几条（超了淘汰最老的）—— 防长期开着设置页把内存吃光。
constexpr size_t kMaxJobs = 16;

}  // namespace

RuntimeJobs& RuntimeJobs::instance() {
    // 故意 new 不释放：静态析构顺序与后台 detached 线程不可控，
    // 进程退出时释放这张表可能正好撞上还在写它的线程 ⇒ 泄漏比崩溃安全。
    static RuntimeJobs* s = new RuntimeJobs();
    return *s;
}

long long RuntimeJobs::start(std::function<JobState()> work) {
    long long id = 0;
    {
        std::lock_guard<std::mutex> g(mu_);
        id = ++seq_;
        jobs_[id] = JobState();
        while (jobs_.size() > kMaxJobs) jobs_.erase(jobs_.begin());
    }
    // 🔴 线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
    std::thread([this, work, id] {
        memoc::util::thread_guard::Context gctx;
        gctx.module = "runtime_job";
        gctx.detail = "job=" + std::to_string(id);
        memoc::util::thread_guard::run(gctx, [this, work, id] {
            JobState st = work();
            st.done = true;
            std::lock_guard<std::mutex> g(mu_);
            auto it = jobs_.find(id);
            if (it == jobs_.end()) return;
            it->second = std::move(st);
        }, [](const std::string& module, const std::string& what) {
            memoc::util::logWarn("运行时作业线程异常已兜住（进程未崩）: module=" +
                                 module + " : " + what);
        });
    }).detach();
    return id;
}

bool RuntimeJobs::get(long long jobId, JobState* out) {
    std::lock_guard<std::mutex> g(mu_);
    auto it = jobs_.find(jobId);
    if (it == jobs_.end()) return false;
    if (out) *out = it->second;
    return true;
}

}  // namespace midware::runtime

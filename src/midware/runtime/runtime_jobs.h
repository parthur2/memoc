// runtime_jobs.h —— 语言与版本的后台任务表：刷新 / 扫描在后台线程跑，前端按 job id 轮询结果。
#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "runtime_types.h"

namespace midware::runtime {

/// 一个后台任务的运行态（done=false ⇒ 还在跑）。
struct JobState {
    bool done = false;   ///< 后台线程是否已跑完
    bool ok = false;     ///< 任务本身是否成功
    std::string err;     ///< 失败原因
    int removed = 0;     ///< 清理：删掉的版本数
    std::vector<std::string> updated;  ///< 刷新：刷成功的语言 id
    std::vector<JobFailure> failed;   ///< 刷新：刷失败的语言（语言 id + 原因码 + 可读原因）
    std::map<std::string, std::vector<LocalEnvRow>> locals;  ///< 扫描本地：语言 id → 环境列表
    std::map<std::string, SystemEnv> systems;                ///< 扫描系统：语言 id → 探测结果
};

/// 后台任务表（进程级单例）：任务在独立线程跑；前端按 job id 轮询结果。
class RuntimeJobs {
public:
    static RuntimeJobs& instance();

    /// 起一个任务：work 在后台线程跑，跑完把结果写回任务表；返回 job id（>0）。
    long long start(std::function<JobState()> work);

    /// 取任务状态；jobId 不存在（已过期淘汰）返回 false。
    bool get(long long jobId, JobState* out);

private:
    std::mutex mu_;
    std::map<long long, JobState> jobs_;
    long long seq_ = 0;
};

}  // namespace midware::runtime

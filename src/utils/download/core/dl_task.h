// dl_task.h —— 单个下载任务：多线程分片并发 + 断点续传 + 暂停 / 取消
#pragma once

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "dl_file.h"
#include "dl_types.h"
#include "support/http_stream.h"

namespace agent::download::core {

/// 一个 URL → 一个文件。线程模型：1 个主线程 + N 个分片线程 + 1 个进度上报线程。
class Task {
public:
    /// 构造任务；req 含地址 / 落盘目录 / 文件名 / 参数；on_progress 收进度与终态。
    explicit Task(TaskRequest req, ProgressCallback on_progress);
    ~Task();
    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;

    void start();        ///< 起后台线程（幂等）
    void pause();        ///< 请求暂停（异步生效，保留已下字节）
    void cancel();       ///< 请求取消（异步生效，清掉 .part 与状态）
    void join();         ///< 等后台线程结束

    bool finished() const;          ///< 是否已结束
    TaskState state() const;        ///< 终态（未结束为 Running/Queued）
    std::string error() const;      ///< 失败原因
    long long downloaded() const;   ///< 已下载字节
    long long total() const;        ///< 总字节（-1 = 未知）
    std::string filePath() const;   ///< 目标文件全路径

    /// 所属下载项 id（管理层用它做失败重排队；0 = 无）。
    long long downloadId() const { return download_id_; }

private:
    void run();
    bool prepareDownload(std::string* err);
    void runChunkWorkers();
    bool loadResume(std::string* err);
    bool probe(std::string* err);
    bool planChunks(std::string* err);
    void workerLoop();
    bool fetchChunk(int index, std::string* err);
    /// 造一个分片的请求选项（Range + 落盘回调）。
    void buildChunkOptions(int index, long long start, long long* written, std::string* writeErr,
                            http::StreamOptions* opt);
    void monitorLoop();
    void logPlan(int threads) const;
    void finalize();
    void failWith(const std::string& err);
    void finishCanceled();
    void finishPaused();
    void finishCompleted();
    void finishFailed();
    void reportProgress(TaskState st, const std::string& err);
    bool saveStateQuiet();
    long long chunkStart(int index) const;
    long long chunkEnd(int index) const;
    void setChunkDone(int index, long long done);
    long long getChunkDone(int index) const;
    long long sumDone() const;
    std::string partPath() const;
    std::string statePath() const;
    std::string sourceForChunk(int index, int attempt) const;
    std::vector<std::string> candidateUrls() const;
    /// 该源当前可用的最终地址（跳转后的 CDN 地址）；没有缓存或已过期 ⇒ 返回原地址。
    std::string resolvedTarget(const std::string& src) const;
    /// 记下某个源这次解析出来的最终地址（下次分片直接用它，省一次跳转解析）。
    void rememberResolved(const std::string& src, const std::string& finalUrl);
    /// 丢弃某个源的最终地址（缓存的地址失效时用）。
    void forgetResolved(const std::string& src);

    TaskRequest req_;
    ProgressCallback on_progress_;
    long long download_id_ = 0;      ///< 所属下载项 id（管理层用它做失败重排队）
    std::vector<std::string> source_urls_;  ///< 探测通过的可用源（分片跨源轮转，重试自动换源）
    std::thread thread_;
    std::thread monitor_;
    std::atomic<bool> pause_requested_{false};
    std::atomic<bool> cancel_requested_{false};
    std::atomic<bool> abort_flag_{false};
    std::atomic<bool> workers_done_{false};
    std::atomic<bool> finished_{false};
    std::atomic<long long> downloaded_{0};
    std::atomic<long long> total_{-1};
    std::atomic<int> next_chunk_{0};
    std::atomic<int> chunks_completed_{0};
    std::vector<int> failed_chunks_;   ///< 失败待重试的分片号（worker 线程共用，需加锁访问）
    std::vector<int> chunk_rounds_;    ///< 每个分片已被重排队的轮数（超过上限就放弃该分片）
    mutable std::mutex chunks_mu_;
    std::unique_ptr<std::atomic<long long>[]> chunk_live_;
    mutable std::mutex mu_;
    long long chunk_size_ = 0;
    int chunk_count_ = 0;
    bool supports_range_ = false;
    PartFile part_;
    std::string error_;
    TaskState state_ = TaskState::Queued;
    long long base_downloaded_ = 0;
    std::chrono::steady_clock::time_point started_;
    /// 每个源解析出来的最终地址（跳转到 CDN 后）+ 解析时刻。
    /// 🔴 复用它有两个理由：① 少一次跳转往返（每片都重解析会白白多一倍请求）；
    ///    ② GitHub 资产端点有 60 次/小时配额，每片打一次必然下到一半 403。
    ///    缓存有效期远小于签名有效期（约 1 小时），且拿到 403/410 会立刻丢弃重解析。
    std::map<std::string, std::pair<std::string, std::chrono::steady_clock::time_point>> resolved_;
    mutable std::mutex resolved_mu_;
};

}  // namespace agent::download::core

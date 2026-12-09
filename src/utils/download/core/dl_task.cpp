// dl_task.cpp —— 单任务下载引擎（分片并发 + 断点续传 + 暂停/取消）
#include "dl_task.h"

#include "dl_probe.h"
#include "support/http_stream.h"
#include "support/thread_guard.h"
#include "support/warn_log.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace agent::download::core {

const char* stateName(TaskState s) {
    switch (s) {
        case TaskState::Queued: return "queued";
        case TaskState::Running: return "running";
        case TaskState::Paused: return "paused";
        case TaskState::Completed: return "completed";
        case TaskState::Failed: return "failed";
        case TaskState::Canceled: return "canceled";
    }
    return "queued";
}

namespace {

/// 一个分片最多被重新排队的轮数（超过就放弃该分片 ⇒ 任务按不完整判失败，不再死循环）。
constexpr int kMaxChunkRounds = 2;

/// 跳转后的最终地址能复用多久（秒）。
/// 🔴 远小于 GitHub 签名地址的有效期（约 1 小时）⇒ 复用期内不会拿到过期签名；
///    万一拿到 403/410，任务会丢掉缓存重新解析一次。
constexpr int kResolvedTtlSec = 600;

// 拼路径（分隔符统一用 '/'；Windows 接受正斜杠）。
std::string joinPath(const std::string& dir, const std::string& name) {
    if (dir.empty()) return name;
    const char last = dir.back();
    if (last == '/' || last == '\\') return dir + name;
    return dir + "/" + name;
}

}  // namespace

Task::Task(TaskRequest req, ProgressCallback on_progress)
    : req_(std::move(req)), on_progress_(std::move(on_progress)) {
    download_id_ = req_.download_id;
}

Task::~Task() {
    abort_flag_ = true;
    if (thread_.joinable()) thread_.join();
    if (monitor_.joinable()) monitor_.join();
}

std::string Task::partPath() const { return joinPath(req_.dir_path, req_.file_name + ".part"); }
std::string Task::statePath() const { return joinPath(req_.dir_path, req_.file_name + ".dlstate"); }
std::string Task::filePath() const { return joinPath(req_.dir_path, req_.file_name); }

void Task::start() {
    if (thread_.joinable()) return;
    thread_ = std::thread([this] {
        // 🔴 线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
        memoc::util::thread_guard::Context gctx;
        gctx.module = "download_task";
        memoc::util::thread_guard::run(gctx, [this] { run(); },
            [](const std::string& module, const std::string& what) {
                memoc::util::logWarn("下载任务线程异常已兜住（进程未崩）: module=" +
                                     module + " : " + what);
            });
    });
}

void Task::pause() {
    pause_requested_ = true;
    abort_flag_ = true;
}

void Task::cancel() {
    cancel_requested_ = true;
    abort_flag_ = true;
}

void Task::join() {
    if (thread_.joinable()) thread_.join();
}

bool Task::finished() const { return finished_.load(); }

TaskState Task::state() const {
    std::lock_guard<std::mutex> g(mu_);
    return state_;
}

std::string Task::error() const {
    std::lock_guard<std::mutex> g(mu_);
    return error_;
}

long long Task::downloaded() const { return downloaded_.load(); }
long long Task::total() const { return total_.load(); }

void Task::setChunkDone(int index, long long done) {
    if (index < 0 || index >= chunk_count_) return;
    chunk_live_[index].store(done, std::memory_order_relaxed);
}

long long Task::getChunkDone(int index) const {
    if (index < 0 || index >= chunk_count_) return 0;
    return chunk_live_[index].load(std::memory_order_relaxed);
}

long long Task::sumDone() const {
    long long sum = 0;
    for (int i = 0; i < chunk_count_; ++i) sum += chunk_live_[i].load(std::memory_order_relaxed);
    return sum;
}

long long Task::chunkStart(int index) const {
    if (chunk_size_ <= 0) return 0;
    return chunk_size_ * index;
}

long long Task::chunkEnd(int index) const {
    if (chunk_size_ <= 0) return -1;
    long long end = chunk_size_ * (index + 1) - 1;
    const long long total = total_.load();
    if (total >= 0 && end > total - 1) end = total - 1;
    return end;
}

// 准备阶段：探测总长 + 规划分片 + 打开临时文件。
// 参数：err = 出参（失败原因）。返回：true = 可继续下载；false = 已失败并收口。
bool Task::prepareDownload(std::string* err) {
    const bool resumed = loadResume(err);
    if (!resumed && !probe(err)) {
        failWith(*err);
        return false;
    }
    if (!resumed && !planChunks(err)) {
        failWith(*err);
        return false;
    }
    if (total_.load() == 0) {
        std::ofstream(filePath(), std::ios::binary | std::ios::trunc).close();
        reportProgress(TaskState::Completed, "");
        finished_ = true;
        return false;
    }
    if (!part_.open(partPath(), total_.load(), err)) {
        reportProgress(TaskState::Failed, err->empty() ? "无法创建临时文件" : *err);
        finished_ = true;
        return false;
    }
    return true;
}

// 起分片下载线程：并发数按配置与分片数取小；每个分片线程都被护栏包住。
void Task::runChunkWorkers() {
    const int threads = std::max(1, std::min(req_.config.chunk_threads, chunk_count_));
    logPlan(threads);
    std::vector<std::thread> workers;
    for (int i = 0; i < threads; ++i) {
        workers.emplace_back([this] {
            // 🔴 同上：分片线程异常必须兜住（否则整个进程崩）。
            memoc::util::thread_guard::Context gctx;
            gctx.module = "download_chunk";
            memoc::util::thread_guard::run(gctx, [this] { workerLoop(); },
                [](const std::string& module, const std::string& what) {
                    memoc::util::logWarn("下载分片线程异常已兜住（进程未崩）: module=" +
                                         module + " : " + what);
                });
        });
    }
    for (auto& w : workers) w.join();
}

void Task::run() {
    started_ = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> g(mu_);
        state_ = TaskState::Running;
    }
    std::error_code ec;
    std::filesystem::create_directories(req_.dir_path, ec);
    std::string err;
    if (!prepareDownload(&err)) return;
    monitor_ = std::thread([this] {
        // 🔴 线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
        memoc::util::thread_guard::Context gctx;
        gctx.module = "download_monitor";
        memoc::util::thread_guard::run(gctx, [this] { monitorLoop(); },
            [](const std::string& module, const std::string& what) {
                memoc::util::logWarn("下载监视线程异常已兜住（进程未崩）: module=" +
                                     module + " : " + what);
            });
    });
    runChunkWorkers();
    workers_done_ = true;
    if (monitor_.joinable()) monitor_.join();
    finalize();
}

/// 生效的分片计划留痕：排查「慢」时先看这行（分片数/并发线程/可用源/是否单连接）。
/// 参数：threads = 本次实际起的分片线程数。
void Task::logPlan(int threads) const {
    std::string srcList;
    for (size_t i = 0; i < source_urls_.size(); ++i) {
        if (i) srcList += " | ";
        srcList += source_urls_[i];
    }
    memoc::util::logWarn("下载计划: url=" + req_.url + " 总字节=" + std::to_string(total_.load()) +
                         " 分片数=" + std::to_string(chunk_count_) +
                         " 分片大小=" + std::to_string(chunk_size_) +
                         " 并发线程=" + std::to_string(threads) +
                         " 可用源数=" + std::to_string(source_urls_.size()) +
                         " 支持Range=" + (supports_range_ ? "是" : "否") +
                         " 可用源=" + srcList);
}

bool Task::loadResume(std::string* err) {
    ResumeState st;
    std::string e;
    if (!loadState(statePath(), &st, &e)) return false;
    if (st.url != req_.url || st.chunk_done.empty()) return false;
    long long sum = 0;
    for (long long d : st.chunk_done) sum += d;
    if (!st.supports_range && sum > 0) {
        removePart(partPath(), statePath());
        return false;
    }
    chunk_size_ = st.chunk_size;
    chunk_count_ = static_cast<int>(st.chunk_done.size());
    total_ = st.total;
    supports_range_ = st.supports_range;
    chunk_live_.reset(new std::atomic<long long>[chunk_count_]);
    for (int i = 0; i < chunk_count_; ++i) {
        chunk_live_[i].store(st.chunk_done[i], std::memory_order_relaxed);
    }
    chunk_rounds_.assign(chunk_count_, 0);
    downloaded_ = sum;
    base_downloaded_ = sum;
    return true;
}

bool Task::probe(std::string* err) {
    // 逐个探测候选源（主源 + 公共镜像）：挑出「可达 + 认 Range + 与基准同一份文件」的源。
    std::vector<std::pair<std::string, ProbeResult>> probed;
    std::string firstErr;
    for (const std::string& u : candidateUrls()) {
        const ProbeResult p = probeResource(u, req_.config, req_.headers);
        if (!p.ok) {
            memoc::util::logWarn("下载源探测失败（已跳过该源）: url=" + u + " err=" + p.error);
            if (firstErr.empty()) firstErr = p.error.empty() ? "无法访问下载地址" : p.error;
            continue;
        }
        probed.emplace_back(u, p);
        // 探测本身就跟随了跳转 ⇒ 把它解析出的最终地址记下来，分片直接用它（省掉每片的跳转解析）。
        rememberResolved(u, p.final_url);
    }
    if (probed.empty()) {
        *err = firstErr.empty() ? "没有可用下载源" : firstErr;
        return false;
    }
    long long expect = -1;
    for (const auto& pr : probed) {
        if (pr.second.total > 0) { expect = pr.second.total; break; }
    }
    std::vector<std::string> ranged;
    for (const auto& pr : probed) {
        if (!pr.second.supports_range || pr.second.total < 0) continue;
        if (expect > 0 && pr.second.total != expect) {
            memoc::util::logWarn("下载源总长与基准不一致（不是同一份文件，已跳过）: url=" + pr.first +
                                 " 本源=" + std::to_string(pr.second.total) +
                                 " 基准=" + std::to_string(expect));
            continue;
        }
        ranged.push_back(pr.first);
    }
    if (!ranged.empty()) {
        source_urls_ = ranged;
        total_ = expect;
        supports_range_ = true;
        return true;
    }
    // 没有认 Range 的源 ⇒ 单连接兜底（取第一个可达源，速度会明显变慢）。
    source_urls_ = {probed.front().first};
    total_ = probed.front().second.total;
    supports_range_ = false;
    memoc::util::logWarn("所有下载源都不支持 Range，降级为单连接下载（速度会显著变慢）: url=" +
                         probed.front().first);
    return true;
}

bool Task::planChunks(std::string* err) {
    if (total_.load() == 0) {
        chunk_size_ = 1;
        chunk_count_ = 1;
    } else if (!supports_range_ || total_.load() <= 0) {
        chunk_size_ = 0;
        chunk_count_ = 1;
    } else {
        long long size = req_.config.chunk_size > 0 ? req_.config.chunk_size : (4LL << 20);
        long long count = (total_.load() + size - 1) / size;
        const long long maxChunks = std::max(1, req_.config.chunk_threads * 8);
        if (count > maxChunks) {
            size = (total_.load() + maxChunks - 1) / maxChunks;
            count = (total_.load() + size - 1) / size;
        }
        chunk_size_ = size;
        chunk_count_ = static_cast<int>(count);
    }
    chunk_live_.reset(new std::atomic<long long>[chunk_count_]);
    for (int i = 0; i < chunk_count_; ++i) chunk_live_[i].store(0, std::memory_order_relaxed);
    chunk_rounds_.assign(chunk_count_, 0);
    (void)err;
    return true;
}

void Task::workerLoop() {
    for (;;) {
        if (pause_requested_.load() || cancel_requested_.load()) break;
        // 优先重试之前失败的分片；重试队列空了才取新的分片。
        int idx = -1;
        {
            std::lock_guard<std::mutex> g(chunks_mu_);
            if (!failed_chunks_.empty()) {
                idx = failed_chunks_.front();
                failed_chunks_.erase(failed_chunks_.begin());
            }
        }
        if (idx < 0) {
            idx = next_chunk_.fetch_add(1);
            if (idx >= chunk_count_) {
                // 没有新分片了，但可能还有重试队列在途 ⇒ 等一下再看。
                std::lock_guard<std::mutex> g(chunks_mu_);
                if (failed_chunks_.empty()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                continue;
            }
        }
        std::string err;
        if (!fetchChunk(idx, &err)) {
            if (!err.empty()) {
                std::lock_guard<std::mutex> g(mu_);
                if (error_.empty()) error_ = err;
            }
            // 🔴 失败的片段必须重排队：否则该片段永久缺失，而 chunks_completed_
            // 仍可能凑满 ⇒ 落盘出**内容不完整**的文件（看起来成功、实际损坏）。
            // 但重排队**必须有上限**：服务端持续截断时无限重排队会让任务永远不结束（死循环）。
            bool requeue = false;
            {
                std::lock_guard<std::mutex> g(chunks_mu_);
                const int rounds = chunk_rounds_[idx]++;
                if (rounds < kMaxChunkRounds) {
                    failed_chunks_.push_back(idx);
                    requeue = true;
                }
            }
            if (!requeue) {
                memoc::util::logWarn("分片连续失败，已放弃该分片（任务将按不完整判失败）: 分片号=" +
                                     std::to_string(idx) + " url=" + req_.url);
            }
            continue;
        }
        chunks_completed_++;
    }
}

/// 造一个分片的请求选项（Range + 断点位置 + 落盘回调）。
/// 参数：index = 分片号；start = 本片起始偏移；written/writeErr = 本次已写字节与写错误。
void Task::buildChunkOptions(int index, long long start, long long* written, std::string* writeErr,
                             http::StreamOptions* opt) {
    // 业务侧声明的额外请求头先带上（如 GitHub 资产端点要 Accept: application/octet-stream）。
    for (const auto& kv : req_.headers) opt->headers.emplace_back(kv.first, kv.second);
    opt->headers.emplace_back("Range", "bytes=" + std::to_string(start) + "-" +
                                         std::to_string(chunkEnd(index)));
    // 🔴 明确要明文：传输层不会解 gzip，服务端要是自作主张压缩了分片正文 ⇒ 整片直接失败。
    opt->headers.emplace_back("Accept-Encoding", "identity");
    opt->timeout_sec = req_.config.timeout_sec;
    opt->verify_ssl = req_.config.verify_ssl;
    opt->user_agent = "memoc-download/1.0";
    opt->abort = &abort_flag_;
    opt->on_data = [this, index, start, written, writeErr](const char* d, std::size_t n) {
        if (!writeErr->empty()) return;
        std::string e;
        if (!part_.writeAt(start + *written, d, n, &e)) { *writeErr = e; return; }
        *written += static_cast<long long>(n);
        setChunkDone(index, getChunkDone(index) + static_cast<long long>(n));
        downloaded_ += static_cast<long long>(n);
    };
}

bool Task::fetchChunk(int index, std::string* err) {
    const int maxRetry = std::max(0, req_.config.max_retries);
    std::string lastErr;
    for (int attempt = 0; attempt <= maxRetry; ++attempt) {
        if (cancel_requested_.load() || pause_requested_.load()) return false;
        // 🔴 退避：连续失败时不要立刻重连（会把对端也压垮），按次数递增等待。
        if (attempt > 0) {
            const int backoffMs = std::min(5000, 500 * attempt);
            std::this_thread::sleep_for(std::chrono::milliseconds(backoffMs));
        }
        const long long done = getChunkDone(index);
        const long long start = chunkStart(index) + done;
        const long long end = chunkEnd(index);
        long long written = 0;
        std::string writeErr;
        http::StreamOptions opt;
        buildChunkOptions(index, start, &written, &writeErr, &opt);
        // 🔴 重试时换到下一个源：这个源挂了（限速/断流/下线）不该让整个分片跟着死。
        const std::string src = sourceForChunk(index, attempt);
        const std::string target = resolvedTarget(src);
        http::StreamResponse resp = http::streamRequest(target, opt);
        if (resp.status == 403 || resp.status == 410) {
            // 缓存的最终地址失效了（跳转签名过期）⇒ 丢掉它，从原地址重新解析一次。
            forgetResolved(src);
            resp = http::streamRequest(src, opt);
        }
        if (resp.final_url != target) rememberResolved(src, resp.final_url);
        if (!writeErr.empty()) { lastErr = writeErr; continue; }
        if (resp.aborted) return false;
        if (resp.status == 200 && start > 0) {
            *err = "服务端忽略了 Range 请求（无法断点续传）";
            return false;
        }
        if (!resp.ok) { lastErr = resp.error; continue; }
        const long long expect = (end >= 0) ? (end - start + 1) : resp.content_length;
        if (expect >= 0 && written < expect) {
            lastErr = "数据不完整（" + std::to_string(written) + "/" + std::to_string(expect) + "）";
            continue;
        }
        return true;
    }
    *err = lastErr.empty() ? "下载失败" : lastErr;
    return false;
}

std::string Task::sourceForChunk(int index, int attempt) const {
    if (source_urls_.empty()) return req_.url;
    const size_t n = source_urls_.size();
    return source_urls_[(static_cast<size_t>(index) + static_cast<size_t>(attempt)) % n];
}

std::vector<std::string> Task::candidateUrls() const {
    std::vector<std::string> out;
    out.push_back(req_.url);
    for (const std::string& u : req_.mirror_urls) {
        if (!u.empty() && u != req_.url) out.push_back(u);
    }
    return out;
}

std::string Task::resolvedTarget(const std::string& src) const {
    std::lock_guard<std::mutex> g(resolved_mu_);
    const auto it = resolved_.find(src);
    if (it == resolved_.end()) return src;
    const auto age = std::chrono::steady_clock::now() - it->second.second;
    if (age > std::chrono::seconds(kResolvedTtlSec)) return src;
    return it->second.first;
}

void Task::rememberResolved(const std::string& src, const std::string& finalUrl) {
    if (finalUrl.empty() || finalUrl == src) return;
    std::lock_guard<std::mutex> g(resolved_mu_);
    resolved_[src] = {finalUrl, std::chrono::steady_clock::now()};
}

void Task::forgetResolved(const std::string& src) {
    std::lock_guard<std::mutex> g(resolved_mu_);
    resolved_.erase(src);
}

void Task::monitorLoop() {
    while (!workers_done_.load()) {
        reportProgress(TaskState::Running, "");
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
}

void Task::reportProgress(TaskState st, const std::string& err) {
    if (!on_progress_) return;
    Progress p;
    p.total = total_.load();
    p.downloaded = downloaded_.load();
    p.state = st;
    p.error = err;
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count();
    if (secs > 0.05) {
        p.speed = static_cast<long long>((p.downloaded - base_downloaded_) / secs);
    }
    on_progress_(p);
}

bool Task::saveStateQuiet() {
    ResumeState st;
    st.total = total_.load();
    st.chunk_size = chunk_size_;
    st.supports_range = supports_range_;
    st.url = req_.url;
    st.chunk_done.clear();
    for (int i = 0; i < chunk_count_; ++i) st.chunk_done.push_back(getChunkDone(i));
    std::string err;
    return saveState(statePath(), st, &err);
}

void Task::finalize() {
    part_.close();
    if (cancel_requested_.load()) { finishCanceled(); return; }
    if (pause_requested_.load()) { finishPaused(); return; }
    // 🔴 成功判定用**实际字节数**：分片数凑满不代表内容完整（曾出现分片失败被丢弃、
    // 仍凑满 chunk_count_ ⇒ 落盘出损坏文件）。总字节对齐才算装完。
    const long long total = total_.load();
    const long long got = sumDone();
    if (total >= 0 && got >= total) { finishCompleted(); return; }
    if (total < 0 && chunks_completed_.load() >= chunk_count_) { finishCompleted(); return; }
    {
        std::lock_guard<std::mutex> g(mu_);
        if (error_.empty()) {
            error_ = "下载不完整（" + std::to_string(got) + "/" +
                     (total >= 0 ? std::to_string(total) : std::string("?")) + " 字节）";
        }
    }
    finishFailed();
}

void Task::failWith(const std::string& err) {
    std::string msg;
    {
        std::lock_guard<std::mutex> g(mu_);
        state_ = TaskState::Failed;
        if (error_.empty()) error_ = err.empty() ? "下载失败" : err;
        msg = error_;
    }
    reportProgress(TaskState::Failed, msg);
    finished_ = true;
}

void Task::finishCanceled() {
    removePart(partPath(), statePath());
    {
        std::lock_guard<std::mutex> g(mu_);
        state_ = TaskState::Canceled;
    }
    reportProgress(TaskState::Canceled, "");
    finished_ = true;
}

void Task::finishPaused() {
    saveStateQuiet();
    {
        std::lock_guard<std::mutex> g(mu_);
        state_ = TaskState::Paused;
    }
    reportProgress(TaskState::Paused, "");
    finished_ = true;
}

void Task::finishCompleted() {
    std::error_code ec;
    std::filesystem::remove(filePath(), ec);
    ec.clear();
    std::filesystem::rename(partPath(), filePath(), ec);
    if (ec) {
        const std::string msg = "落盘失败: " + ec.message();
        {
            std::lock_guard<std::mutex> g(mu_);
            state_ = TaskState::Failed;
            if (error_.empty()) error_ = msg;
        }
        reportProgress(TaskState::Failed, msg);
        finished_ = true;
        return;
    }
    removePart("", statePath());
    {
        std::lock_guard<std::mutex> g(mu_);
        state_ = TaskState::Completed;
    }
    reportProgress(TaskState::Completed, "");
    finished_ = true;
}

void Task::finishFailed() {
    saveStateQuiet();
    std::string msg;
    {
        std::lock_guard<std::mutex> g(mu_);
        state_ = TaskState::Failed;
        msg = error_.empty() ? "下载未完成" : error_;
    }
    reportProgress(TaskState::Failed, msg);
    finished_ = true;
}

}  // namespace agent::download::core

// dl_manager.cpp —— 全局下载管理器实现（队列调度 + 落库 + 事件通知）
#include "dl_manager.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "support/thread_guard.h"
#include "support/warn_log.h"

namespace agent::download::manager {

namespace {

constexpr int kDefaultMaxConcurrent = 3;
/// 单任务并发分片线程数：实测单连接被源站限在 ~0.2MB/s，连接数翻倍则吞吐近似翻倍
/// （16 连接 11~23MB/s，4 连接 2~13MB/s）⇒ 默认给到 16。
constexpr int kDefaultChunkThreads = 16;
constexpr long long kDefaultChunkSize = 4LL << 20;
/// 单个下载项失败后自动重试的次数（每次都带断点续传）。
constexpr int kDefaultMaxTaskRetries = 5;

/// 进程退出标志（故意泄漏：退出钩子写它、泵线程读它，两者都要活到最后一刻）。
std::atomic<bool>* stopFlag() {
    static std::atomic<bool>* s = new std::atomic<bool>(false);
    return s;
}

/// 注册退出钩子：进程收尾时让泵线程别再摸库（否则 detached 线程在 CRT 拆除期访问 sqlite 会崩）。
void installStopHook() {
    static const int rc = std::atexit([]() { stopFlag()->store(true); });
    (void)rc;
}

/// URL 是否是 http/https。
bool isHttpUrl(const std::string& url) {
    return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0;
}

}  // namespace

DownloadManager& DownloadManager::instance() {
    static DownloadManager* s = new DownloadManager();
    return *s;
}

bool DownloadManager::initialized() const {
    std::lock_guard<std::mutex> g(mu_);
    return initialized_;
}

std::string DownloadManager::downloadsRoot() const {
    std::lock_guard<std::mutex> g(mu_);
    return root_.empty() ? std::string() : root_ + "/downloads";
}

bool DownloadManager::init(const std::string& storageRoot) {
    std::unique_lock<std::mutex> g(mu_);
    if (initialized_) return true;
    if (storageRoot.empty()) return false;
    root_ = storageRoot;
    std::error_code ec;
    std::filesystem::create_directories(root_ + "/downloads", ec);
    std::string err;
    if (!db_.open(root_ + "/download.db", &err)) {
        root_.clear();
        return false;
    }
    initialized_ = true;
    g.unlock();
    installStopHook();
    std::thread([this] {
        // 🔴 线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
        memoc::util::thread_guard::Context gctx;
        gctx.module = "download_pump";
        memoc::util::thread_guard::run(gctx, [this] { pumpLoop(); },
            [](const std::string& module, const std::string& what) {
                memoc::util::logWarn("下载泵线程异常已兜住（进程未崩）: module=" +
                                     module + " : " + what);
            });
    }).detach();
    return true;
}

void DownloadManager::addListener(Listener l) {
    std::lock_guard<std::mutex> g(mu_);
    listeners_.push_back(std::move(l));
}

std::string DownloadManager::sanitizeName(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (char c : name) {
        const bool bad = (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' ||
                          c == '\\' || c == '|' || c == '?' || c == '*' ||
                          static_cast<unsigned char>(c) < 32);
        out.push_back(bad ? '_' : c);
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out.empty()) out = "download.bin";
    return out;
}

std::string DownloadManager::guessFileName(const std::string& url) {
    std::string rest = url;
    const size_t q = rest.find('?');
    if (q != std::string::npos) rest = rest.substr(0, q);
    const size_t frag = rest.find('#');
    if (frag != std::string::npos) rest = rest.substr(0, frag);
    const size_t slash = rest.rfind('/');
    std::string name = slash == std::string::npos ? rest : rest.substr(slash + 1);
    if (name.empty()) name = "download.bin";
    return sanitizeName(name);
}

void DownloadManager::removeTree(const std::string& path) {
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
}

core::TaskConfig DownloadManager::taskConfig() {
    core::TaskConfig cfg;
    cfg.chunk_threads = db_.getSettingInt("chunk_threads", kDefaultChunkThreads);
    cfg.chunk_size = db_.getSettingInt("chunk_size", (int)kDefaultChunkSize);
    if (cfg.chunk_threads < 1) cfg.chunk_threads = 1;
    if (cfg.chunk_size < 1) cfg.chunk_size = kDefaultChunkSize;
    return cfg;
}

long long DownloadManager::enqueue(const DownloadRequest& req, std::string* err) {
    if (!isHttpUrl(req.url)) {
        if (err) *err = "下载地址无效（只支持 http/https）";
        return 0;
    }
    std::lock_guard<std::mutex> g(mu_);
    if (!initialized_) {
        if (err) *err = "下载管理器尚未初始化";
        return 0;
    }
    if (!req.tag.empty() && !req.mirrorUrls.empty()) mirrors_[req.tag] = req.mirrorUrls;
    if (!req.tag.empty() && !req.headers.empty()) headers_[req.tag] = req.headers;
    DownloadRow row;
    row.url = req.url;
    row.fileName = req.fileName.empty() ? guessFileName(req.url) : sanitizeName(req.fileName);
    row.tag = req.tag;
    row.state = "queued";
    row.totalBytes = req.expectedSize;
    const long long id = db_.insert(row, err);
    if (id <= 0) return 0;
    const std::string dir = root_ + "/downloads/" + std::to_string(id);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::string path = dir + "/" + row.fileName;
    std::string e2;
    if (!db_.updatePaths(id, dir, path, &e2)) {
        std::string e3;
        db_.remove(id, &e3);
        if (err) *err = e2;
        return 0;
    }
    cv_.notify_all();
    return id;
}

bool DownloadManager::pause(long long id, std::string* err) {
    std::lock_guard<std::mutex> g(mu_);
    auto it = running_.find(id);
    if (it != running_.end()) {
        it->second->pause();
        return true;
    }
    std::string e;
    if (!db_.updateState(id, "paused", "", &e)) {
        if (err) *err = e;
        return false;
    }
    return true;
}

bool DownloadManager::resume(long long id, std::string* err) {
    std::lock_guard<std::mutex> g(mu_);
    const DownloadRow row = db_.get(id, err);
    if (row.id <= 0) {
        if (err && err->empty()) *err = "下载记录不存在";
        return false;
    }
    if (row.state == "trashed") {
        if (err) *err = "垃圾箱里的记录不能继续";
        return false;
    }
    std::string e;
    if (!db_.updateState(id, "queued", "", &e)) {
        if (err) *err = e;
        return false;
    }
    cv_.notify_all();
    return true;
}

bool DownloadManager::remove(long long id, bool deleteFile, std::string* err) {
    std::lock_guard<std::mutex> g(mu_);
    const DownloadRow row = db_.get(id, err);
    if (row.id <= 0) {
        if (err && err->empty()) *err = "下载记录不存在";
        return false;
    }
    auto it = running_.find(id);
    if (it != running_.end()) it->second->pause();
    if (deleteFile) removeTree(row.dirPath);
    std::string e;
    if (!db_.updateTrashed(id, deleteFile, &e)) {
        if (err) *err = e;
        return false;
    }
    return true;
}

bool DownloadManager::clearTrash(int* removed, std::string* err) {
    std::lock_guard<std::mutex> g(mu_);
    std::vector<long long> ids;
    std::string e;
    if (!db_.clearTrash(&ids, &e)) {
        if (err) *err = e;
        return false;
    }
    if (removed) *removed = static_cast<int>(ids.size());
    return true;
}

std::vector<DownloadRow> DownloadManager::list(const std::string& state, std::string* err) {
    std::lock_guard<std::mutex> g(mu_);
    if (!initialized_) return {};
    return db_.list(state, err);
}

DownloadRow DownloadManager::get(long long id, std::string* err) {
    std::lock_guard<std::mutex> g(mu_);
    if (!initialized_) return {};
    return db_.get(id, err);
}

void DownloadManager::notifyLocked(const DownloadRow& row) {
    for (const auto& l : listeners_) l(row);
}

bool DownloadManager::startTaskLocked(const DownloadRow& row) {
    if (row.id <= 0 || row.url.empty()) return false;
    core::TaskRequest treq;
    treq.url = row.url;
    treq.dir_path = row.dirPath;
    treq.file_name = row.fileName;
    treq.download_id = row.id;
    treq.config = taskConfig();
    const auto mit = mirrors_.find(row.tag);
    if (mit != mirrors_.end()) treq.mirror_urls = mit->second;
    const auto hit = headers_.find(row.tag);
    if (hit != headers_.end()) treq.headers = hit->second;
    const long long id = row.id;
    auto task = std::make_shared<core::Task>(treq, [this, id](const core::Progress& p) {
        onProgress(id, p);
    });
    running_[id] = task;
    std::string e;
    db_.updateState(id, "running", "", &e);
    task->start();
    return true;
}

void DownloadManager::onProgress(long long id, const core::Progress& p) {
    std::vector<Listener> listeners;
    DownloadRow now;
    {
        std::lock_guard<std::mutex> g(mu_);
        const DownloadRow cur = db_.get(id, nullptr);
        if (cur.id <= 0) return;
        if (cur.state == "trashed") return;
        std::string e;
        db_.updateProgress(id, p.total, p.downloaded, p.speed, core::stateName(p.state), p.error, &e);
        now = db_.get(id, nullptr);
        listeners = listeners_;
        cv_.notify_all();
    }
    for (const auto& l : listeners) l(now);
}

void DownloadManager::retryOrFail(long long id) {
    std::vector<Listener> listeners;
    DownloadRow now;
    {
        std::lock_guard<std::mutex> g(mu_);
        const DownloadRow cur = db_.get(id, nullptr);
        if (cur.id <= 0 || cur.state == "trashed") return;
        const int maxRetry = std::max(0, db_.getSettingInt("max_task_retries", kDefaultMaxTaskRetries));
        const int tries = db_.bumpRetryCount(id);
        // 🔴 失败后自动重排队（带断点续传）：网络抖动 / CDN 断流不该让用户手动重下。
        if (tries <= maxRetry) {
            std::string e;
            db_.updateState(id, "queued", "", &e);
            cv_.notify_all();
            return;
        }
        db_.clearRetryCount(id);
        now = db_.get(id, nullptr);
        listeners = listeners_;
    }
    for (const auto& l : listeners) l(now);
}

void DownloadManager::pumpLoop() {
    std::vector<std::shared_ptr<core::Task>> dead;
    for (;;) {
        dead.clear();
        {
            std::unique_lock<std::mutex> g(mu_);
            cv_.wait_for(g, std::chrono::milliseconds(300));
            if (!initialized_ || stopFlag()->load()) break;
            for (auto it = running_.begin(); it != running_.end();) {
                if (it->second->finished()) { dead.push_back(it->second); it = running_.erase(it); }
                else ++it;
            }
            const int maxConcurrent =
                std::max(1, db_.getSettingInt("max_concurrent_tasks", kDefaultMaxConcurrent));
            while (static_cast<int>(running_.size()) < maxConcurrent) {
                const std::vector<DownloadRow> queued = db_.list("queued", nullptr);
                if (queued.empty()) break;
                startTaskLocked(queued.back());
            }
        }
        // 结束的任务在锁外处理：失败的重排队（续传），成功的清重试计数。
        for (auto& t : dead) {
            const core::TaskState st = t->state();
            if (st == core::TaskState::Failed) {
                retryOrFail(t->downloadId());
            } else if (st == core::TaskState::Completed) {
                std::lock_guard<std::mutex> g(mu_);
                db_.clearRetryCount(t->downloadId());
            }
        }
        dead.clear();
    }
}

}  // namespace agent::download::manager

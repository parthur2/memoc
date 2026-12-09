// dl_manager.h —— 全局下载管理器：队列 / 并发 / 公共 API（供其他模块调用下载）
#pragma once

#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "../core/dl_task.h"
#include "../core/dl_types.h"
#include "dl_db.h"

namespace agent::download::manager {

/// 下载请求（公共入口参数 —— 其他模块直接用它发起下载）。
struct DownloadRequest {
    std::string url;        ///< 资源地址（http/https）
    std::string fileName;   ///< 目标文件名；空 = 从 URL 推断
    std::string subDir;     ///< 落盘子目录（相对 downloads 根）；空 = 根下
    std::string tag;        ///< 业务标签（如 runtime:node）
    long long expectedSize = -1;
    /// 候选源（同一份文件的公共镜像地址）；管理器按 tag 登记，起任务时交给下载内核。
    std::vector<std::string> mirrorUrls;
    /// 额外请求头（如 Accept: application/octet-stream）；同样按 tag 进程内登记。
    std::vector<std::pair<std::string, std::string>> headers;
};

/// 下载管理器：全局单例，全进程共享一份下载队列与状态（download.db 持久化）。
class DownloadManager {
public:
    static DownloadManager& instance();

    /// 初始化（幂等）：storageRoot 决定 download.db 与 downloads 目录的位置。
    bool init(const std::string& storageRoot);
    bool initialized() const;
    std::string downloadsRoot() const;

    /// 入队一个下载；返回 id（<=0 表示失败，err 有值）。
    long long enqueue(const DownloadRequest& req, std::string* err);
    /// 暂停 / 继续。
    bool pause(long long id, std::string* err);
    bool resume(long long id, std::string* err);
    /// 删除（移入垃圾箱）；deleteFile = true 时同时删本地文件。
    bool remove(long long id, bool deleteFile, std::string* err);
    /// 清空垃圾箱（永久删除记录 + 残留文件）；removed 返回删除条数。
    bool clearTrash(int* removed, std::string* err);

    /// 列表（state 为空 = 全部）；get 取单条。
    std::vector<DownloadRow> list(const std::string& state, std::string* err);
    DownloadRow get(long long id, std::string* err);

    /// 进度监听器（UI 侧可注册，用于实时刷新）。
    using Listener = std::function<void(const DownloadRow&)>;
    void addListener(Listener l);

private:
    DownloadManager() = default;
    void pumpLoop();
    bool startTaskLocked(const DownloadRow& row);
    void onProgress(long long id, const core::Progress& p);
    /// 任务失败后的处理：未超上限则重排队（断点续传），超了才判终态失败。
    void retryOrFail(long long id);
    void notifyLocked(const DownloadRow& row);
    core::TaskConfig taskConfig();
    static std::string sanitizeName(const std::string& name);
    static std::string guessFileName(const std::string& url);
    static void removeTree(const std::string& path);

    DownloadDb db_;
    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::string root_;
    bool initialized_ = false;
    std::map<long long, std::shared_ptr<core::Task>> running_;
    std::vector<Listener> listeners_;
    /// tag → 候选源地址（进程内有效，不落库：候选源是「同一份文件的另一处地址」，
    /// 属于入队时的临时上下文，落库要改表结构 ⇒ 只在进程内保留）。
    std::map<std::string, std::vector<std::string>> mirrors_;
    /// tag → 额外请求头（同样只在进程内：请求头是入队时的临时上下文，落库要改表结构）。
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> headers_;
};

}  // namespace agent::download::manager

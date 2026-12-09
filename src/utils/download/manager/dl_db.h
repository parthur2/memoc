// dl_db.h —— download.db 存取（sqlite3 直连；不依赖 storage 层，避免反向依赖）
#pragma once

#include <sqlite3.h>

#include <string>
#include <vector>

namespace agent::download::manager {

/// 一条下载记录（与前端 Item 一一对应）。
struct DownloadRow {
    long long id = 0;
    std::string url;
    std::string fileName;
    std::string filePath;
    std::string dirPath;
    std::string tag;
    std::string state;              ///< queued/running/paused/completed/failed/trashed
    long long totalBytes = -1;
    long long downloadedBytes = 0;
    long long speed = 0;
    std::string error;
    int fileDeleted = 0;        ///< 进垃圾箱时是否已删掉本地文件（1 = 已删）
    std::string createdAt;
    std::string updatedAt;
    std::string finishedAt;
};

/// download.db 的建库与读写（表：download_items 下载项 + download_settings 模块参数）。
class DownloadDb {
public:
    DownloadDb() = default;
    ~DownloadDb();
    DownloadDb(const DownloadDb&) = delete;
    DownloadDb& operator=(const DownloadDb&) = delete;

    /// 打开（不存在则建库建表）；失败返回 false（err 有值）。
    bool open(const std::string& path, std::string* err);
    void close();
    bool isOpen() const;

    long long insert(const DownloadRow& row, std::string* err);
    bool updateProgress(long long id, long long total, long long done, long long speed,
                         const std::string& state, const std::string& error, std::string* err);
    bool updateState(long long id, const std::string& state, const std::string& error,
                      std::string* err);
    bool updatePaths(long long id, const std::string& dirPath, const std::string& filePath,
                     std::string* err);
    /// 移入垃圾箱：写 state=trashed + file_deleted（是否已删本地文件）。
    bool updateTrashed(long long id, bool fileDeleted, std::string* err);
    bool remove(long long id, std::string* err);
    bool clearTrash(std::vector<long long>* removedIds, std::string* err);
    std::vector<DownloadRow> list(const std::string& state, std::string* err);
    DownloadRow get(long long id, std::string* err);

    int getSettingInt(const std::string& key, int dflt);
    bool setSetting(const std::string& key, const std::string& value, std::string* err);

    /// 任务级重试计数（键 = retry:<下载项 id>）：读不到返回 0。
    /// 用途：下载失败后自动重排队（带断点续传），超过上限才判终态失败。
    int getRetryCount(long long id);
    /// 重试计数 +1（返回加后的值）。
    int bumpRetryCount(long long id);
    /// 清掉该任务的重试计数（任务成功或被移除时调用）。
    void clearRetryCount(long long id);

private:
    bool exec(const std::string& sql, std::string* err);

    sqlite3* db_ = nullptr;
};

}  // namespace agent::download::manager

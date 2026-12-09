// runtime_progress.cpp —— 下载进度聚合：按 tag 取下载管理器里最新的一条运行时任务。
#include "runtime_progress.h"

#include "../_util/midware_download.h"
#include "download/manager/dl_manager.h"

namespace midware::runtime {

namespace {

/// 运行时安装任务的 tag 前缀（runtime:<lang>:<version>）。
const char kRuntimeTag[] = "runtime:";

/// 这条下载任务是不是还在跑（排队 / 下载中 / 已暂停）。
bool isActiveState(const std::string& s) {
    return s == "queued" || s == "running" || s == "paused";
}

/// 同一 tag 有多条记录时挑哪一条：优先「还在跑」的，其次更新时间最新的。
bool betterThan(const DownloadProgress& cur, const DownloadProgress& cand) {
    if (cand.active != cur.active) return cand.active;
    if (cand.updatedAt != cur.updatedAt) return cand.updatedAt > cur.updatedAt;
    return cand.downloaded > cur.downloaded;
}

}  // namespace

std::map<std::string, DownloadProgress> downloadProgressMap() {
    std::map<std::string, DownloadProgress> out;
    std::string err;
    const auto rows = midware::downloadManager().list(std::string(), &err);
    for (const auto& r : rows) {
        if (r.tag.rfind(kRuntimeTag, 0) != 0) continue;
        DownloadProgress p;
        p.downloaded = r.downloadedBytes;
        p.state = r.state;
        p.updatedAt = r.updatedAt;
        p.active = isActiveState(r.state);
        if (r.totalBytes > 0) {
            p.percent = static_cast<int>((r.downloadedBytes * 100) / r.totalBytes);
            if (p.percent > 100) p.percent = 100;
        }
        auto it = out.find(r.tag);
        if (it == out.end() || betterThan(it->second, p)) out[r.tag] = p;
    }
    return out;
}

}  // namespace midware::runtime

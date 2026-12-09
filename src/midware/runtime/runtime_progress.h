// runtime_progress.h —— 下载进度聚合：按 tag 把下载管理器里的任务汇成版本行的百分比与状态。
#pragma once

#include <map>
#include <string>

namespace midware::runtime {

/// 一条下载任务的进度摘要。
struct DownloadProgress {
    int percent = 0;         ///< 已下载百分比（0-100）
    long long downloaded = 0;///< 已下载字节
    std::string state;       ///< 下载态（queued/running/paused/completed/failed）
    std::string updatedAt;   ///< 最近更新时间（同一 tag 取最新的一条）
    bool active = false;     ///< 是不是还在跑（排队 / 下载中 / 已暂停）
};

/// 下载进度表：tag → 进度摘要（只收 runtime: 前缀的运行时安装任务）。
std::map<std::string, DownloadProgress> downloadProgressMap();

}  // namespace midware::runtime

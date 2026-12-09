// midware/_util/midware_download.h —— midware 层的下载管理器入口（其它模块调下载走这里）
#pragma once

#include <functional>
#include <string>

namespace agent::download::manager {
class DownloadManager;
}

namespace midware {

/// 全局下载管理器（懒初始化：存储根 = paths::storageRoot()，与 registry.db 同级）。
/// 其它模块发起下载的用法：
///   midware::downloadManager().enqueue(req, &err);
agent::download::manager::DownloadManager& downloadManager();

/// 下载事件回调（不把 utils/download 的行结构泄到 midware 层，只暴露这五个字段）。
/// 参数：id = 任务 id；tag = 业务标签；state = 状态；filePath = 落盘文件；error = 失败原因。
using DownloadEvent = std::function<void(long long id, const std::string& tag, const std::string& state,
                                           const std::string& filePath, const std::string& error)>;

/// 注册下载事件监听（全局单例；多个模块各注册一个，互不影响）。
void addDownloadListener(DownloadEvent cb);

}  // namespace midware

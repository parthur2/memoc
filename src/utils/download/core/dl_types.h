// dl_types.h —— 下载核心公共类型：状态、进度、任务参数（配置数据驱动，不写死行为）
#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace agent::download::core {

/// 下载任务状态（与 download.db 的 state 列同名同值）。
enum class TaskState {
    Queued,
    Running,
    Paused,
    Completed,
    Failed,
    Canceled,
};

/// 状态 → 落库字符串（queued/running/paused/completed/failed/canceled）。
const char* stateName(TaskState s);

/// 任务进度快照（回调给管理层，落库 + 推 UI）。
struct Progress {
    long long total = -1;       ///< 总字节；-1 = 未知
    long long downloaded = 0;    ///< 已下载字节
    long long speed = 0;        ///< 当前速度（字节/秒）
    TaskState state = TaskState::Queued;
    std::string error;          ///< 失败原因（state=Failed 时有值）
};

/// 任务参数（并发数 / 分片大小 / 超时 / 重试次数 —— 全部可配，不写死）。
struct TaskConfig {
    int chunk_threads = 4;              ///< 单任务内并发分片线程数
    long long chunk_size = 4LL << 20;   ///< 分片大小（字节）
    int timeout_sec = 30;               ///< 单次收发超时（秒）
    bool verify_ssl = true;             ///< 是否校验服务端证书
    int max_retries = 3;                ///< 单分片失败重试次数
    int probe_timeout_sec = 15;         ///< 探测超时（秒）
};

/// 一次下载任务的输入。
struct TaskRequest {
    std::string url;        ///< 资源地址
    std::string dir_path;   ///< 任务目录（.part 与状态文件落在这里）
    std::string file_name;  ///< 目标文件名
    long long download_id = 0;  ///< 所属下载项 id（管理层用它做失败重排队；0 = 无）
    /// 同一份文件的候选源（公共镜像 / 备用节点）；探测通过后分片跨源轮转 ⇒ 多源并发。
    std::vector<std::string> mirror_urls;
    /// 额外请求头（探测与每个分片都带上）；如 GitHub 资产端点要 Accept: application/octet-stream。
    std::vector<std::pair<std::string, std::string>> headers;
    TaskConfig config;
};

/// 进度回调（管理层用它更新落库与推 UI）。
using ProgressCallback = std::function<void(const Progress&)>;

}  // namespace agent::download::core

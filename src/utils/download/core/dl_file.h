// dl_file.h —— .part 分片文件的随机偏移写入 + 断点状态文件（二进制，原子替换）
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace agent::download::core {

/// .part 文件：多线程各写各的区间（写偏移由调用方给，不共享文件指针）。
class PartFile {
public:
    PartFile() = default;
    ~PartFile();
    PartFile(const PartFile&) = delete;
    PartFile& operator=(const PartFile&) = delete;

    /// 打开（不存在则创建）；total >= 0 时预分配到该长度。
    /// 参数：path = 文件路径；total = 目标长度（-1 = 不预分配）；err = 失败原因。
    bool open(const std::string& path, long long total, std::string* err);
    /// 在指定偏移写入；失败返回 false（err 有值）。
    bool writeAt(long long offset, const char* data, size_t len, std::string* err);
    void close();
    bool isOpen() const;

private:
    void* handle_ = nullptr;   ///< Windows: HANDLE；POSIX: int
    std::string path_;
};

/// 断点状态：分片各自已下载的字节数（支持续传的最小信息集）。
struct ResumeState {
    long long total = -1;
    long long chunk_size = 0;
    bool supports_range = false;
    std::string url;
    std::vector<long long> chunk_done;
};

/// 读断点状态；文件不存在返回 false（err 不填）。
bool loadState(const std::string& path, ResumeState* out, std::string* err);

/// 写断点状态（先写临时文件再改名 ⇒ 崩溃不留半截状态）。
bool saveState(const std::string& path, const ResumeState& st, std::string* err);

/// 删掉 .part 与状态文件（取消时用）。
void removePart(const std::string& part_path, const std::string& state_path);

}  // namespace agent::download::core

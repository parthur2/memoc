// file_change_tracker.h —— 文件改动收集（<changelist> 聚合）公共组件
// 主会话(midware)与子 Agent 共用同一套实现，避免两处口径漂移。
#pragma once

#include <map>
#include <string>
#include <vector>

namespace memoc::util {

// 一条文件改动（file_write / file_edit 等会改文件的工具）。
struct FileChangeItem {
    std::string action;        // 工具名（file_write / file_edit）
    std::string path;          // 目标文件路径（展示用）
    std::string description;   // 中文描述（来自工具 meta，可空）
    bool        ok = true;     // 执行是否成功
    long long   duration_ms = 0;
    long long   add_lines = 0;    // 新增行数(+)
    long long   del_lines = 0;    // 删除行数(-)
    long long   bytes_after = 0;  // 改动后字节数
    std::string last_update;      // 改动后 mtime("yyyy-MM-dd HH:mm")
};

// 把 items 聚成 <changelist>...</changelist> XML（按文件唯一：同文件多次修改只出一行）。
std::string buildChangelistXml(const std::vector<FileChangeItem>& items);

// 是否是「会改文件」的工具（file_write / file_edit / file_*；只读的 file_read / file_dir 不算）。
bool isFileMutatingAction(const std::string& action);

// 收集器：改文件工具**执行前**快照、**执行后**算增删行数，收口时聚成 XML。
class FileChangeTracker {
public:
    // 执行前快照：记下行数/字节数（文件不存在 → existed=false）。
    void snapshotBefore(const std::string& path, const std::string& action);
    // 执行后统计：算 +/- 行数与大小、mtime，按文件合并进 items。
    void collectAfter(const std::string& path, const std::string& action, bool ok, long long ms);
    // 收口：聚成 <changelist> XML 原文。
    std::string toXml() const;
    // 已收集的条目（只读）。
    const std::vector<FileChangeItem>& items() const { return items_; }

private:
    struct Snapshot {
        bool      existed = false;
        long long lines = 0;
        long long bytes = 0;
    };
    std::vector<FileChangeItem> items_;
    std::map<std::string, Snapshot> snaps_;
};

}  // namespace memoc::util

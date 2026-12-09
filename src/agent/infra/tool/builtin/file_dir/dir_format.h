// builtin/file_dir/dir_format.h —— dir 兼容排版：卷头两行 / 条目行 / 汇总行。
#pragma once

#include <string>

namespace agent::infra::builtin::file_dir {

// 一个目录条目（对应 dir 输出里的一行）。
struct DirEntry {
    std::string name;                  // 条目名（. 与 .. 也是条目）
    bool is_dir = false;               // 目录显示 <DIR>，不显示大小
    unsigned long long size = 0;       // 文件字节数
    long long mtime = 0;               // 最后修改时刻（Unix 秒）
};

// 卷信息：卷头两行 + bytes free。
struct VolumeInfo {
    bool have_volume = false;          // false = 取不到 ⇒ 不出卷头
    std::string volume_name;           // 盘符 "D" 或 UNC "\\server\share"
    std::string label;                 // 卷标（空 = 无标）
    std::string serial;                // 序列号 "BAE1-08EA"
    unsigned long long free_bytes = 0; // 可用空间（bytes free）
};

// 取路径所在卷的信息（Windows 才有卷头；其它平台 have_volume=false）。
VolumeInfo queryVolumeInfo(const std::string& abs_path);

// 千分位数字（1234 → "1,234"）。
std::string formatNumber(unsigned long long v);

// 时间戳：系统短日期 + 两个空格 + 短时间（本机 = "2026/10/31  03:54"）。
std::string formatTimestamp(long long mtime);

// 卷头两行（卷名 + 序列号）。
std::string formatVolumeHeader(const VolumeInfo& v);

// 条目行（时间戳 + 19 字符字段 + 名字）。
std::string formatEntryLine(const DirEntry& e);

// " Directory of <路径>" 行 / "     Total Files Listed:" 行。
std::string formatDirectoryHeader(const std::string& abs_path);
std::string formatTotalHeader();

// 汇总行："N File(s) X bytes" / "N Dir(s) X bytes free"。
std::string formatFileSummary(long long file_count, unsigned long long bytes);
std::string formatDirSummary(long long dir_count, unsigned long long free_bytes);

}  // namespace agent::infra::builtin::file_dir

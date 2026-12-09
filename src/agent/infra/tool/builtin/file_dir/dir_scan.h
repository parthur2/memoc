// builtin/file_dir/dir_scan.h —— 目录扫描：列一层 / 递归；通配符过滤；深度与条目上限。
#pragma once

#include <string>
#include <vector>

#include "infra/tool/builtin/file_dir/dir_format.h"

namespace agent::infra::builtin::file_dir {

// 扫描参数。
struct ScanOptions {
    std::string pattern;        // 空 = 不过滤（此时显示 . 与 ..）
    bool recursive = false;     // true = 递归（等价 dir /s）
    int max_depth = -1;         // -1 = 不限；0 = 只本层
    long long max_entries = 0;  // 0 = 不限
};

// 一个目录块（对应 dir 的一个 " Directory of ..." 块）。
struct DirBlock {
    std::string abs_path;
    std::vector<DirEntry> entries;
};

// 扫描结果（汇总数字只统计**已输出**的条目）。
struct ScanResult {
    std::vector<DirBlock> blocks;
    bool truncated = false;      // 触到条目上限
    long long total_files = 0;
    unsigned long long total_bytes = 0;
    long long total_dirs = 0;
    std::string error;           // 根不是目录时非空
};

// 扫描目录；根不是目录 ⇒ res.error 非空。
ScanResult scanDirectory(const std::string& abs_path, const ScanOptions& opt);

}  // namespace agent::infra::builtin::file_dir

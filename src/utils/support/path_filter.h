// utils/support/path_filter.h —— 变更文件列表的显示过滤：白名单 glob 优先，其次排除构建产物。
// 只决定「是否列出来」，不删除也不跳过文件本身。
#pragma once

#include <string>
#include <vector>

namespace memoc::util {

// 单条 glob 匹配：* 不跨段，** 跨段，? 单字符，其余字面量，大小写不敏感。
// name 需是归一化后的相对路径（如 "src/main.cpp"）。
bool matchGlob(const std::string& name, const std::string& pattern);

// true 表示按启发式应过滤：build/Release 等目录、obj/o/dll/exe 等构建产物后缀、日志文件。
bool isDefaultIgnored(const std::string& normalizedPath);

// 白名单命中即保留，否则命中默认排除则丢弃，其余保留。
// path 为空返回 false；project_dir 非空时把 path 相对化后再判定。
bool shouldShowChangedFile(const std::string& path,
                           const std::string& project_dir,
                           const std::vector<std::string>& whitelist);

}  // namespace memoc::util

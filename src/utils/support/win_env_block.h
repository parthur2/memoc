// win_env_block.h —— Windows 子进程环境块组装（父进程环境 + 覆盖/追加项）
// 只在 Windows 编译；非 Windows 下本头文件为空（调用方用 #ifdef 隔离）。
#pragma once

#ifdef _WIN32

#include <map>
#include <string>

namespace memoc::util {

/// 父进程环境 + overrides（键名大小写不敏感：同名覆盖，不同名追加）⇒ UTF-16 环境块（双 0 结尾）。
/// overrides 为空 ⇒ 返回空串（调用方传 NULL 给 CreateProcessW = 继承父进程环境）。
std::wstring buildWinEnvBlock(const std::map<std::string, std::string>& overrides);

/// 父进程环境里某个变量的**完整**值（键名大小写不敏感；没有则空串；不截断）。
std::wstring parentEnvValueW(const std::string& key);

}  // namespace memoc::util

#endif  // _WIN32

// runtime_system.h —— 系统语言环境探测：找可执行文件 + 跑一次抽版本号
#pragma once

#include <string>
#include <vector>

#include "runtime_types.h"

namespace midware::runtime {

/// 系统 PATH 拆成的目录列表（**排除 memoc 自己管的目录**：shims / runtimes / 内置种子）。
/// 排除的理由：memoc 托管的版本不算「系统环境」——否则「切到系统环境」切的还是 memoc 那份。
std::vector<std::string> systemPathDirs(const std::string& storageRoot, const std::string& exeDir);

/// 探测系统里已装的某语言环境。
/// 搜索范围：catalog 指定的候选目录 + 环境变量指向的目录 + 系统 PATH。
/// found = 找到了可执行文件；version = 抽到的版本号（抽不到时为空串，不影响 found）。
SystemEnv detectSystemEnv(const LangDef& def, const std::string& storageRoot, const std::string& exeDir);

/// 跑一次可执行文件并抓输出（stdout + stderr 合并）；起不来返回空串。
std::string probeExeOutput(const std::string& exePath, const std::vector<std::string>& args);

/// 从文本里抽版本号（pattern 非空时按正则取第一个捕获组；否则取第一个 x.y.z 形态）。
std::string extractVersionText(const std::string& text, const std::string& pattern);

/// 拼平台原生的可执行文件路径（Windows 用反斜杠：前斜杠会让 cmd.exe 报「找不到指定的路径」）。
std::string nativeExePath(const std::string& dir, const std::string& name);

}  // namespace midware::runtime

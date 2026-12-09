// runtime_env.h —— 运行时环境：给子进程注入 PATH 与 skillhub 相关变量
#pragma once

#include <map>
#include <string>
#include <vector>

namespace midware::runtime {

/// 用户主目录（HOME → USERPROFILE → HOMEDRIVE+HOMEPATH 依次兜底；都没有返回空串）。
std::string userHomeDir();

/// 读一个环境变量（Windows 走 API 且**两段式取长度** ⇒ 长值不会被截断；其余走 getenv）。
std::string envValueOf(const char* key);

/// 拼 memoc 自己的 PATH 段：shims → 各语言**激活环境**的 bin 目录 → ~/.local/bin → ~/.skillhub。
/// 只产出 memoc 段，**不含系统 PATH**：系统 PATH 由 proc 层从父进程环境取（见 proc::kEnvPathPrepend）。
/// 参数：storageRoot = 存储根；exeDir = 程序目录；envDirs = 语言 id → 该语言激活环境的可执行目录列表。
/// 🔴 激活的是**本地已装环境**时，这里放它自己的目录（memoc 托管的那份不进 PATH，避免遮蔽）。
std::string runtimePathPrefix(const std::string& storageRoot, const std::string& exeDir,
                              const std::map<std::string, std::vector<std::string>>& envDirs);

/// 技能安装目录（memoc 的 skill 宿主根）：<storageRoot>/skills。
std::string skillsDirOf(const std::string& storageRoot);

}  // namespace midware::runtime

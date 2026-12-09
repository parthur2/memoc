// runtime_local.h —— 本地多版本环境搜索：扫候选根目录，逐个版本目录读版本号。
// 版本号从**可执行文件自己**读（不靠目录名猜：rustup 里有 stable / nightly 这类非标准名）。
#pragma once

#include <string>
#include <vector>

#include "runtime_types.h"

namespace midware::runtime {

/// 展开一个候选根（支持末尾通配，如 C:\Qt\Qt*）⇒ 实际存在的目录列表。
std::vector<std::string> expandRoots(const std::vector<std::string>& roots);

/// 扫一门语言的本地多版本环境。
/// 候选根 = catalog 的 local_roots（按 local_depth 往下找版本目录）+
///          system_dirs / system_env_vars 指向的目录（目录本身算一个版本）。
/// 参数：def = 语言定义；exeDir = 程序目录（用于解析 %USERPROFILE% 之类的占位）。
std::vector<LocalEnv> scanLocalEnvs(const LangDef& def, const std::string& exeDir);

/// 扫一个家族（C++ 的 msvc / mingw / clang）下的本地环境。
std::vector<LocalEnv> scanFlavorEnvs(const FlavorDef& flavor, const LangDef& def,
                                      const std::string& exeDir);

/// 读一个可执行文件的版本号（跑 --version / 目录里的版本文件；读不到返回空串）。
std::string readExeVersion(const std::string& exePath, const LangDef& def);

/// 候选根里的一个版本目录 → 可执行文件路径（存在才返回）。
std::string exeInDir(const std::string& dir, const LangDef& def);

/// 相对可执行文件路径的目录部分（bin\\rustc.exe ⇒ bin；node.exe ⇒ 空串）。
std::string dirOfRelExe(const std::string& exeRel);

}  // namespace midware::runtime

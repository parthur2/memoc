// utils/support/path_util.h —— 路径工具：UTF-8 路径构造、分隔符归一、相对化、按行追加文件。
#pragma once

#include <filesystem>
#include <string>

namespace memoc::util {

// UTF-8 路径 → std::filesystem::path。Windows 内部走 UTF-16，中文路径不乱码。
std::filesystem::path utf8Path(const std::string& utf8_path);

// 反斜杠转正斜杠、去掉前导 "./"、去掉尾随 "/"。
std::string normalizePath(std::string s);

// 路径末段名（目录名 / 文件名）。path 为空或末段为空 ⇒ 空串。
std::string baseName(const std::string& path);

// p 为绝对路径时原样返回；否则拼到 project_dir 下并 lexically_normal。
// p 为空或 project_dir 为空时原样返回 p（落到进程 CWD）；出异常记 warn 并返回 p。
std::string resolvePath(const std::string& p, const std::string& project_dir);

// 追加文本到文件，不存在则创建；二进制追加不吞字节。成功返回 true。
bool appendFile(const std::string& path, const std::string& text);

// 把 path 归一化成绝对路径，并校验它必须落在 root 之下（防 "..\.." 越权）。
// root 为空 = 不做白名单校验。成功返回 true 并写 *out；
// 失败返回 false 并写 *err（已含原因前缀，可直接展示给模型/用户）。
bool resolveUnderRoot(const std::string& in, const std::string& root,
                      std::string* out, std::string* err);

// abs 相对 root 的相对路径（正斜杠分隔）；不在 root 之下 / 参数为空 ⇒ 空串。
// 用途：软删除（回收站要保留原相对路径结构）、回执里的相对路径展示。
std::string relativeUnderRoot(const std::string& abs, const std::string& root);

// 确保 abs 的父目录存在（不存在则创建）。成功返回 true。
bool ensureParentDir(const std::string& abs);

// 读文件的字节数 + 行数（行数 = '\n' 个数 + 1，末尾无换行也计一行）。
// 文件不存在 / 读不到 → false（*bytes/*lines 不写）。
bool fileSizeLines(const std::string& path, long long* bytes, int* lines);

// 文件最后修改时刻 "yyyy-MM-dd HH:mm"（本地时区）；读不到 → 空串。
std::string fileLastUpdate(const std::string& path);

}  // namespace memoc::util

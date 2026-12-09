// utils/support/os_util.h —— 运行平台识别（供 agent yaml 的 {os_name} 占位符渲染）。
#pragma once

#include <string>

namespace memoc::util {

// 当前操作系统名：Windows / Linux / macOS（其它平台返回 "Unknown"）。
// 用途：agent/*.yaml 的 {os_name} 占位符 —— 告诉模型 shell 用哪套命令语法
//（Windows=cmd，Linux/macOS=sh/bash），否则模型会在 Windows 上跑 ls / cat / pwd。
std::string currentOsName();

// 当前操作系统的小写键：windows / linux / macos（其它平台返回 "unknown"）。
// 用途：agent/*.yaml 的 shell_commands 表按这个键取本平台的命令对照表。
inline std::string currentOsKey() {
    std::string k = currentOsName();
    for (char& c : k)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return k;
}

}  // namespace memoc::util

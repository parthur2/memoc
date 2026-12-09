// apps/agent_cli_internal.h —— agent_cli 最小化内部声明(新 arch only)
// Phase 11 改造:仅保留 utf8Args / exeDir helper,所有旧 dialog/record/perm 相关接口都删了。
#pragma once

#include <string>
#include <vector>

namespace agent_cli {

// agent_cli.exe 所在目录(UTF-8)。命令解析/配置装载要用。
std::string exeDir();

// 命令行参数 UTF-8 规范化:Windows 端把 wchar_t argv 转 UTF-8,避免 CJK 乱码。
std::vector<std::string> utf8Args(int argc, char** argv);

}  // namespace agent_cli

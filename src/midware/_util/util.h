// util.h —— midware 无 CEF 依赖的公共工具声明
// 用途：midware 之外的非 CEF 代码（如 agent_chat）可安全 include
#pragma once
#include <string>

namespace midware {

void Log(const char* fmt, ...);
void WriteErrorLog(const char* fmt, ...);
std::string JsonEscape(const std::string& s);

}  // namespace midware

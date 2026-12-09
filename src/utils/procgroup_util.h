// procgroup_util.h —— 公共小工具（跨平台，双实现）
//   Windows: FormatW / GetExeDir(wstring) / LogInfoW(wchar)
//   Linux/mac: GetExeDir(string UTF-8) / LogInfoU8(char)
#pragma once
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
// FormatW 按 fmt 格式化宽串返回；GetExeDir 返回 exe 所在目录（不含末尾反斜杠）。
std::wstring FormatW(const wchar_t* fmt, ...);
std::wstring GetExeDir();
enum LogLevel { LL_Info = 0, LL_Warn, LL_Error };
void LogW(const wchar_t* fmt, ...);
void LogInfoW(const wchar_t* fmt, ...);
void LogWarnW(const wchar_t* fmt, ...);
void LogErrorW(const wchar_t* fmt, ...);

#else // ---- Linux / macOS ----
#include <cstdarg>
// GetExeDir 返回 exe 所在目录（UTF-8，含末尾斜杠）。
std::string GetExeDir();
enum LogLevel { LL_Info = 0, LL_Warn, LL_Error };
// 追加写 <exeDir>app_log.txt（UTF-8），格式 [HH:MM:SS] [级别] 消息
void LogInfoU8(const char* fmt, ...);
void LogWarnU8(const char* fmt, ...);
void LogErrorU8(const char* fmt, ...);

#endif

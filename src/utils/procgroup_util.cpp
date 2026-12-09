// procgroup_util.cpp —— 公共小工具实现（跨平台，双实现）
#include "procgroup_util.h"

#include <cstdarg>
#include <cstdio>
#include <filesystem>

#ifdef _WIN32
#include <wchar.h>

std::wstring FormatW(const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    buf[1023] = L'\0';
    return buf;
}

std::wstring GetExeDir() {
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
    while (n > 0 && path[n - 1] != L'\\' && path[n - 1] != L'/') n--;
    path[n] = L'\0';
    return std::wstring(path);
}

static void LogImpl(LogLevel lv, const wchar_t* fmt, va_list ap) {
    wchar_t buf[1024];
    _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, fmt, ap);
    buf[1023] = L'\0';

    std::wstring dir = GetExeDir() + L"\\logs";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring file = dir + L"\\app_log.txt";
    FILE* f = nullptr;
    _wfopen_s(&f, file.c_str(), L"a, ccs=UTF-8");
    if (!f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    const wchar_t* tag = lv == LL_Error ? L"ERROR" : (lv == LL_Warn ? L"WARN" : L"INFO");
    fwprintf(f, L"[%02u:%02u:%02u] [%s] %ls\n", st.wHour, st.wMinute, st.wSecond, tag, buf);
    fclose(f);
}

void LogW(const wchar_t* fmt, ...) { va_list ap; va_start(ap, fmt); LogImpl(LL_Info, fmt, ap); va_end(ap); }
void LogInfoW(const wchar_t* fmt, ...) { va_list ap; va_start(ap, fmt); LogImpl(LL_Info, fmt, ap); va_end(ap); }
void LogWarnW(const wchar_t* fmt, ...) { va_list ap; va_start(ap, fmt); LogImpl(LL_Warn, fmt, ap); va_end(ap); }
void LogErrorW(const wchar_t* fmt, ...) { va_list ap; va_start(ap, fmt); LogImpl(LL_Error, fmt, ap); va_end(ap); }

#else // ==================== Linux / macOS ====================
#include <unistd.h>
#include <limits.h>
#include <cstring>
#include <ctime>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

std::string GetExeDir() {
#ifdef __APPLE__
    uint32_t size = 0;
    _NSGetExecutablePath(NULL, &size);
    std::string buf(size, 0);
    if (_NSGetExecutablePath(&buf[0], &size) != 0) return "./";
    char resolved[PATH_MAX];
    if (realpath(buf.c_str(), resolved)) buf = resolved;
    size_t p = buf.find_last_of('/');
    return (p == std::string::npos) ? "./" : buf.substr(0, p + 1);
#else
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return "./";
    buf[n] = '\0';
    std::string s(buf);
    size_t p = s.find_last_of('/');
    return (p == std::string::npos) ? "./" : s.substr(0, p + 1);
#endif
}

static void LogImplU8(LogLevel lv, const char* fmt, va_list ap) {
    char buf[1024];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    std::string dir = GetExeDir() + "/logs";
    std::filesystem::create_directories(dir);
    std::string file = dir + "/app_log.txt";
    FILE* f = fopen(file.c_str(), "ab");
    if (!f) return;
    time_t t = time(NULL); struct tm lt; localtime_r(&t, &lt);
    const char* tag = lv == LL_Error ? "ERROR" : (lv == LL_Warn ? "WARN" : "INFO");
    fprintf(f, "[%02d:%02d:%02d] [%s] %s\n", lt.tm_hour, lt.tm_min, lt.tm_sec, tag, buf);
    fclose(f);
}
void LogInfoU8(const char* fmt, ...) { va_list ap; va_start(ap, fmt); LogImplU8(LL_Info, fmt, ap); va_end(ap); }
void LogWarnU8(const char* fmt, ...) { va_list ap; va_start(ap, fmt); LogImplU8(LL_Warn, fmt, ap); va_end(ap); }
void LogErrorU8(const char* fmt, ...) { va_list ap; va_start(ap, fmt); LogImplU8(LL_Error, fmt, ap); va_end(ap); }

#endif

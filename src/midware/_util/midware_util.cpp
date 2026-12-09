// midware_util.cpp — midware 公共小工具（log / json / DirU8 / session history 路径）
#include "util.h"
#include "../config/agent_config.h"   // AgentConfig::instance() + cwdFor（sessionHistory* 用）
#include "log_format.h"                // detail::formatBounded —— Log 的有界格式化内核（P0 修复）
#include "../utils/process.h"
#include "../utils/procgroup_util.h"
#include "../../utils/support/path_util.h"   // memoc::util::utf8Path（中文路径按 UTF-8 处理）
#include <cstdio>
#include <cstdarg>
#include <filesystem>
#include <fstream>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace midware {

    // 🔴 有界实现：单行长度不可控（可能含完整 prompt），一律走 log_format.h 的 formatBounded；
    //   禁止「缓冲区不足即 fail-fast」的写法（vsprintf_s 会以 0xC0000409 打死进程）。
void Log(const char* fmt, ...) {
    constexpr std::size_t kLogMaxBytes = 4096;
    va_list a; va_start(a, fmt);
    const std::string line = detail::formatBounded(fmt, a, kLogMaxBytes);
    va_end(a);
#ifdef _WIN32
    static std::wstring p = GetExeDir() + L"\\cef_app.log";
    FILE* f = nullptr;
    _wfopen_s(&f, p.c_str(), L"a");
#else
    static std::string p = GetExeDir() + "cef_app.log";
    FILE* f = fopen(p.c_str(), "a");
#endif
    if (f) { fprintf(f, "%s\n", line.c_str()); fclose(f); }
}

    // 与 Log 共用同一个有界内核（全仓只保留一份有界格式化实现）。
    // 超限会追加 `…<截断 N 字节>`，避免静默截断（读者无法区分「日志本来就短」与「被截了」）。
void WriteErrorLog(const char* fmt, ...) {
    constexpr std::size_t kErrLogMaxBytes = 2048;
    va_list a; va_start(a, fmt);
    const std::string line = detail::formatBounded(fmt, a, kErrLogMaxBytes);
    va_end(a);
#ifdef _WIN32
    std::wstring dir = GetExeDir() + L"\\logs";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring p = dir + L"\\error.log";
    FILE* f = nullptr;
    _wfopen_s(&f, p.c_str(), L"a");
#else
    std::string dir = GetExeDir() + "/logs";
    std::filesystem::create_directories(dir);
    std::string p = dir + "/error.log";
    FILE* f = fopen(p.c_str(), "a");
#endif
    if (f) {
#ifdef _WIN32
        SYSTEMTIME st; GetLocalTime(&st);
        fprintf(f, "[%04d-%02d-%02d %02d:%02d:%02d] %s\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, line.c_str());
#else
        fprintf(f, "%s\n", line.c_str());
#endif
        fclose(f);
    }
}

std::string JsonEscape(const std::string& s) {
    std::string r;
    for (unsigned char c : s) {
        if (c == '\\') r += "\\\\";
        else if (c == '"') r += "\\\"";
        else if (c == '\n') r += "\\n";
        else if (c == '\r') r += "\\r";
        else if (c == '\t') r += "\\t";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); r += b; }
        else r += (char)c;
    }
    return r;
}

std::string JsonGet(const std::string& j, const std::string& key) {
    std::string k = "\"" + key + "\"";
    size_t p = j.find(k);
    if (p == std::string::npos) return "";
    p += k.size();
    while (p < j.size() && (j[p] == ':' || j[p] == ' ')) p++;
    if (p >= j.size()) return "";
    if (j[p] == '"') {
        p++;
        std::string r;
        while (p < j.size() && j[p] != '"') {
            if (j[p] == '\\' && p + 1 < j.size()) {
                p++;
                char c = j[p];
                if (c == 'n') r += '\n'; else if (c == 't') r += '\t';
                else if (c == 'r') r += '\r'; else if (c == '\\') r += '\\';
                else if (c == '"') r += '"'; else r += c;
            } else r += j[p];
            p++;
        }
        return r;
    }
    std::string r;
    while (p < j.size() && j[p] != ',' && j[p] != '}' && j[p] != ' ' && j[p] != ':') {
        r += j[p]; p++;
    }
    return r;
}

std::string DirU8() {
#ifdef _WIN32
    std::wstring w = GetExeDir();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, NULL, 0, NULL, NULL);
    if (n <= 1) return std::string("");
    std::string out(static_cast<size_t>(n - 1), '\0');
    int wrote = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &out[0], n, NULL, NULL);
    if (wrote <= 0) return std::string("");
    out.resize(static_cast<size_t>(wrote - 1));
    return out;
#else
    return GetExeDir();
#endif
}

std::string sanitizeSidForFilename(const std::string& sid) {
    std::string out;
    out.reserve(sid.size());
    for (unsigned char c : sid) {
        bool keep = (c >= 0x61 && c <= 0x7A) || (c >= 0x41 && c <= 0x5A)
                  || (c >= 0x30 && c <= 0x39) || c == 0x5F || c == 0x2D;
        out.push_back(keep ? (char)c : (char)0x5F);
    }
    return out.empty() ? std::string("default") : out;
}

static bool FileExistsUtf8(const std::string& p) {
    // 🔴 必须用 utf8Path：Windows 的窄字符路径按 ANSI(GBK) 解码 ⇒ 中文路径判不出来。
    std::ifstream f(memoc::util::utf8Path(p), std::ios::binary);
    return f.good();
}

// Per-sid history file path (legacy read / one-time import).
std::string sessionHistoryPath(const std::string& sid) {
    AgentConfig& cfg = AgentConfig::instance();
    cfg.ensureLoaded();
    return cfg.cwdFor(sid) + "/history_" + sanitizeSidForFilename(sid) + ".jsonl";
}

// Read path -- prefer the per-sid file, fall back to the legacy shared history.jsonl
// so sessions persisted by an earlier build are still rehydrated (migration path).
std::string sessionHistoryReadPath(const std::string& sid) {
    std::string p = sessionHistoryPath(sid);
    if (FileExistsUtf8(p)) return p;
    AgentConfig& cfg = AgentConfig::instance();
    cfg.ensureLoaded();
    std::string legacy = cfg.cwdFor(sid) + "/history.jsonl";
    return FileExistsUtf8(legacy) ? legacy : p;
}

} // namespace midware

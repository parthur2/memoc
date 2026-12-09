// platform_win.cpp —— 跨平台接口的 Windows 实现
//  Job Object(KILL_ON_JOB_CLOSE) + CreateProcessW + 匿名管道
#include "platform.h"
#include "support/win_env_block.h"
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstdarg>
#include <map>
#include <vector>

namespace plat {

// ================= 跨平台日志 =================
static std::string g_logPath;

void SetLogFile(const std::string& path) { g_logPath = path; }

static void WriteLog(const char* level, const char* fmt, va_list a) {
    char buf[1024];
    vsnprintf(buf, sizeof(buf), fmt, a);
    SYSTEMTIME st; GetLocalTime(&st);
    char head[80];
    snprintf(head, sizeof(head), "[%02u:%02u:%02u] [%s] ", st.wHour, st.wMinute, st.wSecond, level);
    std::string line = std::string(head) + buf;
    std::string p = g_logPath.empty() ? (ExeDir() + "process.log") : g_logPath;
    FILE* f = nullptr;
    fopen_s(&f, p.c_str(), "ab");
    if (!f) return;
    fwrite(line.data(), 1, line.size(), f);
    fwrite("\n", 1, 1, f);
    fclose(f);
}
void LogInfo (const char* fmt, ...) { va_list a; va_start(a, fmt); WriteLog("INFO",  fmt, a); va_end(a); }
void LogWarn (const char* fmt, ...) { va_list a; va_start(a, fmt); WriteLog("WARN",  fmt, a); va_end(a); }
void LogError(const char* fmt, ...) { va_list a; va_start(a, fmt); WriteLog("ERROR", fmt, a); va_end(a); }

// ================= 路径 =================
std::string ExeDir() {
    wchar_t buf[MAX_PATH]; GetModuleFileNameW(NULL, buf, MAX_PATH);
    std::wstring w(buf);
    size_t p = w.find_last_of(L'\\');
    std::wstring dir = (p == std::wstring::npos) ? L"" : w.substr(0, p + 1);
    std::string out;
    int len = WideCharToMultiByte(CP_UTF8, 0, dir.c_str(), -1, NULL, 0, NULL, NULL);
    if (len > 1) { out.resize(len - 1); WideCharToMultiByte(CP_UTF8, 0, dir.c_str(), -1, &out[0], len, NULL, NULL); }
    return out;
}
std::string SelfExe() {
    wchar_t buf[MAX_PATH]; GetModuleFileNameW(NULL, buf, MAX_PATH);
    std::wstring w(buf);
    std::string out;
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, NULL, 0, NULL, NULL);
    if (len > 1) { out.resize(len - 1); WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &out[0], len, NULL, NULL); }
    return out;
}

// ================= 子进程树（Job Object） =================
static HANDLE g_hJob = NULL;

bool Init() {
    g_hJob = CreateJobObjectW(NULL, L"memoc_CrossJob");
    if (!g_hJob) { LogError("[plat] CreateJobObjectW 失败 err=%lu", GetLastError()); return false; }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li; ZeroMemory(&li, sizeof(li));
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(g_hJob, JobObjectExtendedLimitInformation, &li, sizeof(li)))
        LogWarn("[plat] SetInformationJobObject 失败 err=%lu", GetLastError());
    LogInfo("[plat] Job 已创建");
    return true;
}

void Shutdown() {
    if (g_hJob) {
        TerminateJobObject(g_hJob, 0);
        CloseHandle(g_hJob);
        g_hJob = NULL;
        LogInfo("[plat] Shutdown：Job 已终止并关闭（整树清理）");
    }
}

void KillTree() {
    if (g_hJob) { TerminateJobObject(g_hJob, 0); LogInfo("[plat] KillTree：TerminateJobObject ok"); }
}

bool IsInGroup(long pid) {
    if (!g_hJob) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h) return false;
    BOOL in = FALSE; IsProcessInJob(h, g_hJob, &in);
    CloseHandle(h);
    return in == TRUE;
}

// ================= 启动（CreateProcessW + 匿名管道） =================
// 创建 stdin/stdout 匿名管道，返回 4 个句柄（R=读端 W=写端）
static bool MakePipes(HANDLE& hStdinR, HANDLE& hStdinW, HANDLE& hStdoutR, HANDLE& hStdoutW) {
    SECURITY_ATTRIBUTES sa; sa.nLength = sizeof(sa); sa.bInheritHandle = TRUE; sa.lpSecurityDescriptor = NULL;
    hStdinR = hStdinW = hStdoutR = hStdoutW = NULL;
    if (!CreatePipe(&hStdinR, &hStdinW, &sa, 0) || !CreatePipe(&hStdoutR, &hStdoutW, &sa, 0)) {
        LogError("[plat] CreatePipe 失败 err=%lu", GetLastError()); return false;
    }
    SetHandleInformation(hStdinW, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hStdoutR, HANDLE_FLAG_INHERIT, 0);
    return true;
}

// UTF-8 → 宽字符
static std::wstring Utf8ToW(const std::string& s) {
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, NULL, 0);
    std::wstring w(len > 0 ? len - 1 : 0, 0);
    if (len > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], len);
    return w;
}

bool Spawn(const std::string& exe, const std::vector<std::string>& args,
           bool joinGroup, bool withPipes, Proc& out, const std::string& cwd,
           const std::vector<std::pair<std::string, std::string>>& env) {
    Proc p;
    HANDLE hStdinR=NULL, hStdinW=NULL, hStdoutR=NULL, hStdoutW=NULL;
    if (withPipes && !MakePipes(hStdinR, hStdinW, hStdoutR, hStdoutW)) return false;

    std::wstring wexe = Utf8ToW(exe);
    std::wstring cmd = L"\"" + wexe + L"\"";
    for (auto& a : args) { cmd += L" \"" + Utf8ToW(a) + L"\""; }
    std::vector<wchar_t> cbuf(cmd.begin(), cmd.end()); cbuf.push_back(L'\0');

    STARTUPINFOW si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    if (withPipes) { si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = hStdinR; si.hStdOutput = hStdoutW; si.hStdError = hStdoutW; }
    PROCESS_INFORMATION pi; ZeroMemory(&pi, sizeof(pi));

    DWORD flags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT;
    std::wstring wcwd = cwd.empty() ? std::wstring() : Utf8ToW(cwd);
    std::map<std::string, std::string> envMap(env.begin(), env.end());
    const std::wstring envBlock = memoc::util::buildWinEnvBlock(envMap);
    if (!CreateProcessW(wexe.c_str(), &cbuf[0], NULL, NULL, TRUE, flags,
                        envBlock.empty() ? NULL : const_cast<wchar_t*>(envBlock.c_str()),
                        wcwd.empty() ? NULL : wcwd.c_str(), &si, &pi)) {
        LogError("[plat] CreateProcessW 失败 (%s) err=%lu", exe.c_str(), GetLastError());
        if (withPipes) { CloseHandle(hStdinR); CloseHandle(hStdinW); CloseHandle(hStdoutR); CloseHandle(hStdoutW); }
        return false;
    }
    if (withPipes) { CloseHandle(hStdinR); CloseHandle(hStdoutW); }

    p.pid = pi.dwProcessId; p.handle = pi.hProcess; p.exe = exe;
    p.in.a = hStdinW;
    p.out.a = hStdoutR;
    if (joinGroup && g_hJob) {
        if (AssignProcessToJobObject(g_hJob, pi.hProcess)) p.inGroup = true;
        else LogWarn("[plat] AssignProcessToJobObject 失败 pid=%ld err=%lu", p.pid, GetLastError());
    }
    LogInfo("[plat] 已启动 %s pid=%ld inJob=%d pipes=%d", exe.c_str(), p.pid, p.inGroup ? 1 : 0, withPipes ? 1 : 0);
    out = p;
    return true;
}

bool WriteTo(const Proc& p, const std::string& data) {
    if (!p.in.a) return false;
    DWORD written = 0;
    return WriteFile((HANDLE)p.in.a, data.data(), (DWORD)data.size(), &written, NULL) && written == data.size();
}

bool ReadFrom(const Proc& p, std::string& out, bool wait, long maxWaitMs) {
    if (!p.out.a) return false;
    out.clear();
    DWORD avail = 0;
    if (!PeekNamedPipe((HANDLE)p.out.a, NULL, 0, NULL, &avail, NULL)) return false;
    if (wait && avail == 0) {
        DWORD start = GetTickCount();
        while (avail == 0) {
            if (GetTickCount() - start >= (DWORD)maxWaitMs) return false;
            if (!PeekNamedPipe((HANDLE)p.out.a, NULL, 0, NULL, &avail, NULL)) return false;
            Sleep(10);
        }
    }
    if (avail == 0) return false;
    DWORD want = avail < 4096 ? avail : 4096;
    char buf[4096]; DWORD n = 0;
    if (!ReadFile((HANDLE)p.out.a, buf, want, &n, NULL) || n == 0) return false;
    out.assign(buf, n);
    return true;
}

void ClosePipes(Proc& p) {
    if (p.in.a)  { CloseHandle((HANDLE)p.in.a);  p.in.a  = NULL; }
    if (p.out.a) { CloseHandle((HANDLE)p.out.a); p.out.a = NULL; }
    if (p.handle) { CloseHandle((HANDLE)p.handle); p.handle = NULL; }
}

} // namespace plat

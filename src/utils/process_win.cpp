// utils/process_win.cpp —— 通用子进程管理模块的 **Windows** 实现
// 公共 API：运行/中止任意子程序、持句柄查信息/通信、Job 统一管理；内置监视线程
// 检测子进程退出并更新状态、记录退出码、写日志、触发回调。
#include "process.h"
#include "procgroup_util.h"
#include "support/text_util.h"
#include "support/thread_guard.h"
#include "support/win_env_block.h"
#include "support/warn_log.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <tlhelp32.h>
#include <unordered_map>

namespace proc {

// ============ 子进程环境变量提供者（全局一个；起子进程前调用）============
static EnvProvider g_envProvider;

void SetEnvProvider(EnvProvider p) {
    g_envProvider = std::move(p);
}

/// 把 provider 写的 PATH_PREPEND 与父进程完整 PATH 合并成最终 PATH。
/// 不变式：子进程 PATH ⊇ 父进程 PATH —— runtime 注入只做加法，不替换父环境。
static void mergePathPrepend(std::map<std::string, std::string>* env) {
    const auto it = env->find(kEnvPathPrepend);
    if (it == env->end()) return;
    const std::wstring prepend = memoc::util::utf8ToWide(it->second);
    env->erase(it);
    if (env->find("PATH") != env->end()) return;
    std::wstring merged = prepend;
    const std::wstring parent = memoc::util::parentEnvValueW("PATH");
    if (!merged.empty() && !parent.empty()) merged += L";";
    merged += parent;
    (*env)["PATH"] = memoc::util::wideToUtf8(merged);
}

/// 组装子进程环境块（父进程环境 + provider 的覆盖/追加）；没 provider ⇒ 空串 = 继承。
static std::wstring buildEnvBlock() {
    if (!g_envProvider) return std::wstring();
    std::map<std::string, std::string> extra;
    g_envProvider(&extra);
    mergePathPrepend(&extra);
    return memoc::util::buildWinEnvBlock(extra);
}

// ============ 可执行文件路径解析（CreateProcessW 的 lpApplicationName 不搜 PATH）============
namespace {

/// PATH 串按 ';' 切成目录列表（去空段）。
std::vector<std::wstring> splitPathDirs(const std::wstring& path) {
    std::vector<std::wstring> out;
    size_t start = 0;
    while (start <= path.size()) {
        const size_t pos = path.find(L';', start);
        const std::wstring seg =
            path.substr(start, pos == std::wstring::npos ? std::wstring::npos : pos - start);
        if (!seg.empty()) out.push_back(seg);
        if (pos == std::wstring::npos) break;
        start = pos + 1;
    }
    return out;
}

/// 文件存在且不是目录。
bool isExecFile(const std::wstring& p) {
    const DWORD attr = GetFileAttributesW(p.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

/// 在目录列表里找 exe（原名 / .exe / .com 依次试）。
std::wstring findInDirs(const std::vector<std::wstring>& dirs, const std::wstring& exe) {
    static const wchar_t* kExts[] = {L"", L".exe", L".com"};
    for (const auto& dir : dirs) {
        for (const wchar_t* ext : kExts) {
            const std::wstring cand = dir + L"\\" + exe + ext;
            if (isExecFile(cand)) return cand;
        }
    }
    return std::wstring();
}

/// 注入给子进程的 memoc 段（shim → 激活版本 → ~/.local/bin → ~/.skillhub）。
std::wstring injectedPathValue() {
    if (!g_envProvider) return std::wstring();
    std::map<std::string, std::string> env;
    g_envProvider(&env);
    auto it = env.find(kEnvPathPrepend);
    if (it == env.end()) it = env.find("PATH");
    if (it == env.end()) return std::wstring();
    return memoc::util::utf8ToWide(it->second);
}

/// 解析裸命令名：注入 PATH 优先，其次系统 PATH（SearchPathW 走父进程环境）。
std::wstring resolveExeWide(const std::wstring& exe) {
    if (exe.empty()) return exe;
    if (exe.find(L'\\') != std::wstring::npos || exe.find(L'/') != std::wstring::npos) return exe;
    const std::wstring injected = injectedPathValue();
    if (!injected.empty()) {
        const std::wstring hit = findInDirs(splitPathDirs(injected), exe);
        if (!hit.empty()) return hit;
    }
    wchar_t buf[MAX_PATH];
    if (SearchPathW(NULL, exe.c_str(), NULL, MAX_PATH, buf, NULL)) return buf;
    if (SearchPathW(NULL, exe.c_str(), L".exe", MAX_PATH, buf, NULL)) return buf;
    return exe;
}

}  // namespace

std::string ResolveExePath(const std::string& exe) {
    return memoc::util::wideToUtf8(resolveExeWide(memoc::util::utf8ToWide(exe)));
}

// ============ process 独立日志（写独立文件，默认 process.log，可 SetLogFile 改名）============
static std::wstring g_logPath;   // 空 = 用默认路径

static std::wstring DefaultLogPath() {
    return GetExeDir() + L"\\logs\\process.log";
}

void SetLogFile(const wchar_t* path) {
    g_logPath = (path && path[0]) ? path : L"";
}

static void WriteProcLog(const wchar_t* level, const wchar_t* fmt, va_list a) {
    wchar_t buf[1024];
    vswprintf_s(buf, _countof(buf), fmt, a);
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t head[80];
    swprintf(head, L"[%02u:%02u:%02u] [%s] ", st.wHour, st.wMinute, st.wSecond, level);
    std::wstring line = std::wstring(head) + buf;
    std::wstring p = g_logPath.empty() ? DefaultLogPath() : g_logPath;
    if (g_logPath.empty()) {
        std::wstring dir = GetExeDir() + L"\\logs";
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    FILE* f = nullptr;
    _wfopen_s(&f, p.c_str(), L"ab");
    if (!f) return;
    int len = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), -1, NULL, 0, NULL, NULL);
    std::string u8(len > 1 ? len - 1 : 0, 0);
    if (len > 1) WideCharToMultiByte(CP_UTF8, 0, line.c_str(), -1, &u8[0], len, NULL, NULL);
    fwrite(u8.data(), 1, u8.size(), f);
    fwrite("\n", 1, 1, f);
    fclose(f);
}

void LogInfo(const wchar_t* fmt, ...)  { va_list a; va_start(a, fmt);  WriteProcLog(L"INFO",  fmt, a); va_end(a); }
void LogWarn(const wchar_t* fmt, ...)  { va_list a; va_start(a, fmt);  WriteProcLog(L"WARN",  fmt, a); va_end(a); }
void LogError(const wchar_t* fmt, ...) { va_list a; va_start(a, fmt);  WriteProcLog(L"ERROR", fmt, a); va_end(a); }

static HANDLE g_hJob = NULL;
static std::vector<Proc> g_procs;
static bool g_terminated = false;

// 线程安全（SRWLOCK 可静态初始化，worker 子进程不调 Init 也能安全使用）
static SRWLOCK g_lock = SRWLOCK_INIT;
static bool g_monitorStop = false;
static HANDLE g_monitorThread = NULL;
static ExitCallback g_exitCb = NULL;

// 标记退出（须在独占锁内调用）
static void MarkExitedLocked(Proc& p, DWORD code, bool abnormal) {
    if (p.state != PS_Running) return;
    p.state = abnormal ? PS_ExitedAbnormal : PS_Exited;
    p.exitCode = code;
    GetSystemTimeAsFileTime(&p.exitTime);
}

// 后台监视线程的循环体（被 thread_guard 包裹调用）。
static void monitorLoopBody() {
    while (!g_monitorStop) {
        std::vector<Proc> exits;
        AcquireSRWLockExclusive(&g_lock);
        for (auto& p : g_procs) {
            if (p.state != PS_Running || !p.hProcess) continue;
            DWORD code = 0;
            if (GetExitCodeProcess(p.hProcess, &code) && code != STILL_ACTIVE) {
                bool abnormal = (code != 0);
                MarkExitedLocked(p, code, abnormal);
                exits.push_back(p);
            }
        }
        ReleaseSRWLockExclusive(&g_lock);
        for (auto& p : exits) {
            bool abnormal = (p.state == PS_ExitedAbnormal);
            if (abnormal)
                LogError(L"[proc] pid=%u %ls 已退出 code=%u (异常退出)",
                          p.pid, p.exe.c_str(), p.exitCode);
            else
                LogInfo(L"[proc] pid=%u %ls 已退出 code=%u (正常退出)",
                         p.pid, p.exe.c_str(), p.exitCode);
            if (g_exitCb) g_exitCb(p, p.exitCode, abnormal);
        }
        Sleep(500);
    }
}

// 后台监视线程：轮询所有登记子进程，检测退出 → 更新状态 + 日志 + 回调
static DWORD WINAPI MonitorThread(LPVOID) {
    // 🔴 线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
    memoc::util::thread_guard::Context gctx;
    gctx.module = "proc_monitor";
    memoc::util::thread_guard::run(gctx, []() { monitorLoopBody(); },
        [](const std::string& module, const std::string& what) {
            memoc::util::logWarn("子进程监视线程异常已兜住（进程未崩）: module=" +
                                 module + " : " + what);
        });
    return 0;
}

// 模块初始化（幂等）：已建过 Job 就直接返回，不重建、不重复起监视线程。
bool Init(const wchar_t* jobName) {
    if (g_hJob) {
        LogInfo(L"[proc] Init 幂等：Job 已存在，直接返回");
        return true;
    }
    g_hJob = CreateJobObjectW(NULL, jobName);
    if (!g_hJob) { LogError(L"[proc] CreateJobObjectW 失败 err=%u", GetLastError()); return false; }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
    ZeroMemory(&li, sizeof(li));
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(g_hJob, JobObjectExtendedLimitInformation, &li, sizeof(li))) {
        LogWarn(L"[proc] SetInformationJobObject 失败 err=%u", GetLastError());
    }
    g_terminated = false;
    g_procs.clear();

    g_monitorStop = false;
    if (!g_monitorThread)
        g_monitorThread = CreateThread(NULL, 0, MonitorThread, NULL, 0, NULL);

    LogInfo(L"[proc] Job 已创建: %ls；监视线程 %s", jobName, g_monitorThread ? L"已启动" : L"启动失败");
    return true;
}

// 运行任意子程序
// 子进程管道：inW = 父写子读，outR = 父读子写。withPipes=false 时四个句柄全为 NULL。
// splitStderr=true 时额外建 errR/errW 一对（stderr 单独走），否则 stderr 并入 stdout。
struct PipeSet {
    HANDLE inR = NULL, inW = NULL, outR = NULL, outW = NULL;
    HANDLE errR = NULL, errW = NULL;

    bool open(bool splitStderr) {
        SECURITY_ATTRIBUTES sa;
        sa.nLength = sizeof(sa); sa.bInheritHandle = TRUE; sa.lpSecurityDescriptor = NULL;
        if (!CreatePipe(&inR, &inW, &sa, 0) || !CreatePipe(&outR, &outW, &sa, 0)) {
            LogError(L"[proc] CreatePipe 失败 err=%u", GetLastError());
            closeAll();
            return false;
        }
        if (splitStderr && !CreatePipe(&errR, &errW, &sa, 0)) {
            LogError(L"[proc] CreatePipe(stderr) 失败 err=%u", GetLastError());
            closeAll();
            return false;
        }
        SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
        if (errR) SetHandleInformation(errR, HANDLE_FLAG_INHERIT, 0);
        return true;
    }
    // 关闭父进程侧的子端：子进程已持有自己的副本，这两端留着只会漏句柄。
    void closeChildEnds() {
        if (inR) { CloseHandle(inR); inR = NULL; }
        if (outW) { CloseHandle(outW); outW = NULL; }
        if (errW) { CloseHandle(errW); errW = NULL; }
    }
    void closeAll() {
        if (inR) { CloseHandle(inR); inR = NULL; }
        if (inW) { CloseHandle(inW); inW = NULL; }
        if (outR) { CloseHandle(outR); outR = NULL; }
        if (outW) { CloseHandle(outW); outW = NULL; }
        if (errR) { CloseHandle(errR); errR = NULL; }
        if (errW) { CloseHandle(errW); errW = NULL; }
    }
};

static void fillStartupInfo(STARTUPINFOW& si, bool withPipes, bool splitStderr, const PipeSet& ps) {
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    if (!withPipes) return;
    si.dwFlags    = STARTF_USESTDHANDLES;
    si.hStdInput  = ps.inR;
    si.hStdOutput = ps.outW;
    si.hStdError  = splitStderr ? ps.errW : ps.outW;
}

// 把 CreateProcessW 的产物与父进程侧管道交给 Proc，并记下启动时间。
static void adoptProcess(Proc& p, const PROCESS_INFORMATION& pi,
                         const std::wstring& exe, const PipeSet& ps,
                         const StartOptions& opt) {
    p.pid      = pi.dwProcessId;
    p.hProcess = pi.hProcess;
    p.hThread  = pi.hThread;
    p.hStdinW  = ps.inW;
    p.hStdoutR = ps.outR;
    p.hStderrR = ps.errR;
    p.inJob    = false;
    p.exe      = exe;
    p.tag      = opt.tag;
    p.cwd      = opt.cwd;
    FILETIME c, e, k, u;
    if (GetProcessTimes(pi.hProcess, &c, &e, &k, &u)) p.startTime = c;
}

// 挂进 Job（关闭 Job 即连同孙进程一起杀）并登记到全局表。
static void registerProcess(Proc& p, bool joinJob) {
    if (joinJob && g_hJob) {
        if (AssignProcessToJobObject(g_hJob, p.hProcess)) p.inJob = true;
        else LogWarn(L"[proc] AssignProcessToJobObject 失败 pid=%u err=%u", p.pid, GetLastError());
    }
    AcquireSRWLockExclusive(&g_lock);
    g_procs.push_back(p);
    ReleaseSRWLockExclusive(&g_lock);
}

// StartU8 用 UTF-8 字符串启动子进程（跨平台统一入口），内部转宽字符走 Start。
Proc StartU8(const std::string& exe, const std::string& args, const StartOptions& opt) {
    return Start(memoc::util::utf8ToWide(exe), memoc::util::utf8ToWide(args), opt);
}

// 运行任意子程序：opt 决定是否入 Job、是否建管道、tag、cwd。
Proc Start(const std::wstring& exe, const std::wstring& args, const StartOptions& opt) {
    Proc p;
    PipeSet ps;
    if (opt.with_pipes && !ps.open(opt.split_stderr)) return p;

    const std::wstring runExe = resolveExeWide(exe);
    std::wstring cmd = L"\"" + runExe + L"\" " + args;
    std::vector<wchar_t> cbuf(cmd.begin(), cmd.end()); cbuf.push_back(L'\0');

    STARTUPINFOW si;
    fillStartupInfo(si, opt.with_pipes, opt.split_stderr, ps);
    PROCESS_INFORMATION pi; ZeroMemory(&pi, sizeof(pi));

    const DWORD flags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT;
    std::wstring wcwd = opt.cwd.empty() ? std::wstring() : memoc::util::utf8ToWide(opt.cwd);
    const std::wstring envBlock = buildEnvBlock();
    if (!CreateProcessW(runExe.c_str(), &cbuf[0], NULL, NULL, TRUE,
                        flags, envBlock.empty() ? NULL : const_cast<wchar_t*>(envBlock.c_str()),
                        wcwd.empty() ? NULL : wcwd.c_str(),
                        &si, &pi)) {
        LogError(L"[proc] CreateProcessW 失败 (%ls) err=%u", runExe.c_str(), GetLastError());
        ps.closeAll();
        return p;
    }
    ps.closeChildEnds();

    adoptProcess(p, pi, runExe, ps, opt);
    registerProcess(p, opt.join_job);

    // ⚠ tag/cwd 是**窄** UTF-8 字符串，而下面的格式是宽字符、%ls 期望 wchar_t*。
    //   直接传 char* 会被当成宽字符读 → 日志里出现乱码（实测 "memoc.worker" 变成
    //   "敭潭⹣潷歲牥"：窄字节被两两拼成 UTF-16 码位）。必须先转宽再传。
    const std::wstring wtag = memoc::util::utf8ToWide(p.tag);
    const std::wstring wdir = memoc::util::utf8ToWide(p.cwd);
    LogInfo(L"[proc] 已启动 %ls pid=%u inJob=%d pipes=%d tag=%ls cwd=%ls",
            runExe.c_str(), p.pid, p.inJob, opt.with_pipes ? 1 : 0,
            wtag.c_str(), wdir.c_str());
    return p;
}

// 中止
bool Terminate(Proc& p) {
    if (!p.hProcess) return false;
    BOOL ok = TerminateProcess(p.hProcess, 0);
    DWORD code = 0; GetExitCodeProcess(p.hProcess, &code);
    AcquireSRWLockExclusive(&g_lock);
    MarkExitedLocked(p, code, false);
    for (auto& r : g_procs) {
        if (r.pid == p.pid) { MarkExitedLocked(r, code, false); break; }
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (ok)
        LogInfo(L"[proc] TerminateProcess pid=%u ok=1（主动终止）", p.pid);
    else
        LogWarn(L"[proc] TerminateProcess pid=%u 失败 err=%u", p.pid, GetLastError());
    if (g_exitCb) g_exitCb(p, code, false);
    return !!ok;
}

bool TerminateAll() {
    if (!g_hJob) return false;
    BOOL ok = TerminateJobObject(g_hJob, 0);
    AcquireSRWLockExclusive(&g_lock);
    for (auto& p : g_procs) MarkExitedLocked(p, 0, false);
    ReleaseSRWLockExclusive(&g_lock);
    g_terminated = true;
    if (ok)
        LogInfo(L"[proc] TerminateJobObject ok=1（统一终止整棵树）");
    else
        LogError(L"[proc] TerminateJobObject 失败 err=%u", GetLastError());
    return !!ok;
}

// 收集 root 及其全部子孙 pid（自上而下：root 在前，后代在后）。
static std::vector<DWORD> collectTree(DWORD root) {
    std::vector<DWORD> tree;
    tree.push_back(root);
    std::unordered_map<DWORD, DWORD> parentOf;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return tree;
    PROCESSENTRY32W e; e.dwSize = sizeof(e);
    if (Process32FirstW(snap, &e)) {
        do { parentOf[e.th32ProcessID] = e.th32ParentProcessID; }
        while (Process32NextW(snap, &e));
    }
    CloseHandle(snap);
    // 广度扩展：tree 末尾的元素的后代继续追加（快照已持有全量父子关系）
    for (size_t i = 0; i < tree.size(); ++i) {
        const DWORD cur = tree[i];
        for (const auto& kv : parentOf) {
            if (kv.second == cur) tree.push_back(kv.first);
        }
    }
    return tree;
}

// TerminateTree 终止 pid 及其所有子孙（先子孙后本体，避免父死子被 reparent 后漏掉）。
bool TerminateTree(long pid) {
    if (pid <= 0) return false;
    const std::vector<DWORD> tree = collectTree((DWORD)pid);
    bool ok = false;
    for (size_t i = tree.size(); i > 0; --i) {
        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, tree[i - 1]);
        if (!h) continue;
        if (TerminateProcess(h, 0)) ok = true;
        CloseHandle(h);
    }
    // 立刻把登记表里的状态改成「已退出」：不等监视线程轮询，否则被杀掉的进程
    // 还会以「运行中」出现在列表里，模型会对着一个死 pid 继续操作。
    AcquireSRWLockExclusive(&g_lock);
    for (auto& r : g_procs) {
        if ((long)r.pid == pid) { MarkExitedLocked(r, 1, true); break; }
    }
    ReleaseSRWLockExclusive(&g_lock);
    LogInfo(L"[proc] TerminateTree pid=%ld 连同 %u 个子孙进程一并终止 ok=%d",
            pid, (unsigned)(tree.size() - 1), ok ? 1 : 0);
    return ok;
}

// 模块销毁（程序退出前调用）—— 幂等：已停过就直接返回。
    // 1. 停止监视线程
static void ScanNodes(std::vector<DWORD>& out);   // 前向声明（实现见文件末尾）
void Shutdown() {
    if (!g_hJob && !g_monitorThread) {
        LogInfo(L"[proc] Shutdown 幂等：已清理过，直接返回");
        return;
    }
    g_monitorStop = true;
    if (g_monitorThread) {
        WaitForSingleObject(g_monitorThread, 2000);
        CloseHandle(g_monitorThread);
        g_monitorThread = NULL;
    }
    AcquireSRWLockExclusive(&g_lock);
    for (auto& p : g_procs) {
        if (!p.inJob && p.hProcess) TerminateProcess(p.hProcess, 0);
    }
    ReleaseSRWLockExclusive(&g_lock);
    TerminateAll();
    if (g_hJob) { CloseHandle(g_hJob); g_hJob = NULL; }
    std::vector<DWORD> nodes;
    ScanNodes(nodes);
    for (DWORD nid : nodes) {
        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, nid);
        if (h) { TerminateProcess(h, 0); CloseHandle(h); }
    }
    AcquireSRWLockExclusive(&g_lock);
    for (auto& p : g_procs) Close(p);
    g_procs.clear();
    ReleaseSRWLockExclusive(&g_lock);
    LogInfo(L"[proc] Shutdown 完成（监视线程已停，子进程树已清理）");
}

// 获取信息
static bool IsInJobImpl(HANDLE h) {
    if (!h) return false;
    BOOL inJob = FALSE;
    BOOL ok = IsProcessInJob(h, g_hJob, &inJob);
    LogInfo(L"[diag] pid=%u IsProcessInJob ok=%d inJob=%d err=%u", GetProcessId(h), ok, inJob, ok ? 0 : GetLastError());
    return ok && inJob;
}

bool IsInJob(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) { LogWarn(L"[diag] pid=%u OpenProcess 失败 err=%u（进程可能已退出）", pid, GetLastError()); return false; }
    bool r = IsInJobImpl(h);
    CloseHandle(h);
    return r;
}

std::wstring QueryInfo(const Proc& p) {
    if (p.pid == 0) return L"(无效句柄)";
    ProcState st = p.state; DWORD code = p.exitCode; bool inJob = p.inJob;
    std::wstring exe = p.exe;
    AcquireSRWLockShared(&g_lock);
    for (auto& r : g_procs) {
        if (r.pid == p.pid) { st = r.state; code = r.exitCode; inJob = r.inJob; exe = r.exe; break; }
    }
    ReleaseSRWLockShared(&g_lock);

    std::wstring s = FormatW(L"pid=%u %ls", p.pid, exe.c_str());
    const wchar_t* stxt = (st == PS_Running) ? L"运行中"
                        : (st == PS_Exited ? L"已退出(正常)" : L"已退出(异常)");
    s += FormatW(L"  %s  %s", stxt, inJob ? L"[在 Job 内]" : L"[不在 Job 内]");
    if (st != PS_Running) s += FormatW(L" 退出码=%u", code);

    FILETIME c, e, k, u;
    if (GetProcessTimes(p.hProcess, &c, &e, &k, &u)) {
        ULARGE_INTEGER kk, uu;
        kk.LowPart = k.dwLowDateTime; kk.HighPart = k.dwHighDateTime;
        uu.LowPart = u.dwLowDateTime; uu.HighPart = u.dwHighDateTime;
        s += FormatW(L"  CPU=%lldms", (kk.QuadPart + uu.QuadPart) / 10000);
    }
    return s;
}

// 通信（stdin/stdout 管道）
bool WriteTo(Proc& p, const void* data, DWORD len) {
    if (!p.hStdinW) return false;
    DWORD written = 0;
    return WriteFile(p.hStdinW, data, len, &written, NULL) && written == len;
}

bool WriteTo(Proc& p, const std::string& data) {
    return WriteTo(p, data.data(), (DWORD)data.size());
}

bool ReadFrom(Proc& p, std::string& out, bool waitForData, DWORD maxWaitMs) {
    if (!p.hStdoutR) return false;
    out.clear();
    DWORD avail = 0;
    if (!PeekNamedPipe(p.hStdoutR, NULL, 0, NULL, &avail, NULL)) return false;
    if (waitForData && avail == 0) {
        DWORD start = GetTickCount();
        while (avail == 0) {
            if (GetTickCount() - start >= maxWaitMs) return false;
            if (!PeekNamedPipe(p.hStdoutR, NULL, 0, NULL, &avail, NULL)) return false;
            Sleep(10);
        }
    }
    if (avail == 0) return false;
    DWORD want = avail < 4096 ? avail : 4096;
    char buf[4096];
    DWORD n = 0;
    if (!ReadFile(p.hStdoutR, buf, want, &n, NULL) || n == 0) return false;
    out.assign(buf, n);
    return true;
}

// 读 stderr（与 ReadFrom 同款，只是换管道句柄）。
bool ReadStderrFrom(Proc& p, std::string& out, bool waitForData, DWORD maxWaitMs) {
    if (!p.hStderrR) return false;
    out.clear();
    DWORD avail = 0;
    if (!PeekNamedPipe(p.hStderrR, NULL, 0, NULL, &avail, NULL)) return false;
    if (waitForData && avail == 0) {
        DWORD start = GetTickCount();
        while (avail == 0) {
            if (GetTickCount() - start >= maxWaitMs) return false;
            if (!PeekNamedPipe(p.hStderrR, NULL, 0, NULL, &avail, NULL)) return false;
            Sleep(10);
        }
    }
    if (avail == 0) return false;
    DWORD want = avail < 4096 ? avail : 4096;
    char buf[4096];
    DWORD n = 0;
    if (!ReadFile(p.hStderrR, buf, want, &n, NULL) || n == 0) return false;
    out.assign(buf, n);
    return true;
}

// 句柄清理（关闭句柄/管道，不终止进程）
void Close(Proc& p) {
    if (p.hStdinW)  { CloseHandle(p.hStdinW);  p.hStdinW  = NULL; }
    if (p.hStdoutR) { CloseHandle(p.hStdoutR); p.hStdoutR = NULL; }
    if (p.hStderrR) { CloseHandle(p.hStderrR); p.hStderrR = NULL; }
    if (p.hThread)  { CloseHandle(p.hThread);  p.hThread  = NULL; }
    if (p.hProcess) { CloseHandle(p.hProcess); p.hProcess = NULL; }
}

// 管理列表 / 状态 / 回调
const std::vector<Proc>& List() { return g_procs; }

void ClearList() {
    AcquireSRWLockExclusive(&g_lock);
    g_procs.clear();
    ReleaseSRWLockExclusive(&g_lock);
}

std::vector<std::wstring> StatusList() {
    std::vector<std::wstring> rows;
    AcquireSRWLockShared(&g_lock);
    for (auto& p : g_procs) {
        const wchar_t* st = (p.state == PS_Running) ? L"运行中"
                          : (p.state == PS_Exited ? L"已退出(正常)" : L"已退出(异常)");
        rows.push_back(FormatW(L"pid=%u %ls  %s  %s 退出码=%u",
                       p.pid, p.exe.c_str(), st,
                       p.inJob ? L"[在 Job 内]" : L"[不在 Job 内]", p.exitCode));
    }
    ReleaseSRWLockShared(&g_lock);
    return rows;
}

void SetExitCallback(ExitCallback cb) { g_exitCb = cb; }

// ---- 运行中子程序查询（按 tag 分组）----
// 已退出记录保留最近 kKeepExited 条（供查退出码），更早的关句柄并移除，避免句柄泄漏。
static const size_t kKeepExited = 50;

// 清理已退出的历史记录（须在独占锁内调用）：保留最近 keep 条，其余关句柄移除。
static void pruneExitedLocked(size_t keep) {
    size_t kept = 0;
    for (size_t i = g_procs.size(); i > 0; --i) {
        Proc& p = g_procs[i - 1];
        if (p.state == PS_Running) continue;
        if (kept < keep) { kept++; continue; }
        Close(p);
        g_procs.erase(g_procs.begin() + (i - 1));
    }
}

// WaitExit 等待 p 退出（timeout_ms=0xFFFFFFFF 无限等）。true=已退出，false=超时仍在跑。
bool WaitExit(Proc& p, unsigned long timeout_ms, unsigned long* exit_code) {
    if (!p.hProcess) return false;
    DWORD code = 0;
    DWORD wr = WaitForSingleObject(p.hProcess, timeout_ms);
    if (wr != WAIT_OBJECT_0) return false;
    GetExitCodeProcess(p.hProcess, &code);
    if (exit_code) *exit_code = (unsigned long)code;
    AcquireSRWLockExclusive(&g_lock);
    MarkExitedLocked(p, code, false);
    for (auto& r : g_procs) {
        if (r.pid == p.pid) { MarkExitedLocked(r, code, false); break; }
    }
    ReleaseSRWLockExclusive(&g_lock);
    return true;
}

// ListRunningByTag 列出 tag 匹配且仍在运行的子进程。
std::vector<Proc> ListRunningByTag(const std::string& tag) {
    std::vector<Proc> out;
    AcquireSRWLockExclusive(&g_lock);
    pruneExitedLocked(kKeepExited);
    for (auto& p : g_procs) {
        if (p.state != PS_Running) continue;
        if (p.tag != tag) continue;
        out.push_back(p);
    }
    ReleaseSRWLockExclusive(&g_lock);
    return out;
}

// StartTimeText 启动时间 → 本地时间文本。
std::string StartTimeText(const Proc& p) {
    if (p.startTime.dwHighDateTime == 0 && p.startTime.dwLowDateTime == 0) return "";
    FILETIME ft = p.startTime;
    SYSTEMTIME st;
    if (!FileTimeToLocalFileTime(&ft, &ft)) return "";
    if (!FileTimeToSystemTime(&ft, &st)) return "";
    char buf[32];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return std::string(buf);
}

// FindByPid 按 pid 查子进程（含已退出的记录）。
bool FindByPid(long pid, Proc* out) {
    if (!out) return false;
    bool found = false;
    AcquireSRWLockShared(&g_lock);
    for (auto& p : g_procs) {
        if ((long)p.pid == pid) { *out = p; found = true; break; }
    }
    ReleaseSRWLockShared(&g_lock);
    return found;
}

static void ScanNodes(std::vector<DWORD>& out) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W e; e.dwSize = sizeof(e);
    if (Process32FirstW(snap, &e)) {
        do {
            if (wcscmp(e.szExeFile, L"node.exe") != 0) continue;
            for (size_t i = 0; i < g_procs.size(); i++) {
                if (e.th32ParentProcessID == g_procs[i].pid) { out.push_back(e.th32ProcessID); break; }
            }
        } while (Process32NextW(snap, &e));
    }
    CloseHandle(snap);
}

std::vector<std::wstring> GetRows() {
    std::vector<std::wstring> rows;
    rows.push_back(FormatW(L"主进程 pid=%u  AUMID=com.procgroup.demo", GetCurrentProcessId()));
    if (g_terminated) rows.push_back(L"【已统一终止整棵子进程树 —— 窗口仍保持运行】");
    for (size_t i = 0; i < g_procs.size(); i++) {
        rows.push_back(FormatW(L"子进程 pid=%u  %s",
                       g_procs[i].pid,
                       IsInJob(g_procs[i].pid) ? L"[在 Job 内]" : L"[不在 Job 内]"));
    }
    std::vector<DWORD> nodes;
    ScanNodes(nodes);
    for (size_t i = 0; i < nodes.size(); i++) {
        rows.push_back(FormatW(L"node 孙进程 pid=%u  %s",
                       nodes[i],
                       IsInJob(nodes[i]) ? L"[在 Job 内]" : L"[不在 Job 内]"));
    }
    return rows;
}

// ListChildPids 列出本进程的全部**直接**子进程 pid（Toolhelp 快照）。
std::vector<unsigned int> ListChildPids() {
    std::vector<unsigned int> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    const DWORD self = GetCurrentProcessId();
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ParentProcessID == self)
                out.push_back(static_cast<unsigned int>(pe.th32ProcessID));
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return out;
}

} // namespace proc (Windows)

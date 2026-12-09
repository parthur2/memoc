// webview_diag.cpp —— 渲染进程可观测实现：console 落盘 + 崩溃回调 + 内存水位看门狗。
// 关键事实：渲染进程被系统 OOM 打死时，只有 CEF 原生回调能给出准确时刻与原因。
#include "webview_diag.h"

#include "../midware/_util/midware.h"
#include "../midware/_util/toast_log_sink.h"
#include "../utils/procgroup_util.h"
#include "../utils/process.h"

#include "include/cef_task.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#endif

namespace webviewwin {

namespace {

// 当前时刻（epoch 毫秒）—— 看门狗节流与进程存活时长都用它。
long long NowMs() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

// 日志级别 → 短名（落盘用，便于 grep）。
const char* SeverityName(int level) {
    switch (level) {
        case LOGSEVERITY_DEFAULT: return "DEFAULT";
        case LOGSEVERITY_VERBOSE: return "VERBOSE";
        case LOGSEVERITY_INFO: return "INFO";
        case LOGSEVERITY_WARNING: return "WARNING";
        case LOGSEVERITY_ERROR: return "ERROR";
        case LOGSEVERITY_FATAL: return "FATAL";
        default: return "?";
    }
}

// 终止状态 → 短名（渲染进程为什么死的）。
const char* TerminationName(int status) {
    switch (status) {
        case TS_ABNORMAL_TERMINATION: return "TS_ABNORMAL_TERMINATION";
        case TS_PROCESS_WAS_KILLED: return "TS_PROCESS_WAS_KILLED";
        case TS_PROCESS_CRASHED: return "TS_PROCESS_CRASHED";
        case TS_PROCESS_OOM: return "TS_PROCESS_OOM";
        case TS_LAUNCH_FAILED: return "TS_LAUNCH_FAILED";
        case TS_INTEGRITY_FAILURE: return "TS_INTEGRITY_FAILURE";
        default: return "TS_UNKNOWN";
    }
}

// 进程 id（可移植：Windows 上就是 DWORD 的宽度）。
using ProcId = unsigned int;

#ifdef _WIN32

// PROCESS_MEMORY_COUNTERS 的稳定子集（本项目不链 psapi ⇒ 自行声明 + 动态取 K32 版入口）。
struct MemCounters {
    DWORD cb;
    DWORD pageFaultCount;
    SIZE_T peakWorkingSetSize;
    SIZE_T workingSetSize;
    SIZE_T quotaPeakPagedPoolUsage;
    SIZE_T quotaPagedPoolUsage;
    SIZE_T quotaPeakNonPagedPoolUsage;
    SIZE_T quotaNonPagedPoolUsage;
    SIZE_T pagefileUsage;
    SIZE_T peakPagefileUsage;
};

using GetMemInfoFn = BOOL(WINAPI*)(HANDLE, MemCounters*, DWORD);
using NtQueryInfoFn = LONG(WINAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

// ProcessCommandLineInformation 的信息类编号（取进程命令行）。
constexpr ULONG kProcCmdLineInfo = 60;

// 命令行查询用的缓冲大小（命令行最长 32KB 字符 ⇒ 64KB 足够）。
constexpr std::size_t kCmdBufBytes = 64u * 1024u;

// 取 kernel32 的 K32GetProcessMemoryInfo（免链 psapi.lib）。
GetMemInfoFn MemInfoFn() {
    static GetMemInfoFn fn = nullptr;
    static bool inited = false;
    if (!inited) {
        inited = true;
        HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
        if (k32) fn = reinterpret_cast<GetMemInfoFn>(GetProcAddress(k32, "K32GetProcessMemoryInfo"));
    }
    return fn;
}

// 取 ntdll 的 NtQueryInformationProcess（动态取，免链 ntdll.lib）。
NtQueryInfoFn QueryInfoFn() {
    static NtQueryInfoFn fn = nullptr;
    static bool inited = false;
    if (!inited) {
        inited = true;
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        if (nt) fn = reinterpret_cast<NtQueryInfoFn>(GetProcAddress(nt, "NtQueryInformationProcess"));
    }
    return fn;
}

// 读进程工作集字节；取不到返回 0。
std::size_t WorkingSetBytes(ProcId pid) {
    GetMemInfoFn fn = MemInfoFn();
    if (!fn) return 0;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!h) return 0;
    MemCounters mc;
    mc.cb = sizeof(mc);
    const BOOL ok = fn(h, &mc, sizeof(mc));
    CloseHandle(h);
    return ok ? static_cast<std::size_t>(mc.workingSetSize) : 0;
}

// 缓冲里找 UTF-16 子串。
//   为什么扫自己的缓冲：内核把命令行**直接写进**我们给的缓冲区，而结构体里那个
//   CommandLine 指针是不可解引用的（用户态解它 ⇒ 访问违例）⇒ 只能扫缓冲，不能碰指针。
bool BufferHasUtf16(const unsigned char* buf, std::size_t len, const wchar_t* needle) {
    const std::size_t n = wcslen(needle);
    if (n == 0 || len < n * sizeof(wchar_t)) return false;
    for (std::size_t i = 0; i + n * sizeof(wchar_t) <= len; ++i) {
        bool hit = true;
        for (std::size_t j = 0; j < n; ++j) {
            wchar_t c = 0;
            memcpy(&c, buf + i + j * sizeof(wchar_t), sizeof(wchar_t));
            if (c != needle[j]) { hit = false; break; }
        }
        if (hit) return true;
    }
    return false;
}

// 宽字符串 → UTF-8 窄串（落盘用）。
std::string Narrow(const std::wstring& s) {
    if (s.empty()) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                                       nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], n,
                        nullptr, nullptr);
    return out;
}

// 取缓冲里最长的一段可打印 UTF-16 文本（就是命令行），最多 maxChars 个字符。
std::string Utf16Text(const unsigned char* buf, std::size_t len, std::size_t maxChars) {
    std::wstring best;
    std::wstring run;
    for (std::size_t i = 16; i + sizeof(wchar_t) <= len; i += sizeof(wchar_t)) {
        wchar_t c = 0;
        memcpy(&c, buf + i, sizeof(wchar_t));
        if (c == 0 || c < 32) {
            if (run.size() > best.size()) best = run;
            run.clear();
            continue;
        }
        run.push_back(c);
        if (run.size() > maxChars) break;
    }
    if (run.size() > best.size()) best = run;
    return Narrow(best.substr(0, maxChars));
}

// 读进程命令行到缓冲区；失败返回 false。
bool ReadCommandLine(ProcId pid, std::vector<unsigned char>* out) {
    NtQueryInfoFn q = QueryInfoFn();
    if (!q) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!h) return false;
    out->assign(kCmdBufBytes, 0);
    const LONG st = q(h, kProcCmdLineInfo, out->data(), static_cast<ULONG>(out->size()), nullptr);
    CloseHandle(h);
    return st == 0;
}

// 子进程 pid 枚举的唯一入口是 proc::ListChildPids()（见 utils/process.h）：
// 宿主把它交给 computeruse sidecar 做自身防护闸，两边共用一份实现。

#else  // 非 Windows：进程视角的看门狗不可用（只保留空实现）。

std::size_t WorkingSetBytes(ProcId) { return 0; }
bool BufferHasUtf16(const unsigned char*, std::size_t, const wchar_t*) { return false; }
std::string Utf16Text(const unsigned char*, std::size_t, std::size_t) { return std::string(); }
bool ReadCommandLine(ProcId, std::vector<unsigned char>*) { return false; }

#endif

// 读环境变量（Windows 走 Win32：MSVC 把 getenv 标成不推荐，编译会刷 C4996）。
const char* EnvValue(const char* key) {
#ifdef _WIN32
    static char buf[64];
    const DWORD n = GetEnvironmentVariableA(key, buf, (DWORD)sizeof(buf));
    return (n > 0 && n < sizeof(buf)) ? buf : nullptr;
#else
    return getenv(key);
#endif
}

}  // namespace

// 崩溃 dump 目录：%LOCALAPPDATA%\[AppName]\User Data\Crashpad\reports。
//   AppName 取自 exe 同目录的 crash_reporter.cfg（缺省 "CEF"）—— 与 CEF 的口径一致。
std::string CrashpadReportsDir() {
#ifdef _WIN32
    wchar_t local[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (!n || n >= MAX_PATH) return std::string();
    std::wstring app = L"CEF";
    FILE* f = nullptr;
    const std::wstring cfg = GetExeDir() + L"\\crash_reporter.cfg";
    if (_wfopen_s(&f, cfg.c_str(), L"r") == 0 && f) {
        wchar_t line[512];
        while (fgetws(line, _countof(line), f)) {
            wchar_t* p = line;
            while (*p == L' ' || *p == L'\t') ++p;
            if (_wcsnicmp(p, L"AppName=", 8) != 0) continue;
            wchar_t* v = p + 8;
            wchar_t* e = v;
            while (*e && *e != L'\r' && *e != L'\n') ++e;
            if (e > v) { *e = 0; app = v; }
        }
        fclose(f);
    }
    // 配置写坏了 ⇒ 不猜路径（宁可空着也不要指到别处）
    if (app.find(L'\\') != std::wstring::npos || app.find(L'/') != std::wstring::npos)
        return std::string();
    wchar_t full[MAX_PATH];
    _snwprintf_s(full, _countof(full), _TRUNCATE, L"%s\\%s\\User Data\\Crashpad\\reports",
                 local, app.c_str());
    return Narrow(full);
#else
    return std::string();
#endif
}

bool DiagDisplayHandler::OnConsoleMessage(CefRefPtr<CefBrowser>, cef_log_severity_t level,
                                          const CefString& message, const CefString& source,
                                          int line) {
    if (level == LOGSEVERITY_VERBOSE) return false;
    midware::Log("[console] lvl=%s %s (%s:%d)", SeverityName(static_cast<int>(level)),
                 message.ToString().c_str(), source.ToString().c_str(), line);
    return false;
}

bool RenderProcessHandler::OnRenderProcessUnresponsive(
    CefRefPtr<CefBrowser> browser, CefRefPtr<CefUnresponsiveProcessCallback> callback) {
    midware::Log("[rsp] renderer UNRESPONSIVE browser=%d（15 秒无输入处理，继续等）",
                 browser ? static_cast<int>(browser->GetIdentifier()) : -1);
    return false;
}

void RenderProcessHandler::OnRenderProcessResponsive(CefRefPtr<CefBrowser> browser) {
    midware::Log("[rsp] renderer RESPONSIVE browser=%d",
                 browser ? static_cast<int>(browser->GetIdentifier()) : -1);
}

// 崩溃后自动重载页面：CEF 154（Alloy 风格）不会自动重建渲染进程 ⇒ 页面直接死掉。
//   🔴 延迟一点再重载：崩溃瞬间 CEF 还在清理渲染进程，立刻 Reload 可能无效。
//   ⚠ CEF 154 的 Reload 挂在 CefBrowser 上（不是 CefBrowserHost）；用 IgnoreCache
//     版本，避免「崩溃是坏缓存引起的 ⇒ 重载又加载同一份坏缓存 ⇒ 二次崩溃」。
class ReloadTask : public CefTask {
public:
    explicit ReloadTask(CefRefPtr<CefBrowser> browser) : browser_(browser) {}
    void Execute() override {
        if (browser_ && browser_->IsValid()) browser_->ReloadIgnoreCache();
    }
    IMPLEMENT_REFCOUNTING(ReloadTask);

private:
    CefRefPtr<CefBrowser> browser_;
};

// 熔断判定：窗口（kAutoReloadWindowMs）内崩溃次数达到 kAutoReloadMaxCrashes ⇒ 不再自动重载。
bool RenderProcessHandler::allowAutoReload(long long now) {
    if (now - last_crash_ms_ > kAutoReloadWindowMs) {
        last_crash_ms_ = now;
        crash_count_ = 1;
        return true;
    }
    last_crash_ms_ = now;
    crash_count_ += 1;
    return crash_count_ < kAutoReloadMaxCrashes;
}

void RenderProcessHandler::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                                      TerminationStatus status, int error_code,
                                                      const CefString& error_string) {
    const int bid = browser ? static_cast<int>(browser->GetIdentifier()) : -1;
    midware::Log("[rsp] renderer TERMINATED browser=%d status=%s error_code=%d error=%s",
                 bid, TerminationName(static_cast<int>(status)), error_code,
                 error_string.ToString().c_str());
    // 只管主窗（DevTools 崩了不重载主页面）
    if (!browser || bid != main_browser_id_) return;
    const long long now = NowMs();
    // 🔴 崩溃/恢复一律落 registry.db.toast_log：前端提示已取消显示，这里是唯一的告知途径。
    const std::string reason = error_string.ToString();
    const std::string extra = "{\"browser\":" + std::to_string(bid) +
                              ",\"status\":" + std::to_string(static_cast<int>(status)) +
                              ",\"error_code\":" + std::to_string(error_code) + "}";
    midware::logNotice("render", "render_crash", "error",
                       "渲染进程已崩溃（" + std::string(TerminationName(static_cast<int>(status))) +
                           (reason.empty() ? "" : ("：" + reason)) + "）",
                       extra);
    if (!allowAutoReload(now)) {
        midware::Log("[rsp] 自动恢复已熔断（%lld 秒内崩溃 %d 次）⇒ 不再自动重载，请手动按 F5",
                     kAutoReloadWindowMs / 1000, crash_count_);
        midware::logNotice("render", "render_recover", "error",
                           "页面反复崩溃，已停止自动恢复，请按 F5 重试", extra);
        if (onBlocked_) onBlocked_("页面反复崩溃，已停止自动恢复，请按 F5 重试");
        return;
    }
    midware::Log("[rsp] 崩溃自动恢复：%lldms 后重载主窗（窗口内第 %d 次崩溃）",
                 kAutoReloadDelayMs, crash_count_);
    midware::logNotice("render", "render_recover", "warn",
                       "渲染进程崩溃，正在自动恢复页面（" + std::to_string(kAutoReloadDelayMs) +
                           "ms 后重载，窗口内第 " + std::to_string(crash_count_) + " 次）",
                       extra);
    CefPostDelayedTask(TID_UI, new ReloadTask(browser), kAutoReloadDelayMs);
}

RendererWatchdog& RendererWatchdog::instance() {
    static RendererWatchdog inst;
    return inst;
}

// 认一个子进程是不是渲染进程（命令行只查一次；命中与否都缓存进 kinds_）。
bool RendererWatchdog::classify(unsigned int pid, bool logCmd) {
    auto known = kinds_.find(pid);
    if (known != kinds_.end()) return known->second;
    std::vector<unsigned char> buf;
    const bool read = ReadCommandLine(pid, &buf);
    const bool isRenderer = read && BufferHasUtf16(buf.data(), buf.size(), L"--type=renderer");
    if (logCmd)
        midware::Log("[rsp] child pid=%u cmd=%s", pid,
                     read ? Utf16Text(buf.data(), buf.size(), 120).c_str() : "<read-failed>");
    kinds_[pid] = isRenderer;
    return isRenderer;
}

// 巡一个渲染进程：记水位（首见 / 逼近上限 / 常态），返回它当前的状态。
RendererWatchdog::Proc RendererWatchdog::observe(unsigned int pid, long long now) {
    Proc p;
    p.rssBytes = WorkingSetBytes(pid);
    p.bornMs = now;
    p.lastRssLogMs = now;
    auto old = seen_.find(pid);
    const bool isNew = (old == seen_.end());
    if (!isNew) {
        p.bornMs = old->second.bornMs;
        p.warned = old->second.warned;
        p.lastRssLogMs = old->second.lastRssLogMs;
    }
    const unsigned long long rssMb =
        static_cast<unsigned long long>(p.rssBytes / (1024u * 1024u));
    const long long pid64 = static_cast<long long>(pid);
    if (isNew) {
        midware::Log("[rsp] renderer pid=%lld rss=%lluMB（首见）", pid64, rssMb);
    } else if (!p.warned && p.rssBytes >= kRendererRssWarnMb * 1024u * 1024u) {
        p.warned = true;
        midware::Log("[rsp] renderer pid=%lld rss=%lluMB WARN（逼近上限，易被 V8 打死）",
                     pid64, rssMb);
    } else if (now - p.lastRssLogMs >= 30000) {
        // 🔴 记完这一笔要**重新起算** 30 秒：lastRssLogMs 是从上一轮继承来的，
        //    不重新起算的话，30 秒后条件恒成立 ⇒ 变成每 2 秒刷一条（日志膨胀）。
        p.lastRssLogMs = now;
        midware::Log("[rsp] renderer pid=%lld rss=%lluMB", pid64, rssMb);
    }
    return p;
}

// 报这一轮没出现的渲染进程（上一轮还在、这一轮不见了 ⇒ 它死了）。
void RendererWatchdog::reportGone(long long now, const std::map<long long, Proc>& alive) {
    for (const auto& kv : seen_) {
        if (alive.count(kv.first)) continue;
        midware::Log("[rsp] renderer pid=%lld GONE（渲染进程已死）lastRss=%lluMB alive=%llds",
                     kv.first, static_cast<unsigned long long>(kv.second.rssBytes / (1024u * 1024u)),
                     (now - kv.second.bornMs) / 1000);
    }
}

// 降级线取值（MB）：默认 kRendererRssDegradeMb，可用环境变量 MEMOC_RSS_DEGRADE_MB 覆盖。
//   🔴 为什么留这个口子：真机闸门要能**强制触发**降级路径（否则只能等真 OOM）。
std::size_t DegradeMb() {
    static const std::size_t v = [] {
        const char* s = EnvValue("MEMOC_RSS_DEGRADE_MB");
        const long n = s ? strtol(s, nullptr, 10) : 0;
        return n > 0 ? static_cast<std::size_t>(n) : kRendererRssDegradeMb;
    }();
    return v;
}

// 高水位判定：越过降级线 ⇒ 通知页面主动降级（收起展开内容 ⇒ 别把渲染进程撑爆）。
//   🔴 为什么要带迟滞：渲染进程水位在阈值附近来回抖 ⇒ 不带迟滞会反复推事件、
//      前端反复收起/展开 ⇒ 抖动比不降级还难受。回落要低于「降级线 × 0.8」才解除。
void RendererWatchdog::checkDegrade(const std::map<long long, Proc>& alive) {
    std::size_t peak = 0;
    for (const auto& kv : alive) peak = std::max(peak, kv.second.rssBytes);
    peakRssMb_ = peak / (1024u * 1024u);
    const std::size_t degradeMb = DegradeMb();
    const std::size_t highBytes = degradeMb * 1024u * 1024u;
    const std::size_t lowBytes = highBytes - highBytes / 5;
    if (!degraded_ && peak >= highBytes) {
        degraded_ = true;
        midware::Log("[rsp] renderer rss=%lluMB ≥ 降级线 %lluMB ⇒ 通知页面降级",
                     (unsigned long long)peakRssMb_, (unsigned long long)degradeMb);
        if (onDegrade_) onDegrade_(true, peakRssMb_);
    } else if (degraded_ && peak < lowBytes) {
        degraded_ = false;
        midware::Log("[rsp] renderer rss=%lluMB 已回落 ⇒ 通知页面解除降级",
                     (unsigned long long)peakRssMb_);
        if (onDegrade_) onDegrade_(false, peakRssMb_);
    }
}

// 把当前水位状态再推一次（页面刚加载完时用 ⇒ 页面早期错过的事件能补回来）。
void RendererWatchdog::pushDegradeState() {
    if (onDegrade_) onDegrade_(degraded_, peakRssMb_);
}

void RendererWatchdog::tick() {
    const long long now = NowMs();
    if (now - lastTickMs_ < 2000) return;
    lastTickMs_ = now;
    std::map<long long, Proc> alive;
    std::set<long long> live;
    const std::vector<ProcId> kids = proc::ListChildPids();
    const bool first = !firstTick_;
    if (first) {
        firstTick_ = true;
        midware::Log("[rsp] watchdog up, children=%d", static_cast<int>(kids.size()));
    }
    for (const ProcId pid : kids) {
        live.insert(static_cast<long long>(pid));
        if (!classify(pid, first)) continue;
        alive[static_cast<long long>(pid)] = observe(pid, now);
    }
    reportGone(now, alive);
    checkDegrade(alive);
    seen_.swap(alive);
    for (auto it = kinds_.begin(); it != kinds_.end();) {
        if (live.count(it->first)) ++it;
        else it = kinds_.erase(it);
    }
}

}  // namespace webviewwin

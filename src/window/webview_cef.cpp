// window/webview_cef.cpp —— CEF 进程生命周期：CefApp 子类、CefInit / CefShutdown / CefDoWork。
// 命令行开关在 OnBeforeCommandLineProcessing 统一注入（主进程与各子进程共用同一实现）。
#include "webview_window_internal.h"
#include "webview_diag.h"

#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_command_line.h"

#include "../midware/config/agent_config.h"
#include "../midware/_util/midware.h"
#include "../utils/procgroup_util.h"  // GetExeDir

#include <cstdlib>
#include <string>

#if defined(__APPLE__)
#include <Cocoa/Cocoa.h>
#elif !defined(_WIN32)
#include <gtk/gtk.h>
#endif

namespace webviewwin {
namespace {

CefRefPtr<midware::RenderApp> g_app;

// 🔴 读配置前必须 ensureLoaded()：CefInit 是启动路径上第一个读配置的地方（memc.cpp 直接调），
// 此时配置尚未装载，直接读字段恒得默认值 ⇒ 分支永不生效。
class WebviewApp : public midware::RenderApp {
public:
    void OnBeforeCommandLineProcessing(const CefString& process_type,
                                       CefRefPtr<CefCommandLine> command_line) override {
        midware::RenderApp::OnBeforeCommandLineProcessing(process_type, command_line);
        if (!command_line) return;
        midware::AgentConfig& cfg = midware::AgentConfig::instance();
        cfg.ensureLoaded();
        // renderer 从 file:// 连本机 ws://127.0.0.1 会被同源策略挡 ⇒ 放行。
        if (cfg.webview_ws_events) command_line->AppendSwitch("disable-web-security");
        command_line->AppendSwitch("allow-file-access-from-files");
        command_line->AppendSwitch("do-not-de-elevate");
#if !defined(_WIN32) && !defined(__APPLE__)
        // Linux 的 GPU 子进程默认带 seccomp 沙箱起步；无 setuid 的 chrome-sandbox 时
        // 它会反复启动失败并让主进程 FATAL 退出（GPU process isn't usable. Goodbye.）。
        command_line->AppendSwitch("disable-gpu-sandbox");
#endif
    }
    IMPLEMENT_REFCOUNTING(WebviewApp);
};

// 三平台共用的 CefSettings 基线：无沙箱 + 透明背景 + CDP 端口（0 = 不开）。
// Linux 用不透明背景：ARGB 子窗口要求 GTK 父窗也是 ARGB，无合成器时建不出窗口
// （详见 webview_window.cpp createBrowserIn）。
void applyBaseSettings(CefSettings& s) {
    s.no_sandbox = true;
#ifdef _WIN32
    s.background_color = 0x00000000;
#else
    s.background_color = 0xFFFFFFFF;
#endif
    if (midware::AgentConfig::instance().webview_cdp_port > 0)
        s.remote_debugging_port = midware::AgentConfig::instance().webview_cdp_port;
}

}  // namespace

#ifdef _WIN32
// 单实例闸的实例指纹：exe 目录的 FNV-1a 哈希。
// 同一份程序(同一目录)= 同一个实例；不同目录的副本(如测试沙箱)= 各自独立。
static std::wstring singleInstanceTag() {
    unsigned long long h = 1469598103934665603ULL;
    for (wchar_t c : GetExeDir()) {
        const unsigned long long v =
            (c >= L'A' && c <= L'Z') ? static_cast<unsigned long long>(c + 32)
                                     : static_cast<unsigned long long>(c);
        h = (h ^ v) * 1099511628211ULL;
    }
    wchar_t buf[32];
    _snwprintf_s(buf, _countof(buf), _TRUNCATE, L"%016llx", h);
    return std::wstring(buf);
}

// 单实例闸：同一份程序已在跑则把它的窗口提到前台并返回 false。
// ⚠ GetLastError() 必须紧接 CreateMutexW 取:中间任何 CRT 调用(含 static 局部量初始化守卫)
//   都可能把它冲掉 —— 之前那么写导致这闸时灵时不灵(漏判=单实例失效,误判=顶掉别人的副本)。
static bool ensureSingleInstance() {
    static HANDLE g_single = nullptr;
    static bool g_checked = false;
    if (g_checked) return true;
    g_checked = true;
    const std::wstring name = L"memoc_SingleInstance_" + singleInstanceTag();
    g_single = CreateMutexW(NULL, TRUE, name.c_str());
    const DWORD err = GetLastError();
    if (g_single == nullptr || err != ERROR_ALREADY_EXISTS) return true;
    HWND w = FindWindowW(L"ProcCefWnd", NULL);
    if (w) { ShowWindow(w, SW_RESTORE); SetForegroundWindow(w); }
    return false;
}

static bool initWindows(const CefMainArgs& args) {
    g_app = new WebviewApp();
    if (CefExecuteProcess(args, g_app, nullptr) >= 0) exit(0);
    if (!ensureSingleInstance()) return false;
    _wremove((GetExeDir() + L"\\cef_app.log").c_str());

    CefSettings s;
    applyBaseSettings(s);
    CefString(&s.log_file) = GetExeDir() + L"\\cef_ceflog.log";
    s.log_severity = LOGSEVERITY_VERBOSE;
    CefString(&s.root_cache_path) = GetExeDir() + L"\\cefdata";
    const bool cefOk = CefInitialize(args, s, g_app.get(), nullptr);
    const DWORD gle = GetLastError();
    midware::Log("[cefinit] CefInitialize ret=%d gle=%lu (0x%08lX)",
                 (int)cefOk, (unsigned long)gle, (unsigned long)gle);
    return cefOk;
}
#elif defined(__APPLE__)
static bool initMac(const CefMainArgs& args) {
    g_app = new WebviewApp();
    if (CefExecuteProcess(args, g_app, nullptr) >= 0) exit(0);
    CefSettings s;
    applyBaseSettings(s);
    const std::string cache = midware::DirU8() + "cefdata";
    CefString(&s.root_cache_path).FromASCII(cache.c_str());
    CefInitialize(args, s, g_app.get(), nullptr);
    return true;
}
#else
static bool initLinux(const CefMainArgs& args) {
    g_app = new WebviewApp();
    if (CefExecuteProcess(args, g_app, nullptr) >= 0) exit(0);
    gtk_disable_setlocale();
    gtk_init(NULL, NULL);
    detail::setDestroyedFlag(false);
    CefSettings s;
    applyBaseSettings(s);
    const std::string cache = midware::DirU8() + "cefdata";
    CefString(&s.root_cache_path).FromASCII(cache.c_str());
    const std::string resdir = midware::DirU8();
    CefString(&s.resources_dir_path).FromASCII(resdir.c_str());
    CefString(&s.locales_dir_path).FromASCII((resdir + "locales").c_str());
    CefString(&s.log_file).FromASCII((resdir + "cef_ceflog.log").c_str());
    s.log_severity = LOGSEVERITY_VERBOSE;
    const bool cefOk = CefInitialize(args, s, g_app.get(), nullptr);
    midware::Log("[cefinit] linux CefInitialize ret=%d", (int)cefOk);
    return cefOk;
}
#endif

bool CefInit(const CefMainArgs& args) {
    midware::AgentConfig::instance().ensureLoaded();
    bool ok = false;
#ifdef _WIN32
    ok = initWindows(args);
#elif defined(__APPLE__)
    ok = initMac(args);
#else
    ok = initLinux(args);
#endif
    // 崩溃 dump 的落盘目录（CEF 崩了会把 dump 放这儿 ⇒ 事后知道去哪找）。
    const std::string dumpDir = webviewwin::CrashpadReportsDir();
    midware::Log("[crash] dump 目录 = %s", dumpDir.empty() ? "<未知>" : dumpDir.c_str());
    return ok;
}

void CefShutdown() { ::CefShutdown(); }

void CefDoWork() {
    static int n = 0;
    ++n;
    if (n <= 3 || n % 1000 == 0) midware::Log("[cefinit] CefDoWork n=%d", n);
    RendererWatchdog::instance().tick();
    CefDoMessageLoopWork();
}

bool WindowDestroyed() {
#ifdef _WIN32
    HWND h = detail::parentHwnd();
    return !h || !IsWindow(h);
#else
    return detail::destroyedFlag();
#endif
}

#ifdef _WIN32
// Windows 主消息循环。为什么不能纯 PeekMessageW 轮询：Peek 非阻塞，队列空时立刻返回 FALSE，
// 为什么等待必须带 10ms 超时：memoc 是 CEF external message pump，官方要求宿主实现
void RunMessagePump() {
    constexpr DWORD kPumpTickMs = 10;
    MSG msg;
    while (true) {
        if (::PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }
        if (WindowDestroyed()) return;
        CefDoWork();
        ::MsgWaitForMultipleObjects(0, NULL, FALSE, kPumpTickMs, QS_ALLINPUT);
        CefDoWork();
    }
}
#endif

}  // namespace webviewwin

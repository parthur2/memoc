// memc.cpp — memoc 入口（直接开 webview；跨平台）
// Windows: WinMain + CoInitializeEx + GDI+ + AUMID + 带超时的 MsgWait 主循环；Linux/mac: main + 框架自带阻塞循环。
#ifdef _WIN32
#include <windows.h>
#include <string>
#include "../gdiplus_mini.h"
#include "../midware/_util/midware.h"
#include "../midware/_util/midware_storage.h"
#include "../midware/config/agent_config.h"
#include "../midware/http/http_events.h"
#else
#include <gtk/gtk.h>
#include <string>
#include "../midware/_util/midware.h"
#include "../midware/_util/midware_storage.h"
#include "../midware/config/agent_config.h"
#include "../midware/http/http_events.h"
#endif
#include "../midware/chat/session_status_watch.h"   // 会话状态巡检 + 周期 WS 批量推送
#include "../midware/_util/midware_runtime.h"        // 运行时环境装配（子进程 PATH 注入）
#include "../utils/process.h"
#include "../utils/crash_seh.h"
#include "../window/webview_window.h"
#include "../utils/procgroup_util.h"
#include <exception>
#include <fstream>
#include <string>
#include <cstdlib>
#include <system_error>
#include <typeinfo>


namespace {

// 🔴 2026-10-28：桌面端启动即崩（0xC0000409 / BEX64 = 未捕获异常）时，用户只能看到
//    "闪退"，没有任何原因；GUI 程序也没有 stderr 可看。
//    ⇒ 这里把未捕获异常的 what() 落盘，让崩溃可诊断。
void writeCrashInfo(const char* tag, const char* what) {
    try {
        std::ofstream f("memoc_crash.txt", std::ios::app);
        f << "[" << tag << "] " << (what ? what : "(null)") << "\n";
        f.flush();
    } catch (...) {
    }
}

void installCrashReporter() {
    std::set_terminate([]() {
        std::string msg;
        try {
            if (auto e = std::current_exception()) {
                try {
                    std::rethrow_exception(e);
                } catch (const std::exception& ex) {
                    msg = ex.what();
                } catch (...) {
                    msg = "(non-std C++ exception)";
                }
            } else {
                msg = "(terminate without current exception)";
            }
        } catch (...) {
            msg = "(failed to inspect exception)";
        }
        writeCrashInfo("terminate", msg.c_str());
        std::abort();
    });
#ifdef _WIN32
    crash_seh::install();
#endif
}

#ifdef _WIN32
std::wstring widen(const char* s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? (size_t)n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    return w;
}
#endif

// 平台日志统一入口：proc::LogInfo 在 Windows 只收 wchar_t*，把这一处分叉收在这里。
void logMain(const char* msg) {
#ifdef _WIN32
    proc::LogInfo(L"%s", widen(msg).c_str());
#else
    proc::LogInfo("%s", msg);
#endif
}

// 本地事件服务器：/static（静态文件）+ /ws（WS 事件通道）两个端点。
// WS 默认开（webview.ws_events）。start 幂等且自己写日志，端口 0 = OS 自动挑空闲。
void startHttpEvents() {
    auto& cfg = midware::AgentConfig::instance();
    auto& srv = midware::HttpEventsServer::instance();
    if (!cfg.webview_ws_events) return;
    const std::string bind = cfg.webview_ws_events_bind + ":0";
    if (!srv.start(bind)) {
        logMain("[main] HttpEventsServer.start 失败 — 退回 CEF 桥通道");
        srv.setEventChannel(midware::HttpEventsServer::EventChannel::Cef);
        return;
    }
    srv.configureWsBuffer((size_t)cfg.webview_ws_buffer_frames,
                          (size_t)cfg.webview_ws_buffer_bytes);
    srv.setWsPingIntervalSec(cfg.webview_ws_ping_interval_sec);
    srv.setWsIdleTimeoutSec(cfg.webview_ws_idle_timeout_sec);
    // 通道模式**不在这里切**：默认留在 CEF 桥，由前端 WS 真连上后经 set_event_channel 切过去。
}

// 会话状态巡检：真源 = 进程内运行态 ⇒ 重置库里陈旧的 conversationlist.status，
// 并每 30 秒把「正在对话」的会话一次性推给前端（左栏动态图标）。
void startSessionStatusWatch() {
    midware::SessionStatusWatch::instance().start(30);
}

void openStorage() {
    // 存储先开：AgentConfig 在 CefInit 阶段就要读模型目录(registry.db)，
    // 适配层走 Storage::instance().providers() —— 库未开时该指针为空 ⇒ 启动即崩(0xC0000005)。
    // 只主进程开：CEF 子进程(renderer/gpu/utility)与自带 worker 都不碰存储，
    // 多进程同时建表/写种子会撞锁，彼此把对方顶成"开库失败"。
    std::string e;
    if (!midware::Store::instance().open(midware::paths::storageRoot(), &e)) {
        midware::Log("[main] 存储打开失败(按内置默认参数运行): %s", e.c_str());
        return;
    }
    const std::string& w = midware::Store::instance().initWarn();
    if (!w.empty()) midware::Log("[main] 存储降级(部分表未建/未更新): %s", w.c_str());
}

void stopServices() {
    midware::SessionStatusWatch::instance().stop();
    midware::BackgroundTeardown::instance().shutdown();
    midware::HttpEventsServer::instance().stop();
    proc::Shutdown();
    webviewwin::CefShutdown();
}

}  // namespace

#ifdef _WIN32

extern "C" HRESULT WINAPI SetCurrentProcessExplicitAppUserModelID(const wchar_t*);

namespace {

// IsCefAux 判断本次进程是否为 CEF 辅助进程（CEF 子进程都带 --type=xxx）。
// 辅助进程不开存储：并发建表/写种子会撞锁。
bool IsCefAux() {
    bool aux = false;
    int n = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 1; argv && i < n; ++i) {
        if (std::wstring(argv[i]).rfind(L"--type=", 0) == 0) { aux = true; break; }
    }
    if (argv) LocalFree(argv);
    return aux;
}

}  // namespace

static int runMain(HINSTANCE hInst) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    SetCurrentProcessExplicitAppUserModelID(L"com.procgroup.demo");
    const bool aux = IsCefAux();
    if (!aux) openStorage();
    if (!webviewwin::CefInit(CefMainArgs(hInst))) return 0;
    GdiplusStartupInput_ gpsi;
    gpsi.GdiplusVersion = 1;
    ULONG_PTR gdipToken = 0;
    GdiplusStartup(&gdipToken, &gpsi, NULL);
    proc::Init();
    // 运行时环境装配：初始化 RuntimeManager 并注册子进程环境注入
    // （PATH = shims → 激活版本 bin → ~/.local/bin → ~/.skillhub → 系统 PATH）。
    // 必须在任何子进程起来之前做，否则早期子进程拿不到运行时路径。
    // 🔴 Windows 入口曾经漏掉这一行 ⇒ 注入从未生效（内置 python/node/bash 解析不到）。
    midware::setupRuntimeEnv();
    startHttpEvents();
    // 巡检线程只在主进程起：CEF 子进程不开存储（并发建表/写种子会撞锁）。
    if (!aux) startSessionStatusWatch();
    webviewwin::Open(hInst);
    webviewwin::RunMessagePump();
    logMain("[main] exit_loop 进入，先 Shutdown 子进程树");
    stopServices();
    logMain("[main] CefShutdown 完成");
    GdiplusShutdown(gdipToken);
    return 0;
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int) {
    installCrashReporter();
    try {
        return runMain(hInst);
    } catch (const std::exception& e) {
        writeCrashInfo("exception", e.what());
        // 附上错误码：像 "resource deadlock would occur" 这种光看文本判不出来源，
        // 带上 (value, category) 才能定性。
        {
            std::ofstream f("memoc_crash.txt", std::ios::app);
            const std::system_error* se = dynamic_cast<const std::system_error*>(&e);
            if (se) {
                f << "[code] value=" << se->code().value()
                  << " category=" << se->code().category().name() << "\n";
            } else {
                f << "[code] type=" << typeid(e).name() << "\n";
            }
            f.flush();
        }
        return 1;
    } catch (...) {
        writeCrashInfo("exception", "(unknown exception)");
        return 1;
    }
}

#else  // ==================== macOS / Linux 入口 ====================

namespace {

// IsCefAux 判断本次进程是否为 CEF 辅助进程（CEF 子进程都带 --type=xxx）。
// 辅助进程不开存储：并发建表/写种子会撞锁。
bool IsCefAux(int argc, char* argv[]) {
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]).rfind("--type=", 0) == 0) return true;
    }
    return false;
}

}  // namespace

static int runMain(int argc, char* argv[]);

int main(int argc, char* argv[]) {
    installCrashReporter();
    try {
        return runMain(argc, argv);
    } catch (const std::exception& e) {
        writeCrashInfo("exception", e.what());
        return 1;
    } catch (...) {
        writeCrashInfo("exception", "(unknown exception)");
        return 1;
    }
}

static int runMain(int argc, char* argv[]) {
    const bool aux = IsCefAux(argc, argv);
    if (!aux) openStorage();
    CefMainArgs args(argc, argv);
    if (!webviewwin::CefInit(args)) return 0;
    proc::Init();
    // 运行时环境装配：初始化 RuntimeManager 并注册子进程环境注入
    // （PATH = shims → 激活版本 bin → ~/.local/bin → ~/.skillhub → 系统 PATH）。
    // 必须在任何子进程起来之前做，否则早期子进程拿不到运行时路径。
    midware::setupRuntimeEnv();
    startHttpEvents();
    // 巡检线程只在主进程起：CEF 子进程不开存储（并发建表/写种子会撞锁）。
    if (!aux) startSessionStatusWatch();
    webviewwin::Open();
#ifdef __APPLE__
    CefRunMessageLoop();
#else
    gtk_main();
#endif
    logMain("[main] exit_loop 进入，先 Shutdown 子进程树");
    stopServices();
    logMain("[main] CefShutdown 完成");
    return 0;
}

#endif

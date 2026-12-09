// window/webview_window_client.cpp —— CEF client 单元：浏览器生命周期 / 路由注册 / 崩溃看门狗挂点 / 尺寸同步。
// 从 webview_window.cpp 拆出（单文件 30KB 红线）：client（浏览器侧）与「窗口过程」（原生侧）是两层职责，
//   分开各自才长得大；本文件**不含任何窗口过程代码**（WndProc 那套在 webview_window_proc.cpp）。
#include "webview_window.h"
#include "webview_window_internal.h"
#include "webview_diag.h"
#include "include/cef_app.h"
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_frame.h"
#include "include/cef_load_handler.h"
#include "../midware/_util/midware.h"

#ifdef _WIN32
#include "../utils/glass.h"
#endif

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>

namespace {

// 每个 CefBrowser 分配两个自增 id：window_id（窗口级 session 池归属）与 browser_id（= GetIdentifier）。
// 起点 1，0 是「未分配」哨兵。
std::atomic<int> g_next_window_id{1};
std::atomic<int> g_next_browser_id{1};

// 窗口是否已销毁（GTK destroy / Cocoa 退出；Windows 走 WM_DESTROY 收口）。
bool g_destroyed = false;

// ==================== Client：窗口层（玻璃 / 尺寸），js_bridge 由 midware::BridgeClient 基类处理 ====================
class ProcClient : public midware::BridgeClient, public CefLifeSpanHandler,
                     public CefLoadHandler {
public:
    ProcClient() : diag_(new webviewwin::DiagDisplayHandler),
                   render_(new webviewwin::RenderProcessHandler) {
        // 熔断提示：页面已经死了 ⇒ 前端 toast 收不到 ⇒ 只能给在窗口标题上。
        render_->setBlockedNotice([](const std::string& msg) {
            midware::Log("[rsp] 崩溃熔断提示：%s", msg.c_str());
            webviewwin::detail::SetCrashNotice(msg);
        });
        // 内存高水位 ⇒ 通知页面降级（收起展开内容 / 缩小轮次窗口）。
        webviewwin::RendererWatchdog::instance().setDegradeNotify(
            [](bool high, std::size_t rssMb) { webviewwin::PushMemGuard(high, rssMb); });
    }
    CefRefPtr<CefBrowser> browser;
    int window_id_ = 0;       // C 步：OnAfterCreated 时分配
    int browser_id_ = 0;      // C 步：OnAfterCreated 时分配（=browser->GetIdentifier()）
    virtual CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
    // console 落盘（JS 的 error/warning 此前完全不可见 ⇒ 白屏后无从查起）。
    virtual CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return diag_; }
    // 渲染进程崩溃 / 假死回调（CEF 原生 ⇒ 崩溃时刻与原因都准）。
    virtual CefRefPtr<CefRequestHandler> GetRequestHandler() override { return render_; }
    // 载入完成回调（清标题上的崩溃提示用）。
    virtual CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
    // 页面载入完成 ⇒ 清掉崩溃提示（用户手动 F5 恢复后不再挂着警告）。
    virtual void OnLoadEnd(CefRefPtr<CefBrowser> b, CefRefPtr<CefFrame> frame,
                           int http_status_code) override {
        if (browser && b && browser->IsSame(b)) {
            webviewwin::detail::SetCrashNotice("");
            webviewwin::RendererWatchdog::instance().pushDegradeState();
        }
    }

#ifdef _WIN32
        // D67：单浏览器防御。g_client 是**主窗专用**：若 DevTools/弹窗等 secondary
        //   browser 也走本 client（右键检查的内建 DevTools 即此路径），一旦覆盖
        //   browser 字段 ⇒ SyncBrowserToParent 会把 DevTools 窗口当主窗子窗
    virtual void OnAfterCreated(CefRefPtr<CefBrowser> b) override {
        if (browser) {
            midware::Log("secondary browser created id=%d (ignored, no takeover)",
                         (int)b->GetIdentifier());
            return;
        }
        browser = b;
        render_->setMainBrowserId((int)b->GetIdentifier());
        browser_id_ = (int)b->GetIdentifier();
        if (browser_id_ <= 0) browser_id_ = g_next_browser_id.fetch_add(1);
        window_id_  = g_next_window_id.fetch_add(1);
        midware::Log("browser created browser_id=%d window_id=%d", browser_id_, window_id_);

        CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create("cef_route_init");
        m->GetArgumentList()->SetString(2, "register");
        m->GetArgumentList()->SetString(3, std::to_string(browser_id_));
        m->GetArgumentList()->SetString(4, std::to_string(window_id_));
        b->GetMainFrame()->SendProcessMessage(PID_RENDERER, m);

        HWND child = b->GetHost()->GetWindowHandle();
        // D67：给子窗 / 孙窗挂边缘命中测试 subclass（判定逻辑在窗口过程单元里）。
        webviewwin::detail::AttachHitTestSubclasses(child);
        glass::Apply(child, glass::MATERIAL_NONE, glass::IsSystemDark());
        webviewwin::SyncBrowserToParent();
    }
#else
        // D67：同 Win 分支 —— secondary browser 不接管（见上方注释）。
    virtual void OnAfterCreated(CefRefPtr<CefBrowser> b) override {
        if (browser) {
            midware::Log("secondary browser created id=%d (ignored, no takeover)",
                         (int)b->GetIdentifier());
            return;
        }
        browser = b;
        render_->setMainBrowserId((int)b->GetIdentifier());
        browser_id_ = (int)b->GetIdentifier();
        if (browser_id_ <= 0) browser_id_ = g_next_browser_id.fetch_add(1);
        window_id_  = g_next_window_id.fetch_add(1);
        midware::Log("browser created browser_id=%d window_id=%d", browser_id_, window_id_);

        CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create("cef_route_init");
        m->GetArgumentList()->SetString(2, "register");
        m->GetArgumentList()->SetString(3, std::to_string(browser_id_));
        m->GetArgumentList()->SetString(4, std::to_string(window_id_));
        b->GetMainFrame()->SendProcessMessage(PID_RENDERER, m);
        webviewwin::SyncBrowserToParent();
    }
#endif
        // D67：secondary browser（DevTools/弹窗）关闭不牵连主窗 —— 否则会把
        //   主窗的 browser_id 从 renderer 镜像表里 unregister 掉（cpp→js 消息路由断）、
        //   清掉主窗 session。这正是"DevTools 一关，memoc 页面各种没反应"的结构风险。
    virtual void OnBeforeClose(CefRefPtr<CefBrowser> b) override {
        if (browser && !browser->IsSame(b)) {
            midware::Log("secondary browser closed id=%d (ignored)", (int)b->GetIdentifier());
            return;
        }
        int cleared = midware::SessionRegistry::instance().destroyByWindow(window_id_);
        if (cleared > 0) {
            midware::Log("OnBeforeClose window=%d cleared=%d sessions", window_id_, cleared);
        }
        if (browser_id_ > 0) {
            CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create("cef_route_init");
            m->GetArgumentList()->SetString(2, "unregister");
            m->GetArgumentList()->SetString(3, std::to_string(browser_id_));
            if (browser && browser->IsValid()) {
                browser->GetMainFrame()->SendProcessMessage(PID_RENDERER, m);
            }
        }
#ifdef __APPLE__
        g_destroyed = true;
        CefQuitMessageLoop();
#endif
        midware::Log("closed window=%d browser=%d", window_id_, browser_id_);
    }
    IMPLEMENT_REFCOUNTING(ProcClient);

private:
    // console 落盘用（JS 的 error/warning 落进 cef_app.log）。
    CefRefPtr<webviewwin::DiagDisplayHandler> diag_;
    // 渲染进程崩溃 / 假死回调用（CEF 原生 ⇒ 落进 cef_app.log）。
    CefRefPtr<webviewwin::RenderProcessHandler> render_;
};

CefRefPtr<ProcClient> g_client;

}  // namespace

namespace webviewwin {

// 主窗句柄：内置浏览器的原生窗口挂在它下面（与主 CEF browser 平级 ⇒ 靠 z 序压在其上）。
CefWindowHandle MainWindowHandle() {
#ifdef _WIN32
    return (CefWindowHandle)detail::parentHwnd();
#else
    return (CefWindowHandle)0;
#endif
}

// 主 CEF browser 句柄：内置浏览器 SetWindowPos 时以它为 hWndInsertAfter ⇒ 排在它之上。
CefWindowHandle MainBrowserHandle() {
#ifdef _WIN32
    if (!g_client || !g_client->browser) return (CefWindowHandle)0;
    return (CefWindowHandle)g_client->browser->GetHost()->GetWindowHandle();
#else
    return (CefWindowHandle)0;
#endif
}

// 主 CEF browser 的主 frame：内置浏览器的事件（地址变化等）要送回**主页面**的 JS。
CefRefPtr<CefFrame> MainBrowserFrame() {
    if (!g_client || !g_client->browser) return nullptr;
    return g_client->browser->GetMainFrame();
}

// 把「渲染进程内存水位」事件推给主页面（前端据此收起展开内容 ⇒ 主动降级）。
// 🔴 为什么要往页面推：渲染进程被系统 OOM 打死 ⇒ 页面直接崩，C++ 侧只能事后记日志；
//    只有让页面**提前**知道水位高、主动收起展开内容，才有可能不走到那一步。
void PushMemGuard(bool high, std::size_t rssMb) {
    CefRefPtr<CefFrame> frame = MainBrowserFrame();
    if (!frame) return;
    char js[160];
    snprintf(js, sizeof(js), "window.__memocMemGuard && window.__memocMemGuard(%d,%llu)",
             high ? 1 : 0, static_cast<unsigned long long>(rssMb));
    frame->ExecuteJavaScript(js, frame->GetURL(), 0);
}

// MainClient 主窗的 CEF client（全局唯一）。
CefRefPtr<CefClient> MainClient() { return g_client; }

// CreateMainClient 创建主 client（全局唯一；重复调用无效果）。
void CreateMainClient() {
    if (!g_client) g_client = new ProcClient();
}

#ifndef _WIN32
// destroyedFlag 返回窗口是否已销毁（GTK destroy / Cocoa 退出）。
bool detail::destroyedFlag() { return g_destroyed; }
void detail::setDestroyedFlag(bool v) { g_destroyed = v; }
#endif

}  // namespace webviewwin

// ==================== 窗口层（Windows Win32 / Linux GTK） ====================
// 跨平台统一接口：把 CEF 子窗口同步到父窗口的客户区尺寸。
// Win32：CEF 是真实子 HWND，WM_SIZE 时必须 SetWindowPos 才会跟随缩放。
// GTK：CEF 嵌为独立 X11 子窗口 XID，GTK resize 事件不会传到 XID 上，必须 XResizeWindow（实现见门面单元）。
// macOS：Cocoa NSView 子视图自动 autoresize，无需干预。
namespace webviewwin {
#if defined(_WIN32)
// D66：父窗句柄用主窗句柄（权威，CreateWindowExW 的返回值），子窗用 GetWindowHandle()；
void SyncBrowserToParentOs(const CefRefPtr<CefBrowserHost>& host) {
    HWND parent = webviewwin::detail::parentHwnd();
    if (!parent || !IsWindow(parent)) {
        midware::Log("[sync] early: no parent hwnd (%p)", (void*)parent);
        return;
    }
    HWND child = host->GetWindowHandle();
    if (!child || !IsWindow(child) || child == parent || GetParent(child) != parent)
        child = FindWindowExW(parent, NULL, L"Chrome_WidgetWin_1", NULL);
    if (!child || !IsWindow(child) || child == parent || GetParent(child) != parent) {
        midware::Log("[sync] early: no child hwnd (host=%p parent=%p)", (void*)child, (void*)parent);
        return;
    }
    RECT rc;
    if (!GetClientRect(parent, &rc)) {
        midware::Log("[sync] early: GetClientRect fail gle=%lu", (unsigned long)GetLastError());
        return;
    }
    BOOL ok = SetWindowPos(child, NULL, 0, 0, rc.right, rc.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
    static LONG lastW = -1, lastH = -1;
    if (rc.right == lastW && rc.bottom == lastH) return;
    RECT after{};
    GetWindowRect(child, &after);
    midware::Log("[sync] swp ok=%d target=%ldx%ld child=%p after=%ld,%ld,%ldx%ld", (int)ok,
                 rc.right, rc.bottom, (void*)child, after.left, after.top,
                 after.right - after.left, after.bottom - after.top);
    lastW = rc.right;
    lastH = rc.bottom;
}
#elif defined(__APPLE__)
// Cocoa：contentView 的子视图自动 autoresize ⇒ 无需干预。
void SyncBrowserToParentOs(const CefRefPtr<CefBrowserHost>& host) { (void)host; }
#endif

// SyncBrowserToParent 尺寸同步的跨平台入口（窗口过程与 client 都调它）。
void SyncBrowserToParent() {
    if (!g_client || !g_client->browser || !g_client->browser->GetHost()) {
        midware::Log("[sync] early: browser not ready");
        return;
    }
    CefRefPtr<CefBrowserHost> host = g_client->browser->GetHost();
#if defined(_WIN32) || !defined(__APPLE__)
    SyncBrowserToParentOs(host);
#endif
    host->NotifyMoveOrResizeStarted();
    host->WasResized();
}

}  // namespace webviewwin

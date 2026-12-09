// window/webview_window.cpp —— CEF 窗口层门面：入口 Open / 窗体控制 sink / 浏览器创建 / 跨平台入口分发。
// 另两块职责已拆出：CEF client（webview_window_client.cpp）与 Win32 窗口过程（webview_window_proc.cpp）。
#include "webview_window.h"
#include "webview_window_internal.h"
#include "web_browser_host.h"
#include "window_tray.h"
#include "../midware/_util/midware.h"
#include "../midware/exec/desktop_shell.h"   // 窗口标题 sink / 桌面端启动任务（保留期 sweep）
#include "../midware/config/ui_config.h"     // ui.window_corner（窗口圆角）
#include "../utils/procgroup_util.h"         // GetExeDir
#include "support/text_util.h"

#include <cstdio>
#include <string>

#ifdef _WIN32
#include "../utils/glass.h"
#include <windows.h>
#elif defined(__APPLE__)
#include <Cocoa/Cocoa.h>
#else
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <unistd.h>
#include <sys/types.h>
#endif

namespace webviewwin {
namespace {

#ifdef _WIN32
// ui.window_corner（"round" / "square"）→ DWM 圆角偏好；未知值一律按 round（系统 8px）。
int cornerModeFromConfig(const std::string& mode) {
    return (mode == "square") ? glass::CORNER_NONE : glass::CORNER_ROUND;
}
#endif

#ifndef _WIN32
constexpr int kDefaultW = 900;
constexpr int kDefaultH = 700;

#if defined(__APPLE__)
NSWindow* g_nsWindow = NULL;
#else
GtkWidget* g_window = NULL;
#endif

// <exeDir>/dist/index.html，缺失时回落 <exeDir>/../webui/dist/index.html（与 Win32 分支同约定）。
std::string pageUrlU8() {
    const std::string dir = midware::DirU8();
    std::string url = dir + "dist/index.html";
    FILE* t = fopen(url.c_str(), "rb");
    if (!t) { url = dir + "../webui/dist/index.html"; t = fopen(url.c_str(), "rb"); }
    if (t) fclose(t);
    return "file://" + url;
}

// CEF 浏览器铺满父窗口，背景透明。
void createBrowserIn(CefWindowHandle parent, int w, int h) {
    CefWindowInfo info;
    info.SetAsChild(parent, CefRect(0, 0, w, h));
    CefBrowserSettings bs;
    // 🔴 Linux 必须不透明：透明背景会让 CEF 申请 32 位 ARGB 子窗口，而 GTK 顶层窗是 24 位
    // ⇒ XCreateWindow 视觉不匹配 ⇒ browser 的 X 窗口根本建不出来（表现为整窗空白 + X 报
    // bad_value=子窗口ID 的 Shape/CreateGC 错误）。Windows 走分层窗口，不受此限。
    bs.background_color = 0xFFFFFFFF;
    CefBrowserHost::CreateBrowser(info, MainClient(), CefString(pageUrlU8()), bs, nullptr, nullptr);
    midware::Log("[linux] CreateBrowser parent=0x%lx url=%s", (unsigned long)parent,
                 pageUrlU8().c_str());
}

// GTK 3.15.1+ 给顶层窗挑的是「适配自己 OpenGL 的」32 位 ARGB visual，而 CEF 的子窗口按
// 默认 24 位 visual 创建 ⇒ 视觉不匹配 ⇒ CEF 的 X 窗口根本建不出来（表现为整窗空白，
// 且 X 日志里是 bad_value=子窗口ID 的 Shape/CreateGC 错误）。realize 之前必须切回默认 visual。
void useDefaultX11Visual(GtkWidget* widget) {
    GdkScreen* screen = gdk_screen_get_default();
    if (!screen) return;
    GdkX11Screen* xs = GDK_X11_SCREEN(screen);
    if (!xs) return;
    Visual* def = DefaultVisual(GDK_SCREEN_XDISPLAY(xs), GDK_SCREEN_XNUMBER(xs));
    for (GList* it = gdk_screen_list_visuals(screen); it; it = it->next) {
        GdkVisual* v = GDK_X11_VISUAL(it->data);
        if (def->visualid == gdk_x11_visual_get_xvisual(v)->visualid) {
            gtk_widget_set_visual(widget, v);
            break;
        }
    }
}
#endif

#if !defined(_WIN32) && !defined(__APPLE__)
// GTK configure-event 在窗口尺寸/位置变化时触发；CEF 子 XID 不会自动跟随，必须显式 XResizeWindow。
void OnWindowSize(GtkWidget*, GdkEventConfigure*, gpointer) {
    SyncBrowserToParent();
}

// GTK destroy ⇒ 标记窗口已销毁并退出消息循环。
void OnWindowDestroy(GtkWidget*, gpointer) { detail::setDestroyedFlag(true); gtk_main_quit(); }
#endif

}  // namespace

#if !defined(_WIN32) && !defined(__APPLE__)
// GTK：CEF 子窗口是 X11 XID（独立窗口），用 XResizeWindow 主动 resize。
// configure-event 回调时 gdkw 已更新到新尺寸，这里读 gtk_widget_get_window 拿的是当前最新值。
// 用 SetAsChild 时 CEF 拿到的是父 XID，child XID 由 CEF 内部创建；更稳妥的是 resize child XID。
void SyncBrowserToParentOs(const CefRefPtr<CefBrowserHost>& host) {
    if (!g_window) return;
    GdkWindow* gdkw = gtk_widget_get_window(g_window);
    if (!gdkw) return;
    const gint w = gdk_window_get_width(gdkw);
    const gint h = gdk_window_get_height(gdkw);
    if (w <= 0 || h <= 0) return;
    ::Display* dpy = gdk_x11_display_get_xdisplay(gdk_window_get_display(gdkw));
    CefWindowHandle cef_ch = host->GetWindowHandle();
    XResizeWindow(dpy, cef_ch ? (::Window)cef_ch : (XID)GDK_WINDOW_XID(gdkw), (unsigned)w,
                  (unsigned)h);
    XFlush(dpy);
}
#endif

#if !defined(_WIN32) && !defined(__APPLE__)
// GTK 定时器：gtk_main 只泵 GTK 事件，不泵 CEF ⇒ browser 建不起来、页面永远空白。
// 每 10ms 泵一次 CEF 消息循环（GTK 与 CEF 共用同一线程，不能另起线程）。
gboolean PumpCefLoop(gpointer) {
    webviewwin::CefDoWork();
    return TRUE;
}

// GTK 顶层窗，CEF 挂在其 XID 上（必须先 realize 才有 XID）。
void openLinuxWindow() {
    CreateMainClient();
    g_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(g_window), kDefaultW, kDefaultH);
    gtk_window_set_title(GTK_WINDOW(g_window), "memoc");
    g_signal_connect(G_OBJECT(g_window), "destroy", G_CALLBACK(OnWindowDestroy), NULL);
    g_signal_connect(G_OBJECT(g_window), "configure-event", G_CALLBACK(OnWindowSize), NULL);
    useDefaultX11Visual(g_window);
    gtk_widget_show(g_window);
    gtk_widget_realize(g_window);
    createBrowserIn((CefWindowHandle)GDK_WINDOW_XID(gtk_widget_get_window(g_window)),
                    kDefaultW, kDefaultH);
    g_timeout_add(10, PumpCefLoop, NULL);
}
#endif

#if defined(__APPLE__)
// Cocoa 顶层窗，CEF 作为其 contentView 的子视图。
void openMacWindow() {
    CreateMainClient();
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    NSRect frame = NSMakeRect(100, 100, kDefaultW, kDefaultH);
    g_nsWindow = [[NSWindow alloc] initWithContentRect:frame
        styleMask:(NSTitledWindowMask|NSClosableWindowMask|NSMiniaturizableWindowMask|NSResizableWindowMask)
        backing:NSBackingStoreBuffered defer:NO];
    [g_nsWindow setTitle:@"memoc"];
    createBrowserIn((CefWindowHandle)[g_nsWindow contentView], kDefaultW, kDefaultH);
    [g_nsWindow makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}
#endif

void Open() {
#ifdef _WIN32
    Open(HINSTANCE(GetModuleHandleW(NULL)));
#elif defined(__APPLE__)
    openMacWindow();
#else
    openLinuxWindow();
#endif
}

#ifdef _WIN32
// 标题 + 4 个窗体控制 sink（min/max/close/drag，由 React AppBar 自绘触发）。
void wireWindowSinks() {
    midware::SetWindowTitleSink([](const std::string& name) {
        SetWindowTitleProject(memoc::util::utf8ToWide(name));
    });
    midware::SetWindowControlSinks(
        [] { ShowWindow(detail::parentHwnd(), SW_MINIMIZE); },
        [] { detail::ToggleMaximizeRestore(); },
        [] { PostMessageW(detail::parentHwnd(), WM_CLOSE, 0, 0); },
        [](int sx, int sy) { detail::startSystemMove(sx, sy); });
    // 「隐藏到托盘」：标题栏按钮 ⇒ 主窗隐藏 + 通知区留图标（双击图标唤回界面）。
    webviewwin::WireTraySinks();
    // 窗口圆角热应用：设置里改 ui.window_corner ⇒ 立刻重设 DWM 圆角（不用重启）。
    midware::SetWindowCornerSink([](const std::string& mode) {
        glass::ApplyCorner(detail::parentHwnd(), cornerModeFromConfig(mode));
    });
}

// D59 观测②：CreateBrowser 返回 bool；返回 false = 浏览器从未创建。
void createBrowser() {
    HWND hwnd = detail::parentHwnd();
    ShowWindow(hwnd, SW_SHOW);
    RECT rc;
    GetClientRect(hwnd, &rc);
    CefWindowInfo info;
    info.SetAsChild(hwnd, CefRect(0, 0, rc.right, rc.bottom));
    CefBrowserSettings bs;
    bs.background_color = 0x00000000;
    const std::wstring dir = GetExeDir();
    std::wstring url = dir + L"dist\\index.html";
    if (GetFileAttributesW(url.c_str()) == INVALID_FILE_ATTRIBUTES)
        url = dir + L"..\\webui\\dist\\index.html";
    for (auto& c : url)
        if (c == L'\\') c = L'/';
    CefString pageUrl = CefString(L"file:///" + url);
    bool cbOk = CefBrowserHost::CreateBrowser(info, MainClient(), pageUrl, bs, nullptr, nullptr);
    midware::Log("[cefinit] CreateBrowser ret=%d url=%ls", (int)cbOk, pageUrl.c_str());
}

void Open(HINSTANCE hInst) {
    CreateMainClient();
    // 内置浏览器：把命令实现挂到 midware 接缝（前端 web_* 命令由此进窗口层）。
    RegisterWebBrowserSink();
    WNDCLASSW wc = {};
    wc.lpfnWndProc = detail::WindowProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIcon(hInst, MAKEINTRESOURCE(1));
    wc.lpszClassName = L"ProcCefWnd";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, L"ProcCefWnd", L"memoc", WS_POPUP | WS_THICKFRAME | WS_VISIBLE,
                                100, 100, 900, 700, NULL, NULL, hInst, NULL);
    detail::setParentHwnd(hwnd);
    detail::installD70Hook();
    glass::Apply(hwnd, glass::MATERIAL_NONE, glass::IsSystemDark());
    // 窗口圆角：读 ui.window_corner（base_config 的 ui 段），默认 round = 系统 8px。
    // Win10 无此 DWM 属性 ⇒ ApplyCorner 返回 false，窗口保持直角（静默降级，不报错）。
    const midware::UiConfig uiCfg = midware::UiConfig::loadOrDefault();
    glass::ApplyCorner(hwnd, cornerModeFromConfig(uiCfg.ui_window_corner));
    wireWindowSinks();
    midware::StartDesktopStartupTasks();
    createBrowser();
}
#endif

#ifndef _WIN32
namespace detail {
// 非 Windows 没有标题栏提示位 ⇒ 只落盘，保证日志里能看到「已熔断」。
void SetCrashNotice(const std::string& text) {
    if (!text.empty()) midware::Log("[rsp] crash notice: %s", text.c_str());
}
}  // namespace detail
#endif

}  // namespace webviewwin

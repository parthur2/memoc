// window/webview_window_proc.cpp —— Win32 窗口过程单元：主窗 HWND / WndProc / 边缘命中测试 / 最大化边界 / 系统拖动。
// 从 webview_window.cpp 拆出（单文件 30KB 红线）：这块是**高频改动区**（托盘 / 最大化 / 拖边都在这），
//   独立成文件才有地方长；本文件只管原生窗口，不碰 CEF client 与业务逻辑。
#ifdef _WIN32

#include "webview_window.h"
#include "webview_window_internal.h"
#include "window_tray.h"
#include "../midware/_util/midware.h"
#include "support/text_util.h"

#include <commctrl.h>
#include <windows.h>

#include <string>

namespace webviewwin {
namespace {

// 主窗句柄（权威：CreateWindowExW 的返回值；子/孙窗 subclass 需要它算热区）。
HWND g_hwnd;

// 标题口径缓存：项目名 + 崩溃提示。两者各自缓存、任一变化都重算标题
//   ⇒ 崩溃提示是**追加**在项目名之后，不会互相覆盖（也不会把项目名洗掉）。
std::wstring g_project_name;
std::wstring g_crash_notice;

// 按缓存重算主窗标题：memoc — <项目名>[<崩溃提示>]。
void ApplyWindowTitle() {
    if (!g_hwnd || !IsWindow(g_hwnd)) return;
    std::wstring title = L"memoc";
    if (!g_project_name.empty()) title += L" \u2014 " + g_project_name;
    if (!g_crash_notice.empty()) title += L" [" + g_crash_notice + L"]";
    SetWindowTextW(g_hwnd, title.c_str());
}

// D67：边缘热区计算（lParam=屏幕坐标）—— 父窗 WM_NCHITTEST 与子/孙窗 subclass 共用同一套。
//   由 D65② 的内联计算提取而来，保证三处判定完全一致（不一致会出现
//   「子窗放行 HTTRANSPARENT 但父窗算 HTCLIENT」的落空）。
LRESULT EdgeHitFromScreen(HWND hwnd, POINT pt) {
    RECT wr{};
    if (!hwnd || !GetWindowRect(hwnd, &wr)) return HTCLIENT;
    const int cx = GetSystemMetrics(SM_CXSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
    const int cy = GetSystemMetrics(SM_CYSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
    const bool onL = pt.x <  wr.left  + cx;
    const bool onR = pt.x >= wr.right - cx;
    const bool onT = pt.y <  wr.top   + cy;
    const bool onB = pt.y >= wr.bottom - cy;
    if (onL && onT) return HTTOPLEFT;
    if (onR && onT) return HTTOPRIGHT;
    if (onL && onB) return HTBOTTOMLEFT;
    if (onR && onB) return HTBOTTOMRIGHT;
    if (onL) return HTLEFT;
    if (onR) return HTRIGHT;
    if (onT) return HTTOP;
    if (onB) return HTBOTTOM;
    return HTCLIENT;
}

// D67：CEF 渲染宿主孙窗（Chrome_RenderWidgetHostHWND）subclass —— 边缘放行 HTTRANSPARENT。
LRESULT CALLBACK CefRenderSubclassProc(
    HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref) {
    // 它是真实鼠标 hit-test 的**最深窗口**（三层：ProcCefWnd → Chrome_WidgetWin_1 → 本窗），
    // 若它对边缘返回 HTCLIENT，系统就停在这里、鼠标消息直接给它 —— 父窗永远收不到
    // WM_NCHITTEST。边缘时返回 HTTRANSPARENT 让系统向更深子窗下探：
    // 孙 → 子（同样放行）→ 父（返回 HTLEFT 进 sizing 模态循环）。
    // 非边缘一律原样透传，页面点击行为零影响。
    if (msg == WM_NCHITTEST) {
        LRESULT def = DefSubclassProc(hwnd, msg, wp, lp);
        if (def == HTCLIENT && g_hwnd && IsWindow(g_hwnd)) {
            POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
            if (EdgeHitFromScreen(g_hwnd, pt) != HTCLIENT) {
                midware::Log("[hit] render=%p edge->HTTRANSPARENT pt=(%ld,%ld)",
                             (void*)hwnd, (long)pt.x, (long)pt.y);
                return HTTRANSPARENT;
            }
        }
        return def;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

// D67：CEF 子窗（Chrome_WidgetWin_1）subclass：边缘放行 + 孙窗创建时顺带挂上渲染孙窗 subclass。
LRESULT CALLBACK CefChildSubclassProc(
    HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_NCHITTEST) {
        LRESULT def = DefSubclassProc(hwnd, msg, wp, lp);
        if (def == HTCLIENT && g_hwnd && IsWindow(g_hwnd)) {
            POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
            if (EdgeHitFromScreen(g_hwnd, pt) != HTCLIENT) {
                midware::Log("[hit] child=%p edge->HTTRANSPARENT pt=(%ld,%ld)",
                             (void*)hwnd, (long)pt.x, (long)pt.y);
                return HTTRANSPARENT;
            }
        }
        return def;
    }
    if (msg == WM_PARENTNOTIFY && LOWORD(wp) == WM_CREATE && lp) {
        HWND grand = (HWND)lp;
        SetWindowSubclass(grand, CefRenderSubclassProc, 1, 0);
        midware::Log("[hit] render subclass attached via WM_PARENTNOTIFY grand=%p",
                     (void*)grand);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

// D66 观测：确认 WM_SIZE 真的进了 WndProc（只在尺寸变化时打，防拖边刷屏）。
void logSizeChange(UINT msg, WPARAM w, LPARAM l) {
    static int lastW = -1, lastH = -1;
    int nw = (int)(short)LOWORD(l), nh = (int)(short)HIWORD(l);
    if (nw == lastW && nh == lastH) return;
    midware::Log("[sync] WM_SIZE %dx%d wp=%llu", nw, nh, (unsigned long long)w);
    lastW = nw;
    lastH = nh;
    (void)msg;
}

// D65② + D67：WM_NCCALCSIZE return 0 后 DefWindowProc 恒回 HTCLIENT，故自算边缘热区
LRESULT handleNcHitTest(HWND h, WPARAM w, LPARAM l) {
    LRESULT def = DefWindowProc(h, WM_NCHITTEST, w, l);
    if (def != HTCLIENT) return def;
    POINT pt = {(short)LOWORD(l), (short)HIWORD(l)};
    LRESULT hit = EdgeHitFromScreen(h, pt);
    static LRESULT lastHit = HTCLIENT;
    if (hit != HTCLIENT && hit != lastHit) {
        midware::Log("[hit] parent=%p hit=%ld pt=(%ld,%ld)", (void*)h, (long)hit, (long)pt.x,
                     (long)pt.y);
        lastHit = hit;
    }
    return hit;
}

// 最大化要正好铺满**工作区**（任务栏不被盖、四周不溢出）：本窗是 WS_POPUP|WS_THICKFRAME 且
//   WM_NCCALCSIZE→0（无边框自绘），系统按「带边框窗口 / 整屏」算 ⇒ 溢出边框厚度 + 盖住任务栏
//   （实测 1920x1080 屏最大化成 1934x1094）。修法 = 自己填 WM_GETMINMAXINFO（Chromium 同款）。
void applyMaximizeBounds(HWND h, LPARAM l) {
    MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(l);
    HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return;
    const int workW = mi.rcWork.right - mi.rcWork.left;
    const int workH = mi.rcWork.bottom - mi.rcWork.top;
    mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
    mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
    mmi->ptMaxSize.x = workW;
    mmi->ptMaxSize.y = workH;
}

// 最大化 / 还原切换（原生唯一实现）：前端按钮与标题区双击都走它。
void toggleZoom() {
    if (!g_hwnd || !IsWindow(g_hwnd)) return;
    if (IsZoomed(g_hwnd)) ShowWindow(g_hwnd, SW_RESTORE);
    else                  ShowWindow(g_hwnd, SW_MAXIMIZE);
}

// D58 方案D（2026-10-11 拍板）：拖动 = 进系统 SC_MOVE 模态循环，与标准标题栏 / Chrome / Tauri。
// 🔴 双击标题区切最大化/还原**在原生侧判定**：第一次按下就进了下面的模态循环，mouseup 被它吃掉
//    ⇒ 页面只收到 mousedown，收不到 mouseup/click/dblclick ⇒ 前端判不了（实测序列 = 2 条 mousedown）。
void runSystemMove(int sx, int sy) {
    POINT pt{sx, sy};
    RECT wr{};
    if ((sx == 0 && sy == 0) || (GetWindowRect(g_hwnd, &wr) && !PtInRect(&wr, pt))) {
        GetCursorPos(&pt);
    }
    static DWORD lastTick = 0;
    static POINT lastPt{-1, -1};
    const DWORD now = GetTickCount();
    const long dx = (long)pt.x - (long)lastPt.x;
    const long dy = (long)pt.y - (long)lastPt.y;
    const long cx = GetSystemMetrics(SM_CXDOUBLECLK);
    const long cy = GetSystemMetrics(SM_CYDOUBLECLK);
    const bool isDouble = lastTick != 0 && (now - lastTick) <= (DWORD)GetDoubleClickTime() &&
                          dx <= cx && dx >= -cx && dy <= cy && dy >= -cy;
    if (isDouble) {
        lastTick = 0;
        toggleZoom();
        return;
    }
    lastTick = now;
    lastPt = pt;
    RECT before{};
    GetWindowRect(g_hwnd, &before);
    ReleaseCapture();
    SendMessageW(g_hwnd, WM_NCLBUTTONDOWN, (WPARAM)HTCAPTION, MAKELPARAM(pt.x, pt.y));
    RECT after{};
    GetWindowRect(g_hwnd, &after);
    if (before.left != after.left || before.top != after.top) lastTick = 0;
}

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (webviewwin::HandleTrayMessage(m, w, l)) return 0;
    // 托盘右键菜单选中项 ⇒ 系统发 WM_COMMAND 给主窗（与用户真点菜单同一条路径）。
    if (m == WM_COMMAND && webviewwin::HandleTrayCommand(w, l)) return 0;
    if (m == WM_SIZE) {
        logSizeChange(m, w, l);
        webviewwin::SyncBrowserToParent();
    }
    if (m == WM_GETMINMAXINFO) { applyMaximizeBounds(h, l); return 0; }
    if (m == WM_EXITSIZEMOVE) webviewwin::SyncBrowserToParent();
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_DESTROY) { webviewwin::UninstallTray(); PostQuitMessage(0); }
    // 🔴 窗口已隐藏到托盘时关机 ⇒ 系统发 WM_ENDSESSION ⇒ 走关闭路径退出（数据照常落盘）。
    if (m == WM_ENDSESSION && w && !IsWindowVisible(h)) { PostMessageW(h, WM_CLOSE, 0, 0); return 0; }

    if (m == WM_NCCALCSIZE) return 0;
    if (m == WM_NCPAINT) return 0;
    if (m == WM_NCACTIVATE) return w ? 0 : TRUE;
    if (m == WM_NCHITTEST) return handleNcHitTest(h, w, l);
    return DefWindowProc(h, m, w, l);
}

}  // namespace

// ==================== 对外接缝（detail 命名空间） ====================
namespace detail {

HWND parentHwnd() { return g_hwnd; }
void setParentHwnd(HWND hwnd) { g_hwnd = hwnd; }

// WindowProc 主窗的窗口过程（注册进 WNDCLASSW）。
LRESULT CALLBACK WindowProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    return WndProc(h, m, w, l);
}

// AttachHitTestSubclasses 给 CEF 子窗 / 孙窗挂上边缘命中测试 subclass（D67 三层窗口）。
void AttachHitTestSubclasses(HWND child) {
    if (!child) return;
    SetWindowSubclass(child, CefChildSubclassProc, 0, 0);
    HWND grand = FindWindowExW(child, NULL, L"Chrome_RenderWidgetHostHWND", NULL);
    if (grand) {
        SetWindowSubclass(grand, CefRenderSubclassProc, 1, 0);
        midware::Log("[hit] render subclass attached at OnAfterCreated grand=%p",
                     (void*)grand);
    }
}

// ToggleMaximizeRestore 最大化 / 还原切换（原生唯一实现）。
void ToggleMaximizeRestore() { toggleZoom(); }

// startSystemMove 系统 SC_MOVE 拖动。
void startSystemMove(int sx, int sy) { runSystemMove(sx, sy); }

// SetCrashNotice 崩溃提示只能给在窗口层（页面已死 ⇒ 前端 toast 收不到）⇒ 写进标题。
void SetCrashNotice(const std::string& text) {
    g_crash_notice = text.empty() ? std::wstring() : memoc::util::utf8ToWide(text);
    ApplyWindowTitle();
}

}  // namespace detail

// ==================== 公共 API（标题口径） ====================
// 标题口径 = 「memoc — <项目名>[<崩溃提示>]」。项目名变化时由 midware 的
// RPC set_window_project_title → NotifyWindowProjectTitle → 本函数（SetWindowTextW）。
void SetWindowTitleProject(const std::wstring& project_name) {
    g_project_name = project_name;
    ApplyWindowTitle();
}

}  // namespace webviewwin

#endif  // _WIN32

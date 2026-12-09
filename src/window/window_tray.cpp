// window/window_tray.cpp —— 托盘图标实现（Shell_NotifyIcon + 单击/双击唤回 + 右键菜单）
#include "window_tray.h"

#ifdef _WIN32

#include "webview_window_internal.h"   // detail::parentHwnd（主窗句柄）
#include "webview_window.h"            // MainBrowserFrame（把「新建任务」推给主页面）
#include "../midware/_util/midware.h"  // Log
#include "../midware/exec/desktop_shell.h"  // SetWindowHideToTraySink

#include <shellapi.h>
#include <cstring>

namespace webviewwin {
namespace {

// 托盘回调消息（自定义窗口消息；不能与 WM_APP 之外的冲突）。
constexpr UINT kTrayCallbackMsg = WM_APP + 41;
// 托盘项 id（同一个窗口只有一个托盘项 ⇒ 固定 1 即可）。
constexpr UINT kTrayItemId = 1;

// 右键菜单的命令 id（走 WM_COMMAND ⇒ 与用户真点菜单同一条路径）。
constexpr UINT kCmdShow = 41001;
constexpr UINT kCmdNewTask = 41002;
constexpr UINT kCmdExit = 41003;

NOTIFYICONDATAW g_nid = {};
bool g_added = false;
bool g_balloonShown = false;

// 托盘图标用主窗自己的图标（窗口类 GCLP_HICON）⇒ 不用另找资源。
HICON iconOf(HWND owner) {
    return reinterpret_cast<HICON>(GetClassLongPtrW(owner, GCLP_HICON));
}

// 单击/双击托盘图标 ⇒ 把主界面叫回来（显示 + 还原 + 置前）。
void activateOwner() {
    HWND owner = g_nid.hWnd;
    if (!owner || !IsWindow(owner)) return;
    ShowWindow(owner, SW_SHOW);
    if (IsIconic(owner)) ShowWindow(owner, SW_RESTORE);
    SetForegroundWindow(owner);
    BringWindowToTop(owner);
    midware::Log("[tray] activate owner=%p", (void*)owner);
}

// 「新建任务」：把动作推给主页面（前端开一条草稿任务并切过去）。
void notifyNewTask() {
    CefRefPtr<CefFrame> frame = webviewwin::MainBrowserFrame();
    if (!frame) return;
    frame->ExecuteJavaScript("window.__memocTrayAction && window.__memocTrayAction('newTask')",
                             frame->GetURL(), 0);
}

// 右键托盘 ⇒ 弹「显示窗口 / 新建任务 / 退出」菜单（选中项由系统发 WM_COMMAND 给主窗）。
void showTrayMenu(HWND owner) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, kCmdShow, L"显示窗口");
    AppendMenuW(menu, MF_STRING, kCmdNewTask, L"新建任务");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"退出");
    POINT pt;
    GetCursorPos(&pt);
    // 🔴 弹菜单前必须把主窗设为前台：否则点菜单外时菜单不会自动消失（经典 Win32 坑）。
    SetForegroundWindow(owner);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, owner, nullptr);
    DestroyMenu(menu);
    // 菜单关掉后必须再发一条 WM_NULL：否则主窗拿不回前台，菜单下次弹会「闪一下」。
    PostMessageW(owner, WM_NULL, 0, 0);
    midware::Log("[tray] menu closed");
}

// 首次隐藏到托盘时弹一次气泡：Windows 11 会把第三方托盘图标塞进「^ 显示隐藏的图标」面板，
// 用户在任务栏可见区找不到 ⇒ 以为「图标没了」。气泡直接告诉他图标在哪、怎么用。
void showTrayBalloonOnce() {
    if (g_balloonShown) return;
    g_balloonShown = true;
    NOTIFYICONDATAW nid = g_nid;
    nid.uFlags = NIF_INFO;
    wcsncpy_s(nid.szInfoTitle, _countof(nid.szInfoTitle), L"memoc", _TRUNCATE);
    wcsncpy_s(nid.szInfo, _countof(nid.szInfo),
              L"已在托盘运行：单击图标唤回窗口，右键图标打开菜单。图标可能位于任务栏「^ 显示隐藏的图标」中。",
              _TRUNCATE);
    nid.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

}  // namespace

bool InstallTray(HWND owner) {
    if (!owner || !IsWindow(owner)) return false;
    if (g_added) return true;
    std::memset(&g_nid, 0, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = owner;
    g_nid.uID = kTrayItemId;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = kTrayCallbackMsg;
    g_nid.hIcon = iconOf(owner);
    if (!g_nid.hIcon) g_nid.uFlags &= ~NIF_ICON;
    wcsncpy_s(g_nid.szTip, L"memoc", _TRUNCATE);
    g_added = Shell_NotifyIconW(NIM_ADD, &g_nid) ? true : false;
    midware::Log("[tray] install owner=%p added=%d", (void*)owner, g_added ? 1 : 0);
    return g_added;
}

void UninstallTray() {
    if (!g_added) return;
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    g_added = false;
}

bool HandleTrayMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg != kTrayCallbackMsg) return false;
    // 🔴 shell 托盘回调约定：wParam = 托盘项 id，**lParam 才是鼠标消息**。
    //    读成 wParam ⇒ 单击/双击/右键三个分支永远进不去（用户表现为「点了没反应」）。
    switch (lp) {
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
            activateOwner();
            break;
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            showTrayMenu(g_nid.hWnd);
            break;
        default:
            break;
    }
    return true;
}

bool HandleTrayCommand(WPARAM wp, LPARAM lp) {
    (void)lp;
    if (HIWORD(wp) != 0) return false;
    HWND owner = g_nid.hWnd;
    if (!owner || !IsWindow(owner)) return false;
    midware::Log("[tray] cmd=%u", (unsigned)LOWORD(wp));
    switch (LOWORD(wp)) {
        case kCmdShow: activateOwner(); return true;
        case kCmdNewTask: activateOwner(); notifyNewTask(); return true;
        case kCmdExit: PostMessageW(owner, WM_CLOSE, 0, 0); return true;
        default: return false;
    }
}

void HideToTray(HWND owner) {
    if (!owner || !IsWindow(owner)) return;
    InstallTray(owner);
    ShowWindow(owner, SW_HIDE);
    showTrayBalloonOnce();
}

void WireTraySinks() {
    midware::SetWindowHideToTraySink([] {
        HWND owner = webviewwin::detail::parentHwnd();
        if (owner) HideToTray(owner);
    });
}

}  // namespace webviewwin

#endif  // _WIN32

// window/webview_window_internal.h —— webview_*.cpp 之间共享的进程级窗口状态与取证钩子。
// 仅 src/window/ 内可见。
#pragma once

#include "webview_window.h"

#include <string>

#include "include/cef_client.h"

namespace webviewwin {

// SyncBrowserToParent 把 CEF 子窗口同步到父窗口客户区尺寸（跨平台）。
//   窗口过程（尺寸变化）与 client（浏览器创建完成）都会调它。
void SyncBrowserToParent();

// SyncBrowserToParentOs 平台相关的「CEF 子窗铺满父窗客户区」实现。
//   Win32 = SetWindowPos（client 单元，用主窗句柄）；GTK = XResizeWindow（门面单元，GTK 顶层窗在那儿）；
//   macOS = 空实现（Cocoa NSView 自动 autoresize）。
void SyncBrowserToParentOs(const CefRefPtr<CefBrowserHost>& host);

// MainClient 主窗的 CEF client（全局唯一；由 CreateMainClient 创建）。
CefRefPtr<CefClient> MainClient();
// CreateMainClient 创建主 client（全局唯一；重复调用无效果）。
void CreateMainClient();

}  // namespace webviewwin

namespace webviewwin::detail {

#ifdef _WIN32
// parentHwnd 返回主窗句柄（CreateWindowExW 的返回值；未创建为 nullptr）。
HWND parentHwnd();
void setParentHwnd(HWND hwnd);
// WindowProc 主窗的窗口过程（注册进 WNDCLASSW）。
LRESULT CALLBACK WindowProc(HWND h, UINT m, WPARAM w, LPARAM l);
// AttachHitTestSubclasses 给 CEF 子窗 / 孙窗挂上边缘命中测试 subclass（D67 三层窗口）。
void AttachHitTestSubclasses(HWND child);
// ToggleMaximizeRestore 最大化 / 还原切换（原生唯一实现：前端按钮与标题区双击都走它）。
void ToggleMaximizeRestore();
// startSystemMove 系统 SC_MOVE 拖动（标题区双击切最大化在原生侧判定）。
void startSystemMove(int sx, int sy);
#else
// destroyedFlag 返回窗口是否已销毁（GTK destroy / Cocoa 退出）。
bool destroyedFlag();
void setDestroyedFlag(bool v);
#endif

// installD70Hook 挂进程内 WH_CALLWNDPROCRET 消息记录仪（白名单见实现处）；返回是否挂上。
bool installD70Hook();

// SetCrashNotice 设置「页面崩溃」的可见提示（空串 = 清除）。
// 🔴 页面已经死了 ⇒ 提示只能给在**窗口层**（标题栏），前端 toast 是收不到的。
void SetCrashNotice(const std::string& text);

}  // namespace webviewwin::detail

#pragma once
#include <cstddef>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif
// CefMainArgs：各平台构造方式不同。
#include "include/cef_app.h"
#include "include/cef_browser.h"
#include "include/cef_frame.h"

namespace webviewwin {
    // CefInit 初始化 CEF；args 为 CefMainArgs（Windows 传 hInst，Linux/mac 传 argc/argv）。
    // 返回 false 表示已有实例（已激活旧窗口），本进程应退出。
    bool CefInit(const CefMainArgs& args);
    void CefShutdown();
    void CefDoWork();
    // MainWindowHandle 主窗句柄：内置浏览器的原生窗口挂在它下面（见 web_browser_host.cpp）。
    CefWindowHandle MainWindowHandle();
    // MainBrowserHandle 主 CEF browser 句柄：内置浏览器要排在它之上（z 序）。
    CefWindowHandle MainBrowserHandle();
    // MainBrowserFrame 主 CEF browser 的主 frame：内置浏览器的事件要送回**主页面**的 JS。
    CefRefPtr<CefFrame> MainBrowserFrame();
    // PushMemGuard 把「渲染进程内存水位」事件推给主页面（前端据此主动降级）。
    void PushMemGuard(bool high, std::size_t rssMb);
#ifdef _WIN32
    // Open 创建承载 webview 的 Win32 子窗口；hInst 为实例句柄。
    void Open(HINSTANCE hInst);
    // RunMessagePump 跑 Windows 主消息循环；收到 WM_QUIT 或窗口已销毁时返回。memc 与 main_window 共用。
    void RunMessagePump();
    // SetWindowTitleProject 把主窗口标题设为「memoc — <项目名>」；project_name 为空时标题仅 "memoc"。
    // 窗口未创建则忽略；非 Windows 为 no-op。
    void SetWindowTitleProject(const std::wstring& project_name);
#else
    // Open 创建 CEF 原生（GTK/Cocoa）顶层窗口。
    void Open();
#endif
    // WindowDestroyed 判断主窗口是否已销毁。
    bool WindowDestroyed();
}

// window/window_tray.h —— 托盘图标（隐藏到托盘 / 双击托盘唤回主界面 / 右键菜单）
#pragma once
#ifdef _WIN32
#include <windows.h>
#endif

namespace webviewwin {

#ifdef _WIN32

// 装托盘图标（幂等）；owner = 主窗句柄（托盘回调消息回到它）。
// 返回 false = 装不上（窗口句柄无效 / 系统拒绝）。
bool InstallTray(HWND owner);

// 卸托盘图标（主窗销毁时调；没装过就是 no-op）。
void UninstallTray();

// 处理托盘回调消息（WndProc 里转发一行）；返回 true = 已处理（别再走 DefWindowProc）。
// 双击 ⇒ 唤回主界面；右键 ⇒ 弹「显示窗口 / 新建任务 / 退出」菜单。
bool HandleTrayMessage(UINT msg, WPARAM wp, LPARAM lp);

// 处理托盘右键菜单命令（WndProc 的 WM_COMMAND 分支转发）；返回 true = 已处理。
bool HandleTrayCommand(WPARAM wp, LPARAM lp);

// 隐藏主窗到托盘：确保托盘图标在位 + 隐藏窗口（**不销毁** ⇒ 进程继续跑）。
void HideToTray(HWND owner);

// 接上 midware 的「隐藏到托盘」命令 sink（窗口启动时调一次）。
void WireTraySinks();

#endif  // _WIN32

}  // namespace webviewwin

// midware/desktop_shell.h —— 桌面外壳（窗口层）与 midware 之间的薄接缝
#pragma once

#include <functional>
#include <string>

namespace midware {

// 窗口层注册"把标题设为 memoc — <项目名>"的实现；project_name 为空 = 只显示 "memoc"。
// 只允许注册一次（后注册覆盖前注册，幂等）。
void SetWindowTitleSink(std::function<void(const std::string& utf8_project_name)> f);
// 把「当前项目名」的变化通知窗口层（未注册 sink 时 no-op）。RPC set_window_project_title 调它。
void NotifyWindowProjectTitle(const std::string& utf8_project_name);

// 窗口层注册窗口控制回调（最小化 / 最大化 / 关闭 / 开始拖动），4 条 RPC 转发到这里；
// 未注册时命令返回 ok:false + reason=not_implemented。start_drag 为一次性调用：
// x、y 为按下点屏幕坐标（0,0 回落 GetCursorPos），进入系统 SC_MOVE 模态循环。
void SetWindowControlSinks(
    std::function<void()> on_minimize,
    std::function<void()> on_maximize_or_restore,
    std::function<void()> on_close,
    std::function<void(int x, int y)> on_start_drag);

// 触发入口 —— bridge_dispatch.cpp 的 4 条 RPC 调这里。
//   未注册 sink 时函数返回 false，调用方应当返 ok:false + reason=not_implemented。
bool NotifyWindowMinimize();
bool NotifyWindowMaximizeOrRestore();
bool NotifyWindowClose();
bool NotifyWindowStartDrag(int x, int y);

// 窗口层注册「隐藏到托盘」的回调（单独一条，不塞进上面的四合一 —— 免得改既有签名）。
// 未注册时命令返回 ok:false + reason=not_implemented。
void SetWindowHideToTraySink(std::function<void()> f);
// 通知窗口层把主窗隐藏到托盘（未注册 sink 时返回 false）。
bool NotifyWindowHideToTray();

// 窗口层注册「按窗口圆角偏好重设圆角」的回调（mode = "round" / "square"）。
// 窗口层注册一次；之后每次 base_config 的 ui.window_corner 变更都由 NotifyWindowCorner 热应用
// （DWM 属性，改完立刻见效，不需要重启）。
void SetWindowCornerSink(std::function<void(const std::string& utf8_mode)> f);
// 通知窗口层切换圆角（未注册 sink 时 no-op）。
void NotifyWindowCorner(const std::string& utf8_mode);

// ---- 桌面端启动任务 ----
// 起后台线程跑桌面端启动收尾（保留期 sweep），不阻塞启动。
// 幂等；返回 false = 已启动过（本次未再起线程）。
bool StartDesktopStartupTasks();

} // namespace midware

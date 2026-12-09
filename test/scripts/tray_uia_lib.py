# -*- coding: utf-8 -*-
"""tray_uia_lib.py —— 用 UI Automation 找到并**真实点击**系统托盘里的图标。

为什么需要它：托盘图标在 Windows 11 上默认落在「^ 显示隐藏的图标」溢出面板里，
可见通知区只有系统图标 ⇒ 只看任务栏截图/只发模拟消息，都证明不了「用户真点得到」。

本模块只做三件事：
  list_icons()   列出通知区（可见区 + 溢出面板）里的图标按钮 [(name, x, y, w, h, src)]
  open_overflow() 点开「显示隐藏的图标」溢出面板
  click_icon()   在真实坐标上发真实鼠标事件（左键 / 右键 / 双击）

底层是 PowerShell + UIAutomationClient（Windows 自带 .NET 组件，不引第三方依赖）。
"""
import ctypes
import ctypes.wintypes as wt
import os
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PS1 = os.path.join(ROOT, "test", "scripts", "tray_uia_probe.ps1")
u32 = ctypes.windll.user32


class TrayIcon(object):
    """通知区里的一个图标按钮。"""

    def __init__(self, name, x, y, w, h, src):
        self.name = name
        self.x, self.y, self.w, self.h = x, y, w, h
        self.src = src

    @property
    def center(self):
        return (self.x + self.w // 2, self.y + self.h // 2)

    def __repr__(self):
        return "TrayIcon(%r,%d,%d,%d,%d,%s)" % (self.name, self.x, self.y, self.w, self.h, self.src)


def _run(args, timeout=40):
    """跑一次探测脚本，返回解析后的行列表；失败时抛异常（不许静默当空）。"""
    if not os.path.exists(PS1):
        raise RuntimeError("UIA 探测脚本缺失: %s" % PS1)
    fd, out = tempfile.mkstemp(prefix="tray_uia_", suffix=".txt")
    os.close(fd)
    try:
        # PS 约定：$args[0]=子命令，$args[1]=输出文件 ⇒ 输出文件插在子命令之后。
        cmd = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", PS1]
        cmd += args[:1] + [out] + args[1:]
        r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8",
                           errors="replace", timeout=timeout)
        if r.returncode != 0:
            raise RuntimeError("UIA 探测失败 rc=%s err=%s" % (r.returncode, (r.stderr or "")[:400]))
        with open(out, encoding="utf-8") as f:
            raw = f.read()
    finally:
        try:
            os.remove(out)
        except OSError:
            pass
    return raw.splitlines()


def _icons_from(lines):
    icons = []
    for ln in lines:
        parts = ln.split("|")
        if parts[0] != "ICON" or len(parts) < 7:
            continue
        try:
            icons.append(TrayIcon(parts[1], int(parts[2]), int(parts[3]),
                                  int(parts[4]), int(parts[5]), parts[6]))
        except ValueError:
            continue
    return icons


def list_icons():
    """列出通知区（可见区 + 已打开的溢出面板）里的图标按钮。"""
    return _icons_from(_run(["list"]))


def open_overflow():
    """点开「显示隐藏的图标」溢出面板并返回面板里的图标列表。"""
    lines = _run(["open"])
    if any(ln.startswith("NOCHEVRON") for ln in lines):
        raise RuntimeError("找不到「显示隐藏的图标」按钮（任务栏结构不认识）")
    return _icons_from(lines)


def click_icon(x, y, mode="left", settle=2.0, attempts=2):
    """在真实坐标上点真实托盘图标（返回 True = 已发出点击）。

    🔴 两条实测硬约束（不遵守就必然点到空气）：
       ① 溢出面板**刚被打开**时，第一次点图标会被面板自己吞掉 ⇒ 必须等它稳定（约 2s）再点；
       ② 点击必须由**本进程**发（ctypes），不能新起 PowerShell ⇒ 新进程会抢前台焦点，
          溢出面板随即失焦自己关掉 ⇒ 点落到桌面。
    """
    open_overflow()
    time.sleep(settle)
    for _ in range(max(attempts, 1)):
        _mouse_click(x, y, mode)
        time.sleep(1.2)
    return True


def _mouse_click(x, y, mode):
    """真实鼠标事件（不新建进程 ⇒ 不会抢前台焦点）。"""
    u32.SetCursorPos(int(x), int(y))
    time.sleep(0.25)
    if mode == "right":
        u32.mouse_event(0x08, 0, 0, 0, 0)
        time.sleep(0.1)
        u32.mouse_event(0x10, 0, 0, 0, 0)
    elif mode == "double":
        u32.mouse_event(0x02, 0, 0, 0, 0)
        u32.mouse_event(0x04, 0, 0, 0, 0)
        time.sleep(0.1)
        u32.mouse_event(0x02, 0, 0, 0, 0)
        u32.mouse_event(0x04, 0, 0, 0, 0)
    else:
        u32.mouse_event(0x02, 0, 0, 0, 0)
        time.sleep(0.1)
        u32.mouse_event(0x04, 0, 0, 0, 0)


def find_icon(icons, name):
    """按名字找图标（同名多个时取第一个）。"""
    for ic in icons:
        if ic.name == name:
            return ic
    return None


def wait_for_icon(name, timeout=12.0, opener=None):
    """等某个图标出现在通知区（先开溢出面板再等）。"""
    deadline = time.time() + timeout
    while time.time() < deadline:
        icons = list_icons()
        hit = find_icon(icons, name)
        if hit:
            return hit
        if opener:
            try:
                opener()
            except Exception:
                pass
        time.sleep(0.6)
    return None


if __name__ == "__main__":
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    print("visible: %r" % (list_icons(),))
    print("overflow: %r" % (open_overflow(),))

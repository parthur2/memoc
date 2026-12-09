# -*- coding: utf-8 -*-
"""verify_window_maximize.py —— 桌面窗口「最大化铺满工作区」+「标题区双击切最大化」闸门。

验什么（真 Win32 真鼠标输入，不是模拟调用）：
  ① 最大化后窗口**正好铺满工作区**：不溢出边框厚度、任务栏不被盖住。
     旧行为：WS_POPUP|WS_THICKFRAME + WM_NCCALCSIZE→0 ⇒ 系统按「带边框窗口」算 maximized rect
     ⇒ 实测 1920x1080 屏上最大化成 1934x1094（四周各溢出 7px）且盖住任务栏。
  ② CEF 子窗跟着客户区铺满（内容不会留在旧尺寸）。
  ③ 还原回原尺寸。
  ④ 标题区**真·双击** ⇒ 切最大化；再双击 ⇒ 还原。
     旧行为：第一次按下就进系统 SC_MOVE 模态循环，mouseup 被它吃掉 ⇒ 页面收不到 click/dblclick
     ⇒ 前端判不了双击（实测 DOM 事件序列只有 2 条 mousedown）⇒ 现在改在原生侧判。
  ⑤ **单击**标题区**不**触发最大化（双击判定不误伤）。
  ⑥ 前端按钮那条路（max_window sink = ShowWindow(SW_MAXIMIZE)）同样铺满工作区。

跑法：python test/scripts/verify_window_maximize.py
"""
import asyncio
import ctypes
import ctypes.wintypes as wt
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sandbox_lib  # noqa: E402
from gui_long_cdp import launch_app  # noqa: E402

try:
    sys.stdout.reconfigure(errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
REL = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_winmax")
CDP_PORT = 9357
FAILS = []

u32 = ctypes.windll.user32
u32.MonitorFromWindow.restype = wt.HMONITOR
u32.GetMonitorInfoW.argtypes = [wt.HMONITOR, ctypes.c_void_p]

MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004


class MONITORINFO(ctypes.Structure):
    _fields_ = [("cbSize", wt.DWORD), ("rcMonitor", wt.RECT),
                ("rcWork", wt.RECT), ("dwFlags", wt.DWORD)]


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", wt.LONG), ("dy", wt.LONG), ("dwData", wt.DWORD),
                ("dwFlags", wt.DWORD), ("time", wt.DWORD),
                ("dwExtraInfo", ctypes.POINTER(wt.ULONG))]


class INPUT(ctypes.Structure):
    class _U(ctypes.Union):
        _fields_ = [("mi", MOUSEINPUT)]
    _anonymous_ = ("u",)
    _fields_ = [("type", wt.DWORD), ("u", _U)]


def ok(name, cond, detail=""):
    print("%s  %s%s" % ("PASS" if cond else "FAIL", name, ("  [" + detail + "]") if detail else ""))
    if not cond:
        FAILS.append(name)


def win_rect(h):
    r = wt.RECT()
    u32.GetWindowRect(h, ctypes.byref(r))
    return (r.left, r.top, r.right, r.bottom)


def client_rect(h):
    r = wt.RECT()
    u32.GetClientRect(h, ctypes.byref(r))
    return (0, 0, r.right, r.bottom)


def work_area(h):
    """窗口所在显示器的工作区（去掉任务栏的那块）。"""
    mon = u32.MonitorFromWindow(h, 2)
    mi = MONITORINFO()
    mi.cbSize = ctypes.sizeof(mi)
    if not u32.GetMonitorInfoW(mon, ctypes.byref(mi)):
        return None
    return (mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom)


def find_window_of_pid(pid, cls="ProcCefWnd"):
    """按类名 + 归属 PID 找顶层窗（用户的正式实例同进程名 ⇒ 必须按 PID 认领）。"""
    found = []
    WNDENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, wt.HWND, wt.LPARAM)

    def cb(h, _l):
        buf = ctypes.create_unicode_buffer(256)
        u32.GetClassNameW(h, buf, 256)
        if buf.value == cls:
            owner = wt.DWORD()
            u32.GetWindowThreadProcessId(h, ctypes.byref(owner))
            if owner.value == pid:
                found.append(h)
        return True

    u32.EnumWindows(WNDENUMPROC(cb), 0)
    return found[0] if found else None


def find_child(h, cls):
    found = []
    WNDENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, wt.HWND, wt.LPARAM)

    def cb(c, _l):
        buf = ctypes.create_unicode_buffer(256)
        u32.GetClassNameW(c, buf, 256)
        if buf.value == cls:
            found.append(c)
        return True

    u32.EnumChildWindows(h, WNDENUMPROC(cb), 0)
    return found[0] if found else None


def click(x, y, gap=0.05):
    """真·鼠标点击（SendInput 注入 down/up）。"""
    u32.SetCursorPos(int(x), int(y))
    time.sleep(0.04)
    for flags in (MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP):
        inp = INPUT()
        inp.type = 0
        inp.mi = MOUSEINPUT(0, 0, 0, flags, 0, None)
        u32.SendInput(1, ctypes.byref(inp), ctypes.sizeof(INPUT))
        time.sleep(gap)


def double_click(x, y):
    """真·双击（两次 down/up，间隔短于系统双击时间）。"""
    u32.SetCursorPos(int(x), int(y))
    time.sleep(0.04)
    for _ in range(2):
        for flags in (MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP):
            inp = INPUT()
            inp.type = 0
            inp.mi = MOUSEINPUT(0, 0, 0, flags, 0, None)
            u32.SendInput(1, ctypes.byref(inp), ctypes.sizeof(INPUT))
            time.sleep(0.03)
        time.sleep(0.03)


async def appbar_point(hwnd, cdp):
    """AppBar 左端（logo 中心）的屏幕坐标 —— 双击落点。

    口径 = 客户区坐标 (24, 22)：.z-appbar 左内边距 12px + .z-logo 宽 24px ⇒ 落点必在 logo 上
    （logo 不是 data-no-drag ⇒ mousedown 会冒泡到 AppBar 根 ⇒ 触发 start_drag）。
    """
    try:
        rect = await cdp.ev("(()=>{const b=document.querySelector('.z-appbar');"
                            "if(!b)return null;const r=b.getBoundingClientRect();"
                            "return JSON.stringify({left:r.left,top:r.top,h:r.height});})()")
    except Exception:
        rect = None
    if not rect:
        return None
    import json as _json
    r = _json.loads(rect)
    if r["h"] < 30:
        return None
    pt = wt.POINT(int(r["left"]) + 24, int(r["top"]) + int(r["h"] / 2))
    if not u32.ClientToScreen(hwnd, ctypes.byref(pt)):
        return None
    return (pt.x, pt.y)


async def run():
    if not os.path.exists(os.path.join(REL, "memoc.exe")):
        print("FAIL  交付 exe 不存在：%s（先跑 scripts\\buildall.bat）" % os.path.join(REL, "memoc.exe"))
        return 1
    sandbox_lib.make_sandbox(REL, SBX, CDP_PORT)
    exe = os.path.join(SBX, "memoc.exe")
    proc, cdp = await launch_app(exe, SBX, CDP_PORT)
    print("[memoc] 沙箱 pid=%d（%s，CDP %d）" % (proc.pid, SBX, CDP_PORT))
    try:
        hwnd = None
        for _ in range(60):
            time.sleep(0.25)
            hwnd = find_window_of_pid(proc.pid)
            if hwnd:
                break
        if not hwnd:
            print("FAIL  没找到本实例的 ProcCefWnd 窗口")
            return 1
        time.sleep(3.0)

        wa = work_area(hwnd)
        origin = win_rect(hwnd)
        ok("A1 初始窗口未最大化", not u32.IsZoomed(hwnd),
           "rect=%s" % (origin,))
        ok("A2 取到显示器工作区", wa is not None, "work=%s" % (wa,))

        # ---- 前端按钮那条路（max_window sink = ShowWindow(SW_MAXIMIZE)）----
        u32.ShowWindow(hwnd, 3)
        time.sleep(1.2)
        wr = win_rect(hwnd)
        ok("B1 最大化后 IsZoomed", bool(u32.IsZoomed(hwnd)), "rect=%s" % (wr,))
        ok("B2 最大化正好铺满工作区（不溢出、不盖任务栏）", wa is not None and
           abs(wr[0] - wa[0]) <= 1 and abs(wr[1] - wa[1]) <= 1 and
           abs(wr[2] - wa[2]) <= 1 and abs(wr[3] - wa[3]) <= 1,
           "win=%s work=%s" % (wr, wa))
        cr = client_rect(hwnd)
        kid = find_child(hwnd, "Chrome_WidgetWin_1")
        kr = win_rect(kid) if kid else None
        ok("B3 客户区 = 窗口（无边框自绘）", cr[2] == wr[2] - wr[0] and cr[3] == wr[3] - wr[1],
           "client=%s win=%s" % (cr, wr))
        ok("B4 CEF 子窗铺满客户区（内容不留在旧尺寸）", kr is not None and
           (kr[2] - kr[0]) == cr[2] and (kr[3] - kr[1]) == cr[3],
           "cef=%s client=%s" % (kr, cr))

        u32.ShowWindow(hwnd, 9)
        time.sleep(1.0)
        ok("B5 还原回原尺寸", win_rect(hwnd) == origin,
           "now=%s origin=%s" % (win_rect(hwnd), origin))

        # ---- 标题区双击（真输入）----
        pt = await appbar_point(hwnd, cdp)
        if not pt:
            print("FAIL  拿不到 AppBar 落点（页面没起来？）")
            return 1
        print("[probe] AppBar 落点 = %s" % (pt,))
        click(pt[0], pt[1])
        time.sleep(0.9)
        ok("C1 单击标题区不触发最大化", not u32.IsZoomed(hwnd),
           "zoomed=%s" % bool(u32.IsZoomed(hwnd)))
        time.sleep(0.9)
        double_click(pt[0], pt[1])
        time.sleep(1.2)
        wr2 = win_rect(hwnd)
        ok("C2 双击标题区切最大化", bool(u32.IsZoomed(hwnd)), "rect=%s" % (wr2,))
        ok("C3 双击最大化后同样铺满工作区", wa is not None and
           abs(wr2[0] - wa[0]) <= 1 and abs(wr2[1] - wa[1]) <= 1 and
           abs(wr2[2] - wa[2]) <= 1 and abs(wr2[3] - wa[3]) <= 1,
           "win=%s work=%s" % (wr2, wa))

        pt2 = await appbar_point(hwnd, cdp)
        if pt2:
            double_click(pt2[0], pt2[1])
            time.sleep(1.2)
            ok("C4 再双击还原", not u32.IsZoomed(hwnd), "rect=%s" % (win_rect(hwnd),))
        else:
            ok("C4 再双击还原", False, "拿不到最大化后的落点")
        return 0
    finally:
        try:
            proc.terminate()
            proc.wait(timeout=5)
        except Exception:
            pass
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)


def main():
    print("=== verify_window_maximize（最大化铺满工作区 + 标题区双击）===")
    rc = asyncio.run(run())
    print("")
    if FAILS:
        print("== 窗口闸门：FAIL %d 项 ==" % len(FAILS))
        for f in FAILS:
            print("   - %s" % f)
        return 1
    print("== 窗口闸门：全部 PASS ==")
    return rc


if __name__ == "__main__":
    sys.exit(main())

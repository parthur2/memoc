# -*- coding: utf-8 -*-
"""verify_window_tray.py —— 「隐藏到托盘」+「托盘右键菜单」+「点托盘图标唤回界面」真机闸门。

验什么（真 Win32 真窗口 + 真 UI 按钮点击 + **真鼠标点托盘图标** + 真弹出菜单，不是模拟调用）：
  ① 「隐藏到托盘」按钮那条命令（hide_window）⇒ 回包 ok=true 且 action=hide_to_tray；
  ② 主窗**被隐藏**（IsWindowVisible=0），但**进程还活着**（隐藏 ≠ 退出）；
  ③ 点**真实 UI 按钮**「隐藏到托盘」同样生效（前端按钮 → bridge → C++ sink 全链）；
  ④ **真左键点托盘图标** ⇒ 主窗被唤回（UIA 在通知区/溢出面板里定位图标 + 真鼠标事件）；
  ⑤ **真右键点托盘图标** ⇒ 弹出菜单，菜单里逐字是「显示窗口 / 新建任务 / 退出」三项（真读菜单句柄）；
  ⑥ **回调契约**：shell 回调里 wParam = 托盘项 id、lParam = 鼠标消息 ⇒ 双向都验
     （消息放 lParam 必须生效；放 wParam 必须不生效 —— 防老 bug 复现）；
  ⑦ 菜单「显示窗口」⇒ 主窗重新可见；
  ⑧ 菜单「新建任务」⇒ 主窗重新可见 **且前端真的开了一条草稿任务并切过去**
     （判据 = Composer 的「本次任务归属的项目」下拉出现 = 草稿会话的项目选择态）；
  ⑨ 菜单「退出」⇒ 窗口销毁 + 进程退出；
  ⑩ **关闭按钮逻辑不变**：点**真实 UI 按钮**「关闭」⇒ 窗口被销毁 + 进程退出。

跑法：python test/scripts/verify_window_tray.py
"""
import asyncio
import ctypes
import ctypes.wintypes as wt
import json
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sandbox_lib  # noqa: E402
import tray_uia_lib  # noqa: E402
from gui_long_cdp import launch_app  # noqa: E402

try:
    sys.stdout.reconfigure(errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
REL = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_win_tray")
# 🔴 本闸门独占端口（9357=window_maximize / 9397-9403 已被别的闸门占）。
CDP_PORT = 9404
FAILS = []
PASSES = []

u32 = ctypes.windll.user32
WM_APP = 0x8000
WM_LBUTTONUP = 0x0202
WM_LBUTTONDBLCLK = 0x0203
WM_RBUTTONUP = 0x0205
WM_COMMAND = 0x0111
WM_CANCELMODE = 0x001F
WM_NULL = 0x0000
MN_GETHMENU = 0x1E1
MF_BYPOSITION = 0x400
SMTO_ABORTIFHUNG = 0x0002
# 托盘图标在系统里的名字（tooltip）—— 通知区里按它认出「哪个图标是 memoc 的」。
TRAY_ICON_NAME = "memoc"

u32.GetMenuItemCount.argtypes = [wt.HMENU]
u32.GetMenuItemCount.restype = ctypes.c_int
u32.GetMenuStringW.argtypes = [wt.HMENU, ctypes.c_uint, wt.LPWSTR, ctypes.c_int, ctypes.c_uint]
u32.GetMenuStringW.restype = ctypes.c_int
u32.GetMenuItemID.argtypes = [wt.HMENU, ctypes.c_int]
u32.GetMenuItemID.restype = wt.UINT
u32.SendMessageTimeoutW.argtypes = [wt.HWND, ctypes.c_uint, ctypes.c_size_t, ctypes.c_size_t,
                                   ctypes.c_uint, ctypes.c_uint, ctypes.POINTER(ctypes.c_size_t)]
u32.SendMessageTimeoutW.restype = ctypes.c_long


def ok(name, cond, detail=""):
    print("%s  %s%s" % ("PASS" if cond else "FAIL", name, ("  [" + detail + "]") if detail else ""))
    if cond:
        PASSES.append(name)
    else:
        FAILS.append(name)


def tray_callback_msg():
    """托盘回调消息号：从实现源码里读（与 kTrayCallbackMsg 同源，防两边漂移）。"""
    src = open(os.path.join(ROOT, "src", "window", "window_tray.cpp"), encoding="utf-8").read()
    m = re.search(r"WM_APP\s*\+\s*(\d+)", src)
    return WM_APP + int(m.group(1)) if m else None


def tray_item_id():
    """托盘项 id：shell 回调里 wParam 就是它（从实现源码读，防两边漂移）。"""
    src = open(os.path.join(ROOT, "src", "window", "window_tray.cpp"), encoding="utf-8").read()
    m = re.search(r"kTrayItemId\s*=\s*(\d+)", src)
    return int(m.group(1)) if m else None


def post_tray_click(hwnd, msg, mouse_msg):
    """按 **shell 真实约定** 投递托盘回调：wParam = 托盘项 id，lParam = 鼠标消息。

    🔴 历史事故（2026-11-04 实锤）：老闸门把鼠标消息塞进 wParam（PostMessage 第 3 参），
       而实现当时也恰好读 wParam ⇒ 双方一起错 ⇒ 闸门恒绿、真实点击全部失效。
       shell 从不把鼠标消息放 wParam（那里是托盘项 id）⇒ 这里必须严格按约定发，
       否则测的根本不是真实路径。
    """
    u32.PostMessageW(hwnd, msg, tray_item_id() or 1, mouse_msg)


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


def find_top_window_by_class(cls):
    """按类名找任意顶层窗（弹出菜单窗的类名是 #32768）。"""
    found = []
    WNDENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, wt.HWND, wt.LPARAM)

    def cb(h, _l):
        buf = ctypes.create_unicode_buffer(256)
        u32.GetClassNameW(h, buf, 256)
        if buf.value == cls:
            found.append(h)
        return True

    u32.EnumWindows(WNDENUMPROC(cb), 0)
    return found[0] if found else None


def read_popup_menu(owner, timeout=4.0):
    """等弹出菜单窗（#32768）出现 ⇒ 读回它的菜单项 [(位置, 命令 id, 文本)]。

    🔴 真读菜单句柄（MN_GETHMENU）⇒ 断言的是**真菜单内容**，不是源码字符串。
    🔴 关菜单必须给**属主窗**发 WM_CANCELMODE：只给菜单窗发，菜单窗虽然消失了，
       但 TrackPopupMenu 的模态循环不退出 ⇒ app 的 UI 线程卡在模态循环里（整个 app 变砖）。
    """
    deadline = time.time() + timeout
    mwnd = None
    while time.time() < deadline:
        mwnd = find_top_window_by_class("#32768")
        if mwnd:
            break
        time.sleep(0.1)
    if not mwnd:
        return None
    hmenu = wt.HMENU()
    res = ctypes.c_size_t(0)
    got = u32.SendMessageTimeoutW(mwnd, MN_GETHMENU, 0, 0, SMTO_ABORTIFHUNG, 2000,
                                   ctypes.byref(res))
    hmenu = res.value if got else 0
    items = []
    if hmenu:
        n = u32.GetMenuItemCount(hmenu)
        for i in range(n):
            buf = ctypes.create_unicode_buffer(256)
            u32.GetMenuStringW(hmenu, i, buf, 256, MF_BYPOSITION)
            items.append((i, u32.GetMenuItemID(hmenu, i), buf.value))
    u32.PostMessageW(owner, WM_CANCELMODE, 0, 0)
    for _ in range(40):
        time.sleep(0.05)
        if not find_top_window_by_class("#32768"):
            break
    return items


async def app_responsive(cdp):
    """app 是否还响应（菜单的模态循环退出 ⇒ UI 线程没卡住）。"""
    try:
        return await cdp.ev("1+1") == 2
    except Exception:
        return False


async def bridge(cdp, cmd, req, timeout=20.0):
    """经 CDP 发一条**全局**桥命令，等它的回包（回包带 reqId）。

    🔴 CDP 断开不抛出去：发「关窗」这类会终止进程的命令时，回包可能随进程一起消失，
    那是预期行为（由「窗口是否销毁/进程是否退出」判定成败），不是闸门错误。
    """
    js = """(() => {
        if (!window.__origOnCppResult) window.__origOnCppResult = window.onCppResult;
        const orig = window.__origOnCppResult;
        window.__probe = null;
        window.onCppResult = function(res) {
          if (res && String(res.reqId) === '%(req)d') window.__probe = res;
          return orig.apply(this, arguments);
        };
        window.cppBridge('%(cmd)s', JSON.stringify({}), '', '%(req)d', '__global__');
        return 'sent';
    })()""" % {"req": req, "cmd": cmd}
    try:
        await cdp.ev(js)
    except Exception:
        return None
    deadline = time.time() + timeout
    while time.time() < deadline:
        await asyncio.sleep(0.2)
        try:
            raw = await cdp.ev(
                "(() => { const p = window.__probe; return p ? JSON.stringify(p) : null; })()")
        except Exception:
            return None
        if raw:
            return json.loads(raw)
    return None


async def click_ui(cdp, label):
    """点**真实 UI 按钮**（按 aria-label 找）—— 走前端按钮 → bridge → C++ sink 全链。

    关窗时进程会退出、CDP 随之断开 ⇒ 回包异常属预期，返回 'socket-dead' 交由调用方判断。
    """
    js = ("(() => { const b = document.querySelector('[aria-label=\"%s\"]');"
          " if (!b) return 'no-btn'; b.click(); return 'clicked'; })()") % label
    try:
        return await cdp.ev(js)
    except Exception:
        return "socket-dead"


async def draft_task_visible(cdp):
    """草稿任务是否已打开（= Composer 的「本次任务归属的项目」下拉出现）。

    口径：草稿会话（未绑定项目）显示**可下拉**的项目选择器（aria-label 以
    「本次任务归属的项目」开头）；已绑定项目只显示只读 chip（aria-label 以「项目权限」开头）。
    """
    js = ("(() => { const sel = document.querySelector('[aria-label^=\"本次任务归属的项目\"]');"
          " const ro = document.querySelector('[aria-label^=\"项目权限\"]');"
          " return JSON.stringify({draft: !!sel, readonly: !!ro}); })()")
    try:
        raw = await cdp.ev(js)
    except Exception:
        return None
    return json.loads(raw) if raw else None


def tray_cmd_id(items, text):
    """从真菜单里按文案取命令 id（不写死 id ⇒ 菜单改了文案就抓不到）。"""
    for _pos, mid, label in items or []:
        if label == text:
            return mid
    return None


async def run():
    if not os.path.exists(os.path.join(REL, "memoc.exe")):
        print("FAIL  交付 exe 不存在：%s（先跑 scripts\\build.ps1）" % os.path.join(REL, "memoc.exe"))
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
        ok("A1 主窗初始可见", bool(u32.IsWindowVisible(hwnd)))

        # ---- 基线：先记下通知区里已有的托盘图标（Windows 11 上新图标落在溢出面板）----
        base_icons = []
        try:
            base_icons = tray_uia_lib.open_overflow()
            ok("A2 UIA 能枚举通知区（含溢出面板）里的图标", bool(base_icons),
               "count=%d" % len(base_icons))
        except Exception as ex:  # noqa: BLE001
            ok("A2 UIA 能枚举通知区（含溢出面板）里的图标", False, repr(ex))

        # ---- ① 隐藏到托盘（命令链路 + 回包口径）----
        res = await bridge(cdp, "hide_window", 7101)
        ok("B1 hide_window 回包 ok=true", bool(res and res.get("ok") is True), repr(res))
        ok("B2 回包标的是 hide_to_tray",
           bool(res and res.get("action") == "hide_to_tray"), repr(res))
        time.sleep(1.2)
        ok("B3 主窗已隐藏（IsWindowVisible=0）", not u32.IsWindowVisible(hwnd))
        ok("B4 进程还活着（隐藏 ≠ 退出）", proc.poll() is None, "rc=%s" % proc.poll())

        # ---- D 真实点击托盘图标（UIA 定位 + 真鼠标事件）----
        # 🔴 Windows 11 把第三方托盘图标放进「^ 显示隐藏的图标」溢出面板 ⇒ 必须开面板才找得到。
        after_icons = []
        try:
            after_icons = tray_uia_lib.open_overflow()
        except Exception as ex:  # noqa: BLE001
            ok("D0 隐藏后能在通知区找到托盘图标", False, repr(ex))
        cands = [i for i in after_icons if i.name == TRAY_ICON_NAME]
        base_memoc = {(i.x, i.y) for i in base_icons if i.name == TRAY_ICON_NAME}
        fresh = [i for i in cands if (i.x, i.y) not in base_memoc]
        ok("D0 隐藏后能在通知区找到托盘图标", bool(cands),
           "全部=%d 新增=%d" % (len(cands), len(fresh)))

        # 真左键 ⇒ 主窗被唤回（用户视角：点托盘图标能唤回窗口）
        target = None
        click_err = ""
        for cand in (fresh or cands)[::-1]:
            for _round in range(2):
                u32.ShowWindow(hwnd, 0)
                time.sleep(0.5)
                try:
                    tray_uia_lib.click_icon(cand.center[0], cand.center[1], "left", attempts=1)
                except Exception as ex:  # noqa: BLE001
                    click_err = repr(ex)
                    break
                if u32.IsWindowVisible(hwnd):
                    target = cand
                    break
            if target is not None:
                break
        ok("D1 真左键托盘图标 ⇒ 主窗被唤回", target is not None,
           click_err or ("试了 %d 个候选" % len(fresh or cands)))

        # 真右键 ⇒ 菜单弹出来（真读菜单句柄）
        items = None
        menu_err = ""
        if target is not None:
            u32.ShowWindow(hwnd, 0)
            time.sleep(0.6)
            try:
                # 🔴 只点一次：连点两次会点中已经弹出的菜单项（菜单就自己关掉了）。
                tray_uia_lib.click_icon(target.center[0], target.center[1], "right", attempts=1)
                items = read_popup_menu(hwnd)
            except Exception as ex:  # noqa: BLE001
                menu_err = repr(ex)
            ok("D2 真右键托盘图标 ⇒ 弹出菜单", items is not None, menu_err or repr(items))
            if items:
                labels = [t for _p, _m, t in items if t]
                ok("D3 真右键菜单含「显示窗口 / 新建任务 / 退出」",
                   labels == ["显示窗口", "新建任务", "退出"], repr(labels))
            else:
                ok("D3 真右键菜单含「显示窗口 / 新建任务 / 退出」", False, "没读到菜单")

        # ---- ③ 真实 UI 按钮同样生效（前端 → bridge → C++ sink 全链）----
        clicked = await click_ui(cdp, "隐藏到托盘")
        ok("C1 真实 UI「隐藏到托盘」按钮点得到", clicked == "clicked", str(clicked))
        time.sleep(1.0)
        ok("C2 点按钮后主窗仍是隐藏态", not u32.IsWindowVisible(hwnd))
        ok("C3 点按钮后进程仍活着", proc.poll() is None, "rc=%s" % proc.poll())

        # ---- ④ 双击托盘图标 ⇒ 唤回界面（按 shell 约定：wParam=项 id，lParam=鼠标消息）----
        msg = tray_callback_msg()
        ok("D0 托盘回调消息号读得到", msg is not None, str(msg))
        if msg:
            post_tray_click(hwnd, msg, WM_LBUTTONDBLCLK)
            time.sleep(1.2)
            ok("D1 双击托盘图标后主窗重新可见", bool(u32.IsWindowVisible(hwnd)))
            # 反向契约：鼠标消息放 wParam（shell 从不这么发）⇒ 不得触发任何动作。
            u32.ShowWindow(hwnd, 0)
            time.sleep(0.6)
            u32.PostMessageW(hwnd, msg, WM_LBUTTONDBLCLK, 0)
            time.sleep(1.0)
            ok("D4 鼠标消息放错位置（wParam）时不得唤回（防老 bug 复现）",
               not u32.IsWindowVisible(hwnd))

        # ---- ⑤ 右键托盘 ⇒ 弹出菜单（真读菜单句柄）----
        items = None
        if msg:
            post_tray_click(hwnd, msg, WM_RBUTTONUP)
            items = read_popup_menu(hwnd)
            ok("E1 右键托盘弹出菜单（#32768 菜单窗出现）", items is not None, repr(items))
        if items:
            labels = [t for _p, _m, t in items if t]
            ok("E2 菜单有「显示窗口 / 新建任务 / 退出」三项",
               labels == ["显示窗口", "新建任务", "退出"], repr(labels))
            ok("E3 「新建任务」与「退出」是独立命令 id",
               len({m for _p, m, t in items if t}) == 3, repr(items))
        else:
            ok("E2 菜单有「显示窗口 / 新建任务 / 退出」三项", False, "没读到菜单")
            ok("E3 「新建任务」与「退出」是独立命令 id", False, "没读到菜单")
        ok("E4 菜单关掉后 app 仍响应（模态循环已退出）", await app_responsive(cdp))

        # ---- ⑥ 菜单「显示窗口」⇒ 唤回（先把窗口藏起来，否则「可见」是假阳性）----
        cmd_show = tray_cmd_id(items, "显示窗口")
        ok("F0 菜单里有「显示窗口」项", cmd_show is not None, str(cmd_show))
        if cmd_show:
            u32.ShowWindow(hwnd, 0)
            time.sleep(0.8)
            ok("F1 前置：窗口已藏起来", not u32.IsWindowVisible(hwnd))
            u32.PostMessageW(hwnd, WM_COMMAND, cmd_show, 0)
            time.sleep(1.2)
            ok("F2 「显示窗口」后主窗重新可见", bool(u32.IsWindowVisible(hwnd)))

        # ---- ⑦ 菜单「新建任务」⇒ 唤回 + 前端真的开了一条草稿任务 ----
        cmd_new = tray_cmd_id(items, "新建任务")
        ok("G0 菜单里有「新建任务」项", cmd_new is not None, str(cmd_new))
        if cmd_new:
            u32.ShowWindow(hwnd, 0)
            time.sleep(0.6)
            u32.PostMessageW(hwnd, WM_COMMAND, cmd_new, 0)
            time.sleep(1.5)
            ok("G1 「新建任务」后主窗重新可见", bool(u32.IsWindowVisible(hwnd)))
            st = await draft_task_visible(cdp)
            ok("G2 前端切到了新任务（草稿的项目下拉出现）",
               bool(st and st.get("draft")), repr(st))
            ok("G3 已绑定项目的只读 chip 不在（确实切走了）",
               bool(st and not st.get("readonly")), repr(st))
    finally:
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
    return 1 if FAILS else 0


async def run_exit_and_close():
    """两个「会终止进程」的出口各起一个实例：菜单「退出」+ 真实 UI「关闭」按钮。"""
    sandbox_lib.make_sandbox(REL, SBX, CDP_PORT)
    proc, cdp = await launch_app(os.path.join(SBX, "memoc.exe"), SBX, CDP_PORT)
    print("[memoc] 第二实例 pid=%d（验「退出」菜单项）" % proc.pid)
    try:
        hwnd = None
        for _ in range(60):
            time.sleep(0.25)
            hwnd = find_window_of_pid(proc.pid)
            if hwnd:
                break
        if not hwnd:
            print("FAIL  第二实例没找到窗口")
            return 1
        time.sleep(3.0)
        # 🔴 先隐藏到托盘 ⇒ 托盘图标才装上（图标是「隐藏到托盘」时才装的）⇒ 才有右键回调消息。
        res = await bridge(cdp, "hide_window", 7201)
        ok("H-1 隐藏到托盘成功（托盘图标已装）",
           bool(res and res.get("ok") is True), repr(res))
        time.sleep(1.2)
        msg = tray_callback_msg()
        post_tray_click(hwnd, msg, WM_RBUTTONUP)
        items = read_popup_menu(hwnd)
        cmd_exit = tray_cmd_id(items, "退出")
        ok("H0 菜单里有「退出」项", cmd_exit is not None, repr(items))
        if cmd_exit:
            u32.PostMessageW(hwnd, WM_COMMAND, cmd_exit, 0)
        gone = False
        for _ in range(40):
            time.sleep(0.25)
            if not find_window_of_pid(proc.pid):
                gone = True
                break
        ok("H1 「退出」后窗口被销毁", gone)
        for _ in range(40):
            time.sleep(0.25)
            if proc.poll() is not None:
                break
        ok("H2 「退出」后进程退出", proc.poll() is not None, "rc=%s" % proc.poll())
    finally:
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)

    # ---- ⑨ 关闭按钮逻辑不变（真退出，不是隐藏）----
    sandbox_lib.make_sandbox(REL, SBX, CDP_PORT)
    proc2, cdp2 = await launch_app(os.path.join(SBX, "memoc.exe"), SBX, CDP_PORT)
    print("[memoc] 第三实例 pid=%d（验「关闭」按钮）" % proc2.pid)
    try:
        hwnd2 = None
        for _ in range(60):
            time.sleep(0.25)
            hwnd2 = find_window_of_pid(proc2.pid)
            if hwnd2:
                break
        if not hwnd2:
            print("FAIL  第三实例没找到窗口")
            return 1
        time.sleep(3.0)
        clicked = await click_ui(cdp2, "关闭")
        ok("I1 真实 UI「关闭」按钮点得到", clicked in ("clicked", "socket-dead"), str(clicked))
        gone2 = False
        for _ in range(40):
            time.sleep(0.25)
            if not find_window_of_pid(proc2.pid):
                gone2 = True
                break
        ok("I2 关闭后窗口被销毁（不是隐藏）", gone2)
        for _ in range(40):
            time.sleep(0.25)
            if proc2.poll() is not None:
                break
        ok("I3 关闭后进程退出（托盘不是唯一出口）", proc2.poll() is not None, "rc=%s" % proc2.poll())
    finally:
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
    return 1 if FAILS else 0


def main():
    print("=== verify_window_tray（隐藏到托盘 + 托盘右键菜单 + 双击唤回）===")
    try:
        rc = asyncio.run(run())
        rc2 = asyncio.run(run_exit_and_close())
        rc = rc or rc2
    except Exception as ex:  # noqa: BLE001
        print("FAIL  异常: %s" % ex)
        rc = 1
    print("===========")
    print("Total: %d passed, %d failed" % (len(PASSES), len(FAILS)))
    if FAILS:
        for f in FAILS:
            print("  - %s" % f)
    return rc


if __name__ == "__main__":
    sys.exit(main())

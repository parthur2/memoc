#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_render_process_crash.py —— 真机验证「渲染进程被打死 ⇒ 落盘 + 自动恢复 + 熔断」。

为什么需要它（真实事故，2026-11-01）：
    渲染进程被系统 OOM 打死（工作集 2.8GB）⇒ 页面直接崩 ⇒ 但此前**零线索**：
    CEF 的渲染进程终止回调没被接上、crashpad 的报告目录没落到应用的用户数据目录、
    JS 的 console 与未捕获异常也完全不可见 ⇒ 崩了之后只能靠猜。
    后续实测又确认：**CEF 154（Alloy 风格）崩溃后不会自动重建渲染进程** ⇒ 页面是死的，
    只能手动 F5；而 F5 会把长会话整量重渲染 ⇒ 很可能再崩一次 ⇒ 变成「崩溃循环」。

现在接了三件事：
    1. CEF 原生的 OnRenderProcessTerminated ⇒ 崩溃时刻与终止原因都进 cef_app.log；
    2. 崩溃后**自动重载**主窗页面（延迟 500ms，等 CEF 把渲染进程清理完）；
    3. **熔断**：60 秒窗口内第 3 次崩溃就停止自动恢复，把决定权交回用户（手动 F5），
       并在**窗口标题**上挂可见提示（页面已死 ⇒ 前端 toast 根本收不到）。

验什么（真机：起应用 ⇒ 真的杀掉渲染进程 ⇒ 读日志 + 读页面）：
    C1 看门狗先观测到渲染进程（cef_app.log 里有 [rsp] renderer pid=…）
    C2 杀进程后 CEF 原生回调落盘（[rsp] renderer TERMINATED … status=… error_code=…）
    C3 终止原因属于「非正常退出」这一类（被杀 / 崩溃 / OOM）
    C4 看门狗也发现进程消失（[rsp] renderer pid=… GONE）
    C5 内存水位日志未刷屏（30 秒一条，不是每 2 秒一条）
    C6 崩溃后**自动恢复**：日志有「崩溃自动恢复」+ 页面真的重新挂起来（CDP 读 DOM）
    C7 连续崩溃**熔断**：第 3 次崩溃只报熔断、不再自动重载
    C8 熔断有**用户可见提示**：窗口标题里出现「已停止自动恢复」

三态：PASS(0) / FAIL(1) / INFRA_MISSING(2)。
跑法：python test/scripts/verify_render_process_crash.py
约束：不碰用户真实工作区 —— 全程跑在 tmp/sbx_crash 隔离沙箱里（专用 CDP 端口 9361）。
"""
import asyncio
import ctypes
import json
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

import sandbox_lib  # noqa: E402
from tasksteps_lib import _attach, _eval, bad, infra, log, ok  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_crash")
CDP_PORT = 9361
APP_LOG = os.path.join(SBX, "cef_app.log")

# [rsp] renderer pid=123 rss=45MB（首见）
RE_SEEN = re.compile(r"\[rsp\] renderer pid=(\d+) rss=(\d+)MB（首见）")
# [rsp] renderer pid=123 rss=45MB（常态水位行：每 30 秒一条）
RE_WATER = re.compile(r"\[rsp\] renderer pid=\d+ rss=\d+MB$")
# [rsp] renderer TERMINATED browser=1 status=TS_… error_code=…
RE_TERM = re.compile(r"\[rsp\] renderer TERMINATED .*status=(\S+)")
# [rsp] 崩溃自动恢复：500ms 后重载主窗（窗口内第 1 次崩溃）
RE_RECOVER = re.compile(r"\[rsp\] 崩溃自动恢复：")
# [rsp] 自动恢复已熔断（60 秒内崩溃 3 次）⇒ 不再自动重载，请手动按 F5
RE_BLOCKED = re.compile(r"\[rsp\] 自动恢复已熔断")
# 崩溃原因属于「非正常退出」这几类（CEF 的 cef_termination_status_t）。
ABNORMAL = ("TS_PROCESS_WAS_KILLED", "TS_PROCESS_CRASHED", "TS_PROCESS_OOM",
             "TS_ABNORMAL_TERMINATION")
# 水位日志条数上限：设计是「30 秒一条」⇒ 整个闸门最多几条。
# 🔴 这条断言是为了守住「水位日志不刷屏」：曾经踩过 lastRssLogMs 只在首见时初始化
#    ⇒ 30 秒后条件恒成立 ⇒ 变成每 2 秒一条（正是原事故「日志膨胀」的同类问题）。
MAX_WATER_LINES = 6
# 熔断门槛（与 src/window/webview_diag.h 的 kAutoReloadMaxCrashes 对齐）：
#   第 1、2 次崩溃 ⇒ 自动重载；第 3 次 ⇒ 熔断 ⇒ 自动重载次数**恰好**是 2。
EXPECT_RECOVER_TIMES = 2
# 熔断提示文案（窗口标题里能看到的那一段；与 C++ 侧 SetCrashNotice 的入参一致）。
BLOCKED_TITLE_KEY = "已停止自动恢复"

# ── Win32 原型 ──────────────────────────────────────────────────────────────
# 🔴 不显式设 argtypes/restype 的话，HANDLE 会被按 32 位 C int 传/收 ⇒ 句柄被截断
#    （64 位下高位丢失 ⇒ 偶发「句柄无效」）。这里一次设对，别让闸门自己踩这个坑。
_K32 = ctypes.WinDLL("kernel32", use_last_error=True)
_K32.OpenProcess.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32]
_K32.OpenProcess.restype = ctypes.c_void_p
_K32.CloseHandle.argtypes = [ctypes.c_void_p]
_K32.CloseHandle.restype = ctypes.c_int
_K32.TerminateProcess.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
_K32.TerminateProcess.restype = ctypes.c_int
_K32.GetExitCodeProcess.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint32)]
_K32.GetExitCodeProcess.restype = ctypes.c_int
_K32.K32GetProcessMemoryInfo.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32]
_K32.K32GetProcessMemoryInfo.restype = ctypes.c_int

_U32 = ctypes.WinDLL("user32", use_last_error=True)
_U32.FindWindowW.argtypes = [ctypes.c_wchar_p, ctypes.c_wchar_p]
_U32.FindWindowW.restype = ctypes.c_void_p
_U32.GetWindowTextLengthW.argtypes = [ctypes.c_void_p]
_U32.GetWindowTextLengthW.restype = ctypes.c_int
_U32.GetWindowTextW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_int]
_U32.GetWindowTextW.restype = ctypes.c_int

PROCESS_TERMINATE = 0x0001
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
STILL_ACTIVE = 259


class MemCounters(ctypes.Structure):
    """PROCESS_MEMORY_COUNTERS（字段顺序与 Win32 SDK 一致，别重排）。"""
    _fields_ = [
        ("cb", ctypes.c_uint32),
        ("PageFaultCount", ctypes.c_uint32),
        ("PeakWorkingSetSize", ctypes.c_size_t),
        ("WorkingSetSize", ctypes.c_size_t),
        ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
        ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
        ("PagefileUsage", ctypes.c_size_t),
        ("PeakPagefileUsage", ctypes.c_size_t),
    ]


# 重载后是否真的活着：读 #root 子节点数 + 骨架节点（白屏 ⇒ children=0）。
PROBE_JS = (
    "(() => { const r = document.querySelector('#root');"
    " return JSON.stringify({ ready: document.readyState,"
    " children: r ? r.childElementCount : -1,"
    " shell: !!document.querySelector('.z-shell') }); })()")


def read_log():
    """读应用日志全文；读不到返回空串。"""
    try:
        with open(APP_LOG, "r", encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def log_lines():
    """日志按行切分（wait_for 用它做「只看新增行」的增量判定）。"""
    return read_log().splitlines()


def wait_for(pattern, deadline_s, what, since=0):
    """等日志里出现匹配 pattern 的**新增**行（since 之后）→ (命中行, 是否超时)。"""
    rx = re.compile(pattern)
    t0 = time.time()
    while time.time() - t0 < deadline_s:
        for line in log_lines()[since:]:
            if rx.search(line):
                return line, False
        time.sleep(0.4)
    return "%s 未出现" % what, True


def kill_pid(pid):
    """真杀掉一个进程（模拟「被系统 OOM 打死」）；成功返回 True。"""
    handle = _K32.OpenProcess(PROCESS_TERMINATE, False, int(pid))
    if not handle:
        return False
    try:
        return bool(_K32.TerminateProcess(handle, 1))
    finally:
        _K32.CloseHandle(handle)


def pid_alive(pid):
    """进程还活着吗（拿退出码判 STILL_ACTIVE）。"""
    h = _K32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, int(pid))
    if not h:
        return False
    try:
        code = ctypes.c_uint32(0)
        if not _K32.GetExitCodeProcess(h, ctypes.byref(code)):
            return False
        return code.value == STILL_ACTIVE
    finally:
        _K32.CloseHandle(h)


def rss_bytes(pid):
    """工作集字节（取不到返回 0）。"""
    h = _K32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, int(pid))
    if not h:
        return 0
    mc = MemCounters()
    mc.cb = ctypes.sizeof(mc)
    ok = _K32.K32GetProcessMemoryInfo(h, ctypes.byref(mc), mc.cb)
    _K32.CloseHandle(h)
    return int(mc.WorkingSetSize) if ok else 0


def alive_renderers():
    """当前活着的渲染进程 [(pid, 工作集字节)]，按工作集降序（承载页面的那个最大）。"""
    seen = {}
    for pid, _rss in RE_SEEN.findall(read_log()):
        pid = int(pid)
        if pid in seen or not pid_alive(pid):
            continue
        seen[pid] = rss_bytes(pid)
    return sorted(seen.items(), key=lambda it: it[1], reverse=True)


def kill_until_terminated(mark, deadline_s):
    """杀掉承载页面的渲染进程 ⇒ (命中行, 杀了几个, 是否超时)。

    🔴 Chromium 会留「备用渲染进程」（spare），杀它**不会**触发浏览器的崩溃回调
    ⇒ 必须杀到真正承载页面那个 ⇒ 按工作集降序试（承载页面的那个明显更大）。
    mark = 只认这行之后的新日志（否则第 2 轮会匹配到第 1 轮的旧回调行）。
    """
    t0 = time.time()
    killed = 0
    while time.time() - t0 < deadline_s:
        cands = alive_renderers()
        if not cands:
            time.sleep(0.5)
            continue
        for pid, _rss in cands:
            kill_pid(pid)
            killed += 1
            left = max(1.0, deadline_s - (time.time() - t0))
            line, timed_out = wait_for(r"\[rsp\] renderer TERMINATED ", left,
                                       "渲染进程终止回调", since=mark)
            if not timed_out:
                return line, killed, False
            if time.time() - t0 >= deadline_s:
                break
    return "没有渲染进程终止回调", killed, True


def wait_new_renderer(known_pids, deadline_s):
    """等重载后的**新**渲染进程出现（pid 不在已知集合里）→ (新 pid 集合, 是否超时)。"""
    t0 = time.time()
    while time.time() - t0 < deadline_s:
        pids = {int(p) for p, _ in RE_SEEN.findall(read_log())}
        fresh = sorted(p for p in pids - set(known_pids) if pid_alive(p))
        if fresh:
            return set(fresh), False
        time.sleep(0.4)
    return set(), True


async def _probe_once(ws_url):
    """attach 到页面求值一次 → (结果串, 错误说明)。"""
    import websockets
    async with websockets.connect(ws_url, max_size=8 * 1024 * 1024,
                                 ping_interval=None) as ws:
        sid = await _attach(ws)
        if not sid:
            return None, "attach 不到页面 target"
        v, e = await _eval(ws, sid, PROBE_JS, 11)
        if v is None:
            return None, "求值失败：%s" % e
        return v, ""


def page_alive(ws_url, deadline_s=25.0):
    """页面真的挂起来了吗 → (是否活着, 说明)。"""
    t0 = time.time()
    last = "超时没探到"
    while time.time() - t0 < deadline_s:
        try:
            v, err = asyncio.run(_probe_once(ws_url))
        except Exception as ex:  # noqa: BLE001 —— CDP 断了要能重试，不是直接崩
            v, err = None, "CDP 异常：%s" % ex
        if v:
            try:
                d = json.loads(v)
            except Exception:  # noqa: BLE001
                d = {}
            if d.get("children", -1) > 0 and d.get("shell"):
                return True, "ready=%s children=%d 骨架在" % (d.get("ready"), d.get("children"))
            last = "页面没挂起来：%s" % v
        else:
            last = err or "读不到"
        time.sleep(1.0)
    return False, last


def window_title():
    """主窗标题（用户能看见的那一行）→ 字符串；取不到返回空串。"""
    try:
        hwnd = _U32.FindWindowW("ProcCefWnd", None)
        if not hwnd:
            return ""
        n = _U32.GetWindowTextLengthW(hwnd)
        buf = ctypes.create_unicode_buffer(n + 1)
        _U32.GetWindowTextW(hwnd, buf, n + 1)
        return buf.value
    except Exception:  # noqa: BLE001
        return ""


def judge(log_text, killed, terminated_line, recovered=False, recover_detail="", title=""):
    """日志文本 ⇒ [(判定名, 是否通过, 说明)]。

    recovered     —— 崩溃后重新 attach CDP，页面是否真的重新挂起来（真机量出来的）。
    recover_detail—— 页面探测的实测说明（进 C6 的详情里，便于定位）。
    title         —— 熔断后主窗标题（用户可见提示的落点）。
    """
    out = []
    text = log_text or ""
    seen = RE_SEEN.findall(text)
    term = RE_TERM.search(terminated_line or "")
    gone = " GONE" in text
    water = [ln for ln in text.splitlines() if RE_WATER.search(ln.strip())]
    recover_times = len(RE_RECOVER.findall(text))
    blocked = bool(RE_BLOCKED.search(text))

    if not seen:
        out.append(("C1 看门狗观测到渲染进程", False,
                    "cef_app.log 里没有 [rsp] renderer pid=… ⇒ 看门狗没跑起来"))
    else:
        out.append(("C1 看门狗观测到渲染进程", True, "观测到 %d 条渲染进程记录" % len(seen)))

    if not term:
        out.append(("C2 渲染进程终止回调落盘", False,
                    "杀掉 %d 个渲染进程后没有 [rsp] renderer TERMINATED ⇒ CEF 原生回调没接上"
                    % killed))
    else:
        out.append(("C2 渲染进程终止回调落盘", True, terminated_line.strip()[:180]))

    if term and term.group(1) in ABNORMAL:
        out.append(("C3 终止原因是非正常退出", True, "status=%s" % term.group(1)))
    elif term:
        out.append(("C3 终止原因是非正常退出", False,
                    "status=%s 不在 %s 里" % (term.group(1), "/".join(ABNORMAL))))
    else:
        out.append(("C3 终止原因是非正常退出", False, "没有终止回调记录"))

    if gone:
        out.append(("C4 看门狗发现进程消失", True, "有 [rsp] renderer pid=… GONE"))
    else:
        out.append(("C4 看门狗发现进程消失", False, "没有 [rsp] renderer pid=… GONE"))

    if len(water) <= MAX_WATER_LINES:
        out.append(("C5 内存水位日志未刷屏", True, "%d 条（上限 %d）" % (len(water), MAX_WATER_LINES)))
    else:
        out.append(("C5 内存水位日志未刷屏", False,
                    "%d 条水位日志，超过上限 %d ⇒ 节流失效（会像原事故那样把日志撑爆）"
                    % (len(water), MAX_WATER_LINES)))

    if recover_times >= EXPECT_RECOVER_TIMES and recovered:
        out.append(("C6 崩溃后自动恢复（页面真的回来了）", True,
                    "自动重载 %d 次 + 页面重新挂起来（%s）" % (recover_times, recover_detail)))
    else:
        out.append(("C6 崩溃后自动恢复（页面真的回来了）", False,
                    "自动重载 %d 次（期望 ≥%d）、页面活=%s（%s）⇒ 崩溃后没能自动恢复"
                    % (recover_times, EXPECT_RECOVER_TIMES, bool(recovered), recover_detail)))

    if blocked and recover_times == EXPECT_RECOVER_TIMES:
        out.append(("C7 连续崩溃熔断（第 3 次不再自动重载）", True,
                    "熔断日志在 + 自动重载恰好 %d 次" % recover_times))
    elif not blocked:
        out.append(("C7 连续崩溃熔断（第 3 次不再自动重载）", False,
                    "没有「自动恢复已熔断」日志 ⇒ 第 3 次崩溃仍在自动重载（会变崩溃循环）"))
    else:
        out.append(("C7 连续崩溃熔断（第 3 次不再自动重载）", False,
                    "自动重载 %d 次，期望恰好 %d 次 ⇒ 熔断阈值没生效"
                    % (recover_times, EXPECT_RECOVER_TIMES)))

    if BLOCKED_TITLE_KEY in (title or ""):
        out.append(("C8 熔断有用户可见提示（窗口标题）", True, "标题=%r" % title))
    else:
        out.append(("C8 熔断有用户可见提示（窗口标题）", False,
                    "主窗标题=%r ⇒ 里面没有「%s」" % (title, BLOCKED_TITLE_KEY)))
    return out


def crash_and_recover(ws_url, known_pids, mark):
    """一轮「杀渲染进程 ⇒ 等自动恢复 ⇒ 验页面活没活」。

    返回 (是否恢复成功, 说明, 新增渲染进程 pid 集合)。
    """
    terminated, _killed, timed_out = kill_until_terminated(mark, 30.0)
    if timed_out:
        return False, terminated, set()
    line, no_recover = wait_for(r"\[rsp\] 崩溃自动恢复：", 20.0, "崩溃自动恢复", since=mark)
    if no_recover:
        return False, "崩溃后没有自动重载（%s）" % terminated.strip()[:120], set()
    new_pids, no_new = wait_new_renderer(known_pids, 25.0)
    if no_new:
        return False, "重载后没有新的渲染进程 ⇒ 页面没起来", set()
    alive, detail = page_alive(ws_url, 25.0)
    return alive, detail, new_pids


def main():
    log("=== verify_render_process_crash（真机：杀渲染进程 ⇒ 落盘 + 自动恢复 + 熔断）===")
    log("exe     = %s" % os.path.join(SBX, "memoc.exe"))
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        infra("前置：build/release/memoc.exe 存在", "先跑 scripts/build.ps1 -Config Release")
        return 2

    sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    proc = sandbox_lib.start_app(SBX)
    try:
        ready, ws_url, why = sandbox_lib.wait_cdp(CDP_PORT, 60.0, proc)
        if not ready:
            infra("前置：沙箱应用起来了吗", why)
            return 2
        log("CDP     = %s" % why)

        line, timed_out = wait_for(r"\[rsp\] renderer pid=(\d+) rss=(\d+)MB", 30.0,
                                   "渲染进程首见记录")
        if timed_out:
            infra("前置：渲染进程被看门狗观测到吗",
                  "30 秒内 cef_app.log 没有 [rsp] renderer pid=… ⇒ 先看沙箱日志")
            return 2
        known = {int(p) for p, _ in RE_SEEN.findall(read_log())}
        log("渲染进程 %d 个 ⇒ 开始杀（第 1、2 次应自动恢复，第 3 次应熔断）" % len(known))

        # 第 1、2 次崩溃 ⇒ 应各自动恢复一次
        page_ok = False
        page_detail = "没跑到探测"
        for idx in (1, 2):
            mark = len(log_lines())
            alive, detail, new_pids = crash_and_recover(ws_url, known, mark)
            known |= new_pids
            page_ok = page_ok or alive
            if alive:
                page_detail = detail
            log("第 %d 次崩溃 ⇒ 自动恢复 %s：%s" % (idx, "成功" if alive else "失败", detail))
            if not alive:
                break

        # 第 3 次崩溃 ⇒ 应熔断（不再自动重载）
        mark = len(log_lines())
        terminated, killed, timed_out = kill_until_terminated(mark, 30.0)
        log("第 3 次崩溃 ⇒ %s（杀了 %d 个）" % (terminated.strip()[:140], killed))
        if not timed_out:
            wait_for(r"\[rsp\] 自动恢复已熔断", 20.0, "自动恢复已熔断", since=mark)
        time.sleep(6.0)          # 给「不该发生的自动重载」留出发生窗口
        title = window_title()
        log("主窗标题 = %r" % title)

        results = judge(read_log(), killed, terminated, recovered=page_ok,
                        recover_detail=page_detail, title=title)
        failed = 0
        for name, passed, detail in results:
            if passed:
                ok(name, detail)
            else:
                failed += 1
                bad(name, detail)
        log("=" * 60)
        if failed:
            log("RESULT  %d/%d 项通过" % (len(results) - failed, len(results)))
            return 1
        log("RESULT  %d/%d 项全部通过" % (len(results), len(results)))
        return 0
    finally:
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        try:
            proc.terminate()
        except Exception:  # noqa: BLE001
            pass


if __name__ == "__main__":
    sys.exit(main())

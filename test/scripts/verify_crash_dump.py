#!/usr/bin/env python3
# -*- coding: utf-8 -*-
r"""verify_crash_dump.py —— 真机验证「渲染进程崩了 ⇒ crashpad dump 真落盘」。

为什么需要它（真实事故，2026-11-01）：
    渲染进程被系统 OOM 打死（工作集 2.8GB）⇒ 页面直接崩。此前查不到任何 dump，
    只能靠日志猜。当时的结论是「CEF 发行包里没有 crashpad_handler.exe ⇒ 不产生 dump」。

🔴 **那个结论是错的**（2026-11-02 实测纠正）：
    cef_crash_util.h 写得很清楚 —— crash_reporter.cfg 的 ExternalHandler 留空时，
    CEF 会把**主程序自己**重新拉起当 crashpad-handler（"re-launching the main process exe"），
    所以发行包里有没有独立的 crashpad_handler.exe **不影响 dump 是否产生**。
    实测 memoc.exe --type=crashpad-handler 子进程确实起来了，
    dump 也真的落在 %LOCALAPPDATA%\<AppName>\User Data\Crashpad\reports\*.dmp（每个约 750KB）。

🔴 **另一个必须记住的口径**（同一次实测纠正）：
    **杀进程 ≠ 崩溃 ⇒ 杀不出 dump。** TerminateProcess 直接终结进程，
    绕过了 crashpad 的异常处理器 ⇒ 不出 dump（实测：连杀 4 次，dump 数量纹丝不动）。
    只有**真的崩了**（访问违例 / V8 堆爆 / CDP Page.crash）才会有 dump。
    ⇒ 闸门必须用「真崩」（CDP 的 Page.crash）而不是「杀进程」。

本闸门要锁住的就是这件事（别再退回「以为没有 dump」）：
    D1 启动日志里有「[crash] dump 目录 = …」⇒ 用户知道去哪找 dump
    D2 用 CDP Page.crash 把渲染进程**真崩** ⇒ crashpad 目录里**新增**了一个 .dmp
    D3 新 dump 体积 > 100KB（不是空壳/占位）
    D4 同一时刻日志里有渲染进程终止回调（确认确实崩了，不是别的什么挂了）

隔离：沙箱里的 crash_reporter.cfg 把 AppName 改成 memoc_sbx_dump
      ⇒ dump 落到 %LOCALAPPDATA%\memoc_sbx_dump\... ⇒ 不污染用户真实目录。

三态：PASS(0) / FAIL(1) / INFRA_MISSING(2)。
跑法：python test/scripts/verify_crash_dump.py
约束：不碰用户真实工作区 —— 全程跑在 tmp/sbx_dump 隔离沙箱里（专用 CDP 端口 9367）。
"""
import asyncio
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
from tasksteps_lib import bad, infra, log, ok  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_dump")
CDP_PORT = 9367
APP_LOG = os.path.join(SBX, "cef_app.log")
# 沙箱专属 AppName ⇒ dump 落到独立目录（不污染用户真实的 %LOCALAPPDATA%\memoc）。
#   口径由 sandbox_lib.sandbox_app_name 统一推（sbx_dump ⇒ memoc_sbx_dump）⇒ 全沙箱一致。
SBX_APP_NAME = sandbox_lib.sandbox_app_name(SBX)

# [rsp] renderer pid=123 rss=45MB（首见）
RE_SEEN = re.compile(r"\[rsp\] renderer pid=(\d+) rss=(\d+)MB（首见）")
# [rsp] renderer TERMINATED browser=1 status=TS_…
RE_TERM = re.compile(r"\[rsp\] renderer TERMINATED .*status=(\S+)")
# [crash] dump 目录 = <USERPROFILE>\Crashpad\reports
RE_DUMPDIR = re.compile(r"\[crash\] dump 目录 = (.+)$")

# dump 的最小体积（KB）：真实 dump 约 750KB ⇒ 小于 100KB 视为空壳。
MIN_DUMP_KB = 100


def crashpad_dir():
    """沙箱专属的 crashpad reports 目录（由 AppName 推出来，与 CEF 口径一致）。"""
    local = os.environ.get("LOCALAPPDATA") or ""
    return os.path.join(local, SBX_APP_NAME, "User Data", "Crashpad", "reports")


def read_log():
    """读应用日志全文；读不到返回空串。"""
    try:
        with open(APP_LOG, "r", encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def wait_for(pattern, deadline_s, what):
    """等日志里出现匹配 pattern 的行 → (命中行, 是否超时)。"""
    rx = re.compile(pattern)
    t0 = time.time()
    while time.time() - t0 < deadline_s:
        for line in read_log().splitlines():
            if rx.search(line):
                return line, False
        time.sleep(0.4)
    return "%s 未出现" % what, True


async def _cdp_call(method, params=None, timeout=25.0):
    """对页面 target 发一条 CDP 命令 → (回包摘要, 错误说明)。"""
    import urllib.request
    import websockets
    lst = json.loads(urllib.request.urlopen("http://127.0.0.1:%d/json" % CDP_PORT).read().decode())
    page = None
    for t in lst:
        if t.get("type") == "page":
            page = t
            break
    if not page:
        return None, "没有可用的 page target"
    url = page.get("webSocketDebuggerUrl") or ""
    try:
        async with websockets.connect(url, max_size=8 * 1024 * 1024,
                                     ping_interval=None) as ws:
            await ws.send(json.dumps({"id": 1, "method": method, "params": params or {}}))
            t0 = time.time()
            while time.time() - t0 < timeout:
                raw = await asyncio.wait_for(ws.recv(), timeout=timeout)
                msg = json.loads(raw)
                if msg.get("id") == 1:
                    return json.dumps(msg.get("error") or msg.get("result"))[:200], ""
    except Exception as ex:  # noqa: BLE001 —— 崩了之后 socket 会断，属正常
        return None, "CDP 异常：%s" % ex
    return None, "没等到回包"


def crash_renderer():
    """用 CDP Page.crash 让渲染进程**真崩** → (是否发出, 说明)。

    🔴 为什么不用「杀进程」：TerminateProcess 绕过 crashpad 的异常处理器 ⇒ 不出 dump。
       Page.crash 是 DevTools 的「故意崩溃」命令 ⇒ 走正常的崩溃路径 ⇒ 会出 dump。
    """
    try:
        res, err = asyncio.run(_cdp_call("Page.crash", {}))
    except Exception as ex:  # noqa: BLE001
        return False, "发 Page.crash 失败：%s" % ex
    if res is None:
        return False, err
    return True, "Page.crash 回包 = %s" % res


def dump_files():
    """crashpad 目录里现有的 dump 文件 {文件名: 字节数}。"""
    out = {}
    d = crashpad_dir()
    if not os.path.isdir(d):
        return out
    for name in os.listdir(d):
        if name.endswith(".dmp"):
            try:
                out[name] = os.path.getsize(os.path.join(d, name))
            except OSError:
                pass
    return out


def rewrite_sandbox_cfg():
    """把沙箱里的 crash_reporter.cfg 的 AppName 改成沙箱专属名 ⇒ dump 不污染用户目录。

    口径统一走 sandbox_lib.isolate_crashpad（make_sandbox 里已经改过一次，这里兜底）。
    """
    return bool(sandbox_lib.isolate_crashpad(SBX))


def wait_new_dump(before, deadline_s):
    """等 crashpad 目录里出现**新**的 dump → (新文件名, 字节数, 是否超时)。"""
    t0 = time.time()
    while time.time() - t0 < deadline_s:
        now = dump_files()
        fresh = [n for n in now if n not in before]
        if fresh:
            name = max(fresh, key=lambda n: now[n])
            return name, now[name], False
        time.sleep(0.5)
    return "", 0, True


def main():
    log("=== verify_crash_dump（真机：渲染进程崩了 ⇒ crashpad dump 真落盘）===")
    log("exe     = %s" % os.path.join(SBX, "memoc.exe"))
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        infra("前置：build/release/memoc.exe 存在", "先跑 scripts/build.ps1 -Config Release")
        return 2

    results = []
    proc = None
    try:
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
        if not rewrite_sandbox_cfg():
            infra("前置：沙箱里有 crash_reporter.cfg", "make_sandbox 复制失败？")
            return 2
        proc = sandbox_lib.start_app(SBX)
        ready, _ws, why = sandbox_lib.wait_cdp(CDP_PORT, 60.0, proc)
        if not ready:
            infra("前置：沙箱应用起来了吗", why)
            return 2
        log("CDP     = %s" % why)

        line, timed_out = wait_for(r"\[rsp\] renderer pid=(\d+) rss=(\d+)MB", 40.0, "渲染进程首见")
        if timed_out:
            infra("前置：渲染进程被看门狗观测到吗", "40 秒内没有 [rsp] renderer pid=…")
            return 2

        # D1：启动日志里能读到 dump 目录（用户知道去哪找）。
        dline, no_dir = wait_for(r"\[crash\] dump 目录 = ", 20.0, "dump 目录日志")
        m = RE_DUMPDIR.search(dline or "")
        if not m:
            results.append(("D1 启动日志里有 dump 目录", False, "没有 [crash] dump 目录 日志"))
        else:
            said = m.group(1).strip()
            if SBX_APP_NAME in said:
                results.append(("D1 启动日志里有 dump 目录", True, "dump 目录 = %s" % said))
            else:
                results.append(("D1 启动日志里有 dump 目录", False,
                                "dump 目录=%r ⇒ 不是沙箱隔离目录（AppName 没生效？）" % said))

        before = dump_files()
        log("崩之前已有 dump %d 个" % len(before))
        sent, detail = crash_renderer()
        log("真崩渲染进程：%s（%s）" % (detail, sent))
        term_line, no_term = wait_for(r"\[rsp\] renderer TERMINATED ", 25.0, "终止回调")

        # D4：确实崩了（CEF 原生回调落盘）。
        if not no_term and RE_TERM.search(term_line or ""):
            results.append(("D4 崩溃被 CEF 原生回调捕获", True, term_line.strip()[:150]))
        else:
            results.append(("D4 崩溃被 CEF 原生回调捕获", False,
                            "真崩之后没有终止回调（%s）" % (term_line or "无")))

        # D2/D3：真的落了 dump，且不是空壳。
        name, size, timed_out = wait_new_dump(before, 40.0)
        if timed_out:
            results.append(("D2 崩溃后 crashpad 目录新增 dump", False,
                            "40 秒内 %s 里没有新 .dmp" % crashpad_dir()))
            results.append(("D3 新 dump 体积 > %dKB" % MIN_DUMP_KB, False, "没有新 dump"))
        else:
            results.append(("D2 崩溃后 crashpad 目录新增 dump", True,
                            "新增 %s（%d 字节）" % (name, size)))
            kb = size // 1024
            if kb >= MIN_DUMP_KB:
                results.append(("D3 新 dump 体积 > %dKB" % MIN_DUMP_KB, True, "%dKB" % kb))
            else:
                results.append(("D3 新 dump 体积 > %dKB" % MIN_DUMP_KB, False,
                                "只有 %dKB ⇒ 可能是空壳" % kb))
    finally:
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        if proc is not None:
            try:
                proc.terminate()
            except Exception:  # noqa: BLE001
                pass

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


if __name__ == "__main__":
    sys.exit(main())

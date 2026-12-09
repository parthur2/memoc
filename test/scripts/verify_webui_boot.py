#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_webui_boot.py —— 真机启动冒烟：桌面端前端「有没有真的挂起来」。

为什么需要它（真实事故，2026-10-25）：
    把 App.jsx 拆成 props 工厂时，误把模块级 import 也写进了 `const { … } = app`
    ⇒ `app` 不提供 ⇒ 解构出 undefined ⇒ 渲染期 TypeError ⇒ **React 整树崩 ⇒ 白屏**。
    这类事故**所有静态闸门都放行**（vite 不报错、自由变量检查有绑定、e2e 断言的是源码文本），
    当时也只有「点不到某个按钮」这种间接症状才暴露出来。
    ⇒ 补一条**直接量「界面挂起来了没有」**的闸门：白屏当场报红，不必等人工点。

验什么（全部从真实运行中的页面读，不猜）：
    R1 React 挂载成功：#root 有子元素（白屏 ⇒ #root 是空的）
    R2 骨架节点齐全：.z-shell / .z-appbar / .z-rail / .z-rail-foot 都在
    R3 加载期无未捕获异常（Runtime.exceptionThrown）
    R4 加载期无 console.error
    R5 渲染进程被看门狗观测到（cef_app.log 有 [rsp] renderer pid=… 且没有 GONE）
    R6 console→落盘通道已接通（页面主动打的探针 marker 必须出现在 cef_app.log）
    R7 加载期无 JS 未捕获异常落盘（[jserror] 行数为 0）

三态：PASS(0) / FAIL(1) / INFRA_MISSING(2)。
跑法：python test/scripts/verify_webui_boot.py
约束：不碰用户真实工作区 —— 全程跑在 tmp/sbx_boot 隔离沙箱里
      （build/release 的副本 + 专用 CDP 端口 9357 + 只杀沙箱实例）。
"""
import asyncio
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

import sandbox_lib  # noqa: E402
from tasksteps_lib import _attach, _cmd, _eval, bad, infra, log, ok  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_boot")
CDP_PORT = 9357

# console 落盘通道的自证标记：页面里主动打一条 console.error ⇒ 必须出现在 cef_app.log。
CONSOLE_MARKER = "__memoc_diag_console_probe__"
APP_LOG = os.path.join(SBX, "cef_app.log")

# 骨架节点：缺任何一个都说明界面没搭起来。
SKELETON = [".z-shell", ".z-appbar", ".z-rail", ".z-rail-foot"]

PROBE_JS = r"""
(() => {
  const root = document.querySelector('#root');
  const pick = (s) => {
    const el = document.querySelector(s);
    if (!el) return { sel: s, present: false };
    const r = el.getBoundingClientRect();
    return { sel: s, present: true, w: Math.round(r.width), h: Math.round(r.height) };
  };
  return {
    hasRoot: !!root,
    rootChildren: root ? root.childElementCount : -1,
    rootHtmlLen: root ? root.innerHTML.length : -1,
    skeleton: %s.map(pick),
  };
})()
""" % json.dumps(SKELETON)


# --------------------------------------------------------------------------
# 判定逻辑（纯函数 —— 便于用合成数据做自证）
# --------------------------------------------------------------------------
def judge(probe, exceptions, console_errors):
    """probe / exceptions / console_errors ⇒ [(判定名, 是否通过, 说明)]。"""
    out = []
    probe = probe or {}

    if not probe.get("hasRoot"):
        out.append(("R1 React 挂载成功（#root 有子元素）", False,
                    "页面里没有 #root —— 前端 index.html 都没加载起来"))
    else:
        n = probe.get("rootChildren", 0)
        if n <= 0:
            out.append(("R1 React 挂载成功（#root 有子元素）", False,
                        "#root 是空的 ⇒ React 没渲染出任何东西（白屏）"))
        else:
            out.append(("R1 React 挂载成功（#root 有子元素）", True,
                        "children=%d html=%d" % (n, probe.get("rootHtmlLen", 0))))

    missing = [s["sel"] for s in probe.get("skeleton", []) if not s.get("present")]
    if missing:
        out.append(("R2 骨架节点齐全", False, "缺：%s" % ", ".join(missing)))
    else:
        out.append(("R2 骨架节点齐全", True, "%d 个节点都在" % len(probe.get("skeleton", []))))

    if exceptions:
        first = exceptions[0]
        out.append(("R3 加载期无未捕获异常", False,
                    "%d 条异常，首条：%s" % (len(exceptions), first[:220])))
    else:
        out.append(("R3 加载期无未捕获异常", True, "0 条"))

    if console_errors:
        first = console_errors[0]
        out.append(("R4 加载期无 console.error", False,
                    "%d 条，首条：%s" % (len(console_errors), first[:220])))
    else:
        out.append(("R4 加载期无 console.error", True, "0 条"))
    return out


def judge_renderer(log_text):
    """cef_app.log 文本 ⇒ [(判定名, 是否通过, 说明)]：渲染进程存活 + 落盘通道自证。

    R5 渲染进程被看门狗观测到（cef_app.log 有 [rsp] renderer pid=… 且没有 GONE）
    R6 console→落盘通道已接通（探针 marker 出现在 [console] 行里）
    R7 加载期无 JS 未捕获异常落盘（[jserror] 行数为 0）
    """
    out = []
    text = log_text or ""
    lines = text.splitlines()
    seen = [ln for ln in lines if "[rsp] renderer pid=" in ln]
    gone = [ln for ln in seen if " GONE" in ln]
    jserr = [ln for ln in lines if ln.startswith("[jserror]")]

    if not seen:
        out.append(("R5 渲染进程被看门狗观测到", False,
                    "cef_app.log 里没有 [rsp] renderer pid=… ⇒ 看门狗没跑起来（观测通道失效）"))
    elif gone:
        out.append(("R5 渲染进程被看门狗观测到", False,
                    "渲染进程中途死了：%s" % gone[0][:200]))
    else:
        out.append(("R5 渲染进程被看门狗观测到", True,
                    "观测到 %d 条渲染进程记录" % len(seen)))

    if CONSOLE_MARKER in text:
        out.append(("R6 console→落盘通道已接通", True, "探针 marker 出现在 cef_app.log"))
    else:
        out.append(("R6 console→落盘通道已接通", False,
                    "探针 marker 没进 cef_app.log ⇒ OnConsoleMessage 没接通（白屏将无从查起）"))

    if jserr:
        out.append(("R7 加载期无 JS 未捕获异常落盘", False,
                    "%d 条，首条：%s" % (len(jserr), jserr[0][:220])))
    else:
        out.append(("R7 加载期无 JS 未捕获异常落盘", True, "0 条"))
    return out


async def _drain(ws, seconds):
    """收集指定时长内的 CDP 事件（exceptionThrown / Log.entryAdded / consoleAPICalled）。"""
    exceptions = []
    console_errors = []
    loop = asyncio.get_event_loop()
    end = loop.time() + seconds
    while loop.time() < end:
        try:
            raw = await asyncio.wait_for(ws.recv(), timeout=max(0.1, end - loop.time()))
        except asyncio.TimeoutError:
            break
        except Exception:
            break
        try:
            msg = json.loads(raw)
        except Exception:
            continue
        method = msg.get("method", "")
        params = msg.get("params", {})
        if method == "Runtime.exceptionThrown":
            d = params.get("exceptionDetails", {})
            txt = d.get("exception", {}).get("description") or d.get("text") or ""
            frames = d.get("stackTrace", {}).get("callFrames", [])
            where = ""
            if frames:
                f = frames[0]
                where = " @ %s:%s" % (str(f.get("url", ""))[-60:], f.get("lineNumber"))
            exceptions.append("%s%s" % (txt, where))
        elif method == "Log.entryAdded":
            e = params.get("entry", {})
            if e.get("level") == "error":
                console_errors.append("%s %s" % (e.get("text", ""), e.get("url", "")))
        elif method == "Runtime.consoleAPICalled":
            if params.get("type") == "error":
                vals = []
                for a in params.get("args", []):
                    vals.append(str(a.get("value", a.get("description", ""))))
                console_errors.append(" | ".join(vals))
    return exceptions, console_errors


async def _probe_and_judge(ws_url):
    """连上 CDP → 重载页面 → 收异常 → 读 DOM → 打落盘探针 → 读应用日志。"""
    import websockets
    async with websockets.connect(ws_url, max_size=40 * 1024 * 1024,
                                 ping_interval=None) as ws:
        sid = await _attach(ws)
        if not sid:
            return None, [], [], ""
        for i, (method, params) in enumerate([
            ("Runtime.enable", {}),
            ("Log.enable", {}),
            ("Page.enable", {}),
        ]):
            await _cmd(ws, 100 + i, method, params, sid=sid)
        await asyncio.sleep(0.4)
        await _drain(ws, 0.6)            # 清掉 attach 之前的缓冲
        await ws.send(json.dumps({"id": 200, "method": "Page.reload",
                                  "params": {"ignoreCache": True}, "sessionId": sid}))
        await asyncio.sleep(1.0)
        exceptions, console_errors = await _drain(ws, 7.0)
        probe, err = await _eval(ws, sid, PROBE_JS, 90)
        # 落盘通道自证：探针放在收集之后 ⇒ 不污染 R3/R4（加载期异常/console.error）的判定。
        await _eval(ws, sid, "console.error('%s')" % CONSOLE_MARKER, 30)
        await asyncio.sleep(1.5)
        app_log = ""
        try:
            with open(APP_LOG, "r", encoding="utf-8", errors="replace") as fh:
                app_log = fh.read()
        except Exception:
            app_log = ""
        if err and not probe:
            return None, exceptions, console_errors, app_log
        return probe, exceptions, console_errors, app_log


def main():
    log("=== verify_webui_boot（真机启动冒烟：React 挂载 / 骨架齐全 / 无未捕获异常）===")
    log("exe     = %s" % os.path.join(SBX, "memoc.exe"))

    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        infra("前置：build/release/memoc.exe 存在", "先跑 scripts/build.ps1 -Config Release")
        return 2
    if not os.path.exists(os.path.join(SRC, "dist", "index.html")):
        infra("前置：build/release/dist/index.html 存在", "前端产物没部署到交付目录")
        return 2

    if not sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT):
        infra("R0 端口 %d 未被占用" % CDP_PORT, "残留实例未清干净 —— 新实例无法绑 CDP")
        return 2

    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    proc = sandbox_lib.start_app(SBX)
    try:
        ready, ws_url, why = sandbox_lib.wait_cdp(CDP_PORT, 60.0, proc)
        if not ready:
            infra("R0 CDP 就绪", why)
            return 2
        ok("R0 CDP 就绪", why)
        sandbox_lib.resize_app_window("memoc", 1280, 820)
        time.sleep(1.0)

        probe, exceptions, console_errors, app_log = asyncio.run(_probe_and_judge(ws_url))
        if probe is None:
            bad("R1 读取页面 DOM", "页面读不到（CDP 会话失败）")
            return 1

        all_ok = True
        results = judge(probe, exceptions, console_errors) + judge_renderer(app_log)
        for name, passed, detail in results:
            if passed:
                ok(name, detail)
            else:
                bad(name, detail)
                all_ok = False
        return 0 if all_ok else 1
    finally:
        try:
            proc.terminate()
        except Exception:  # noqa: BLE001
            pass
        time.sleep(1.5)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_mem_guard.py —— 真机验证「渲染进程内存高水位 ⇒ 页面主动降级」的 C++→JS 链路。

为什么需要它（真实事故，2026-11-01）：
    4.5 小时长会话把渲染进程工作集撑到 2.8GB ⇒ 被系统 OOM 打死 ⇒ 页面直接崩。
    事后能做的只有记日志（崩溃时刻、终止原因）；**崩溃前**其实是可以救的 ——
    只要页面提前知道「内存水位高了」，主动把展开的思考全文/长文本收起、把轮次窗口收窄，
    渲染进程的内存就能回落，不至于走到被 OOM 打死那一步。

链路（本闸门要验的就是这条链）：
    C++ 看门狗（每 2 秒巡渲染进程工作集）
      → 越过降级线（默认 1536MB，可用环境变量 MEMOC_RSS_DEGRADE_MB 覆盖）
      → ExecuteJavaScript("window.__memocMemGuard(1, <rssMb>)")
      → 前端 lib/memGuard.js 收到 ⇒ 收起展开内容 + 收窄轮次窗口 + 弹提示

验什么（真机：起应用 ⇒ 读日志 + 读页面）：
    M1 看门狗判定出高水位（cef_app.log 里有「≥ 降级线 … ⇒ 通知页面降级」）
    M2 页面装了接入口（window.__memocMemGuard 是函数）
    M3 前端真的收到了事件（window.__memocMemGuardState().high === true）
    M4 页面重载后状态补推回来（早期事件不丢：OnLoadEnd 会再推一次当前状态）
    M5 对照组：默认阈值下**不误报**（同样的应用，high === false）

三态：PASS(0) / FAIL(1) / INFRA_MISSING(2)。
跑法：python test/scripts/verify_mem_guard.py
约束：不碰用户真实工作区 —— 全程跑在 tmp/sbx_memg 隔离沙箱里（专用 CDP 端口 9365）。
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
from tasksteps_lib import _attach, _eval, bad, infra, log, ok  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_memg")
CDP_PORT = 9365
APP_LOG = os.path.join(SBX, "cef_app.log")

# 强制触发用的降级线（MB）：渲染进程工作集正常就有几十上百 MB ⇒ 16MB 必过。
#   🔴 为什么用环境变量而不是改代码：闸门不该为了自己能跑而改产品默认值。
LOW_DEGRADE_MB = 16

# [rsp] renderer rss=123MB ≥ 降级线 16MB ⇒ 通知页面降级
RE_DEGRADE = re.compile(r"\[rsp\] renderer rss=(\d+)MB ≥ 降级线 (\d+)MB ⇒ 通知页面降级")
# [rsp] renderer rss=123MB 已回落 ⇒ 通知页面解除降级
RE_RECOVER = re.compile(r"\[rsp\] renderer rss=(\d+)MB 已回落 ⇒ 通知页面解除降级")

# 页面里的取状态表达式（前端 lib/memGuard.js 装的 window.__memocMemGuardState）。
STATE_JS = (
    "(() => { const f = window.__memocMemGuardState;"
    " if (typeof f !== 'function') return JSON.stringify({ ready: false });"
    " const s = f();"
    " return JSON.stringify({ ready: true, high: !!s.high, rssMb: s.rssMb }); })()")
# 接入口是否存在（包成 JSON 字符串：page_eval 只会 JSON.parse）。
ENTRY_JS = "(() => JSON.stringify(typeof window.__memocMemGuard))()"


def read_log():
    """读应用日志全文；读不到返回空串。"""
    try:
        with open(APP_LOG, "r", encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def log_lines():
    """日志按行切分。"""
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


async def _eval_once(ws_url, js):
    """attach 到页面求值一次 → (结果串, 错误说明)。"""
    import websockets
    async with websockets.connect(ws_url, max_size=8 * 1024 * 1024,
                                 ping_interval=None) as ws:
        sid = await _attach(ws)
        if not sid:
            return None, "attach 不到页面 target"
        v, e = await _eval(ws, sid, js, 11)
        if v is None:
            return None, "求值失败：%s" % e
        return v, ""


def page_eval(ws_url, js, deadline_s=20.0):
    """在页面上求值（带重试）→ (解析后的 dict, 说明)。"""
    t0 = time.time()
    last = "超时没探到"
    while time.time() - t0 < deadline_s:
        try:
            v, err = asyncio.run(_eval_once(ws_url, js))
        except Exception as ex:  # noqa: BLE001 —— CDP 断了要能重试
            v, err = None, "CDP 异常：%s" % ex
        if v is None:
            last = err or "读不到"
        else:
            try:
                return json.loads(v), ""
            except Exception:  # noqa: BLE001
                last = "返回不是 JSON：%s" % v
        time.sleep(1.0)
    return {}, last


def start_sandbox(extra_env, cdp_port):
    """起沙箱应用 ⇒ (proc, ws_url, 说明)；起不来返回 (None, None, 原因)。"""
    sandbox_lib.kill_sandbox_procs(SBX, cdp_port)
    sandbox_lib.make_sandbox(SRC, SBX, cdp_port)
    proc = sandbox_lib.start_app(SBX, extra_env=extra_env)
    ready, ws_url, why = sandbox_lib.wait_cdp(cdp_port, 60.0, proc)
    if not ready:
        return None, None, why
    return proc, ws_url, why


def stop_sandbox(proc, cdp_port):
    """收干净沙箱（主程序 + CEF 子进程）。"""
    sandbox_lib.kill_sandbox_procs(SBX, cdp_port)
    if proc is not None:
        try:
            proc.terminate()
        except Exception:  # noqa: BLE001
            pass


def scenario_low(ws_url):
    """低阈值场景 ⇒ 降级链路要通 ⇒ [(判定名, 是否通过, 说明)]。"""
    out = []
    line, timed_out = wait_for(r"\[rsp\] renderer rss=(\d+)MB ≥ 降级线", 40.0, "高水位判定")
    hit = RE_DEGRADE.search(line or "")
    if timed_out or not hit:
        out.append(("M1 看门狗判定出高水位", False,
                    "40 秒内没有「≥ 降级线 ⇒ 通知页面降级」⇒ 判定逻辑没跑起来"))
    else:
        out.append(("M1 看门狗判定出高水位", True,
                    "rss=%sMB ≥ 降级线 %sMB" % (hit.group(1), hit.group(2))))

    entry, _ = page_eval(ws_url, ENTRY_JS)
    if entry == "function":
        out.append(("M2 页面装了接入口", True, "window.__memocMemGuard 是函数"))
    else:
        out.append(("M2 页面装了接入口", False,
                    "window.__memocMemGuard 类型=%r ⇒ C++ 没地方推事件" % entry))

    st, why = page_eval(ws_url, STATE_JS)
    if st.get("ready") and st.get("high"):
        out.append(("M3 前端真的收到了降级事件", True,
                    "high=%s rssMb=%s" % (st.get("high"), st.get("rssMb"))))
    else:
        out.append(("M3 前端真的收到了降级事件", False,
                    "前端状态=%s（%s）⇒ C++→JS 的推送没落到页面上" % (st, why)))

    # M4：页面重载 ⇒ OnLoadEnd 会把当前状态再推一次 ⇒ 早期事件不丢。
    try:
        asyncio.run(_eval_once(ws_url, "location.reload()"))
    except Exception:  # noqa: BLE001 —— 重载后 CDP 会断，属正常
        pass
    time.sleep(6.0)
    st2, why2 = page_eval(ws_url, STATE_JS, deadline_s=30.0)
    if st2.get("ready") and st2.get("high"):
        out.append(("M4 重载后状态补推回来", True,
                    "重载后 high=%s rssMb=%s" % (st2.get("high"), st2.get("rssMb"))))
    else:
        out.append(("M4 重载后状态补推回来", False,
                    "重载后前端状态=%s（%s）⇒ 页面错过的事件补不回来" % (st2, why2)))
    return out


def scenario_default(ws_url):
    """默认阈值场景 ⇒ 不该误报 ⇒ [(判定名, 是否通过, 说明)]。"""
    out = []
    st, why = page_eval(ws_url, STATE_JS, deadline_s=30.0)
    if st.get("ready") and not st.get("high"):
        out.append(("M5 默认阈值下不误报", True, "high=false rssMb=%s" % st.get("rssMb")))
    else:
        out.append(("M5 默认阈值下不误报", False,
                    "前端状态=%s（%s）⇒ 正常水位下也报降级" % (st, why)))
    degraded = RE_DEGRADE.search(read_log() or "")
    if degraded:
        out.append(("M5 默认阈值下不误报", False,
                    "默认阈值下却出现了降级判定：%s" % degraded.group(0)))
    else:
        out.append(("M5 默认阈值下不误报", True, "日志里没有降级判定"))
    return out


def main():
    log("=== verify_mem_guard（真机：内存高水位 ⇒ 页面主动降级）===")
    log("exe     = %s" % os.path.join(SBX, "memoc.exe"))
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        infra("前置：build/release/memoc.exe 存在", "先跑 scripts/build.ps1 -Config Release")
        return 2

    results = []
    proc = None
    try:
        env_low = {"MEMOC_RSS_DEGRADE_MB": str(LOW_DEGRADE_MB)}
        proc, ws_url, why = start_sandbox(env_low, CDP_PORT)
        if not proc:
            infra("前置：沙箱应用起来了吗", why)
            return 2
        log("CDP     = %s（低阈值 %dMB）" % (why, LOW_DEGRADE_MB))
        results.extend(scenario_low(ws_url))
    finally:
        stop_sandbox(proc, CDP_PORT)

    proc = None
    try:
        proc, ws_url, why = start_sandbox(None, CDP_PORT)
        if not proc:
            infra("前置：对照组沙箱应用起来了吗", why)
            return 2
        log("CDP     = %s（默认阈值）" % why)
        time.sleep(6.0)
        results.extend(scenario_default(ws_url))
    finally:
        stop_sandbox(proc, CDP_PORT)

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

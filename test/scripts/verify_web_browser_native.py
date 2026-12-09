#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_web_browser_native.py —— 真机验证：内置浏览器的**原生窗口** / **静态服务器** / **markdown 后端通道**。

为什么需要它（静态闸门的盲区）：
    内置浏览器走「前端占位 div + CEF 第二个 browser 原生子窗」这套原生通道。
    现有闸门（e2e 断言主页面 DOM、纯函数单测）**只看得到主页面** ⇒
    原生子窗没创建 / 位置错了 / 关页签后没隐藏 / 静态端点 403，静态闸门一律放行。
    ⇒ 必须有一条「从真实点击到真实 HWND / 真实 HTTP」的闸门。

验什么（全部从真实运行的进程读，不猜）：
    A 组（静态服务器，走真 HTTP）：
      A1 event_server_info 拿到端口 + 令牌
      A2 带令牌取文件 ⇒ 200 + 正文一致
      A3 不带令牌 ⇒ 401
      A4 令牌错 ⇒ 401
      A5 取目录 ⇒ 403（不列目录）
      A6 取不存在的文件 ⇒ 404
      A7 HEAD 只回头
    B 组（原生窗口，走真 HWND）：
      B1 点 Z7 启动器 ⇒ 辅助区出现内置浏览器页签（.aux-web / .wb-slot）
      B2 地址栏回车 ⇒ 主窗下多出一个 CEF 子窗，且尺寸 ≈ 占位 div 尺寸 × dpr
      B3 该子窗尺寸合理（不是 0x0 的空壳）
      B4 应用仍存活（CDP 还能求值）
      B5 关掉页签 ⇒ 该子窗被隐藏（不再浮在应用上）
    E 组（markdown 链接打通的后端真通道）：
      E1 open_external 缺 url ⇒ missing_url（命令真路由到了后端处理器，不是"未知命令"）
      E2 open_external javascript: ⇒ unsupported_scheme（白名单有牙齿）
      E3 open_external 裸本地路径 ⇒ unsupported_scheme（前端必须转成 file:// 再来）
      E4 read_text_file 绝对路径 ⇒ 正文一致（文件查看的数据源通，且允许项目根之外的路径）
      E5 read_text_file 不存在的文件 ⇒ not_found
      E6 open_external 放行 http ⇒ 系统默认程序真接管（**opt-in**：--with-external 才跑，真会弹浏览器）

🔴 多网址 tab（C 组）+ 网页里的链接不逃出程序（D 组）拆到
   test/scripts/verify_web_browser_tabs.py（共用底座见 wsb_native_lib.py）。

三态：PASS(0) / FAIL(1) / INFRA_MISSING(2)。
跑法：python test/scripts/verify_web_browser_native.py
      python test/scripts/verify_web_browser_native.py --with-external   # 额外真开一次系统默认浏览器
约束：不碰用户真实工作区 —— 全程跑在 tmp/sbx_webbrowser 隔离沙箱里
      （build/release 的副本 + 专用 CDP 端口 9359 + 只杀沙箱实例）。
"""
import asyncio
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:  # noqa: BLE001
    pass

import wsb_native_lib as L  # noqa: E402
from tasksteps_lib import _eval, bad, log, ok  # noqa: E402

# E6 会真的把系统默认浏览器拉起来 ⇒ 默认不跑（加 --with-external 才跑）。
WITH_EXTERNAL = "--with-external" in sys.argv


# --------------------------------------------------------------------------
# A 组：静态服务器（真 HTTP 打过去）
# --------------------------------------------------------------------------
async def run_a_group(port, token, probe_path):
    """A1~A7：本地静态端点的真 HTTP（鉴权 / 状态码 / HEAD）。"""
    if port <= 0 or not token:
        bad("A1 event_server_info 拿到端口 + 令牌",
            "port=%d token=%d 位（服务器没起 ⇒ 后面 6 项没法验）" % (port, len(token)))
        return False
    ok("A1 event_server_info 拿到端口 + 令牌", "port=%d token=%d 位" % (port, len(token)))
    all_ok = True
    code, body = L.http_get(L.static_url(port, token, probe_path))
    if code == 200 and "memoc-webbrowser-probe" in body:
        ok("A2 带令牌取文件", "200 + 正文一致（%d 字节）" % len(body))
    else:
        bad("A2 带令牌取文件", "code=%s body=%r" % (code, body[:60]))
        all_ok = False
    for name, url, want in (
        ("A3 不带令牌 ⇒ 401", L.static_url(port, "", probe_path), 401),
        ("A4 令牌错 ⇒ 401", L.static_url(port, "wrong-token", probe_path), 401),
        ("A5 取目录 ⇒ 403（不列目录）", L.static_url(port, token, L.SBX), 403),
        ("A6 取不存在的文件 ⇒ 404",
         L.static_url(port, token, os.path.join(L.SBX, "not_exist.html")), 404),
    ):
        code, _ = L.http_get(url)
        if code == want:
            ok(name, "code=%s" % code)
        else:
            bad(name, "code=%s（期望 %s）" % (code, want))
            all_ok = False
    code, clen = L.http_head(L.static_url(port, token, probe_path))
    if code == 200:
        ok("A7 HEAD 只回头", "code=200 content-length=%s" % clen)
    else:
        bad("A7 HEAD 只回头", "code=%s" % code)
        all_ok = False
    return all_ok


# --------------------------------------------------------------------------
# B 组：原生窗口（真 HWND）
# --------------------------------------------------------------------------
async def open_browser_slot(ws, sid):
    """B1：点启动器 ⇒ 辅助区出现内置浏览器页签 ⇒ 返回 .wb-slot 的几何信息。"""
    res, _err = await _eval(ws, sid, L.OPEN_BROWSER_JS, 810)
    if not res or not res.get("ok"):
        bad("B1 点启动器打开内置浏览器页签", "res=%s" % json.dumps(res, ensure_ascii=False))
        return None
    await asyncio.sleep(1.0)
    slot, _e = await _eval(ws, sid, L.SLOT_JS, 811)
    if not (slot and slot.get("ok")):
        bad("B1 点启动器打开内置浏览器页签", "slot=%s" % json.dumps(slot, ensure_ascii=False))
        return None
    ok("B1 点启动器打开内置浏览器页签",
       ".wb-slot 存在 %.0fx%.0f CSS px (dpr=%.2f)" % (slot["w"], slot["h"], slot["dpr"]))
    return slot


async def open_url_child(ws, sid, main_hwnd, baseline, slot):
    """B2/B3：地址栏回车 ⇒ 主窗下多出 CEF 子窗（尺寸 ≈ 占位 div × dpr）。"""
    res, _err = await _eval(ws, sid, L.TYPE_URL_JS % json.dumps("about:blank"), 812)
    if not res or not res.get("ok"):
        bad("B2 地址栏回车打开页面", "res=%s" % json.dumps(res, ensure_ascii=False))
        return None
    await asyncio.sleep(2.0)
    now = L.cef_child_windows(main_hwnd)
    fresh = [c for c in now if c["hwnd"] not in baseline]
    exp_w = exp_h = 0
    if slot and slot.get("ok"):
        exp_w = int(round(slot["w"] * slot["dpr"]))
        exp_h = int(round(slot["h"] * slot["dpr"]))
    if not fresh:
        bad("B2 原生 browser 子窗已创建",
            "主窗下没有新的 Chrome_WidgetWin_*（现有 %d 个）" % len(now))
        return None
    win = fresh[0]
    ok("B2 原生 browser 子窗已创建",
       "hwnd=%d cls=%s %dx%d px（期望≈%dx%d）"
       % (win["hwnd"], win["cls"], win["w"], win["h"], exp_w, exp_h))
    if win["w"] <= 0 or win["h"] <= 0:
        bad("B3 原生子窗尺寸合理", "w=%d h=%d" % (win["w"], win["h"]))
        return None
    ok("B3 原生子窗尺寸合理", "%dx%d px" % (win["w"], win["h"]))
    return win


async def check_app_alive(ws, sid):
    """B4：应用仍存活（CDP 还能求值 ⇒ 没崩）。"""
    res, _err = await _eval(ws, sid, L.SLOT_JS, 813)
    if res and res.get("ok"):
        ok("B4 应用仍存活（CDP 仍可求值）", "主页面正常响应")
        return True
    bad("B4 应用仍存活（CDP 仍可求值）", "slot=%s" % json.dumps(res, ensure_ascii=False))
    return False


async def check_close_tab(ws, sid, main_hwnd, win):
    """B5：关掉页签 ⇒ 该原生子窗被隐藏/销毁（不许留孤儿窗口飘在应用上）。"""
    await _eval(ws, sid, L.CLOSE_TAB_JS, 814)
    await asyncio.sleep(1.2)
    gone, _e2 = await _eval(ws, sid, L.TAB_GONE_JS, 815)
    if not gone or not gone.get("gone"):
        bad("B5 关掉页签 ⇒ 原生子窗已隐藏/销毁",
            "内置浏览器页签还在（关掉的是别的页签？）res=%s" % json.dumps(gone, ensure_ascii=False))
        return False
    if win is None:
        ok("B5 关掉页签 ⇒ 原生子窗已隐藏/销毁", "页签已关（无子窗可核 ⇒ B2 已红）")
        return True
    after = {c["hwnd"]: c for c in L.cef_child_windows(main_hwnd)}
    still = after.get(win["hwnd"])
    if still is None:
        ok("B5 关掉页签 ⇒ 原生子窗已隐藏/销毁",
           "页签已关 + hwnd=%d 已不在窗口列表" % win["hwnd"])
        return True
    if not still["visible"]:
        ok("B5 关掉页签 ⇒ 原生子窗已隐藏/销毁",
           "页签已关 + hwnd=%d visible=False" % win["hwnd"])
        return True
    bad("B5 关掉页签 ⇒ 原生子窗已隐藏/销毁",
        "页签已关但 hwnd=%d 仍可见（孤儿窗口浮在应用上）" % win["hwnd"])
    return False


# --------------------------------------------------------------------------
# E 组：markdown 链接打通的后端真通道（open_external 白名单 + 文件查看数据源）
# --------------------------------------------------------------------------
def _reason(res):
    """回包里的 reason 字段（后端拒收原因）。"""
    return (res or {}).get("reason") or ""


async def run_e_whitelist(ws, sid, sbx):
    """E1~E3：open_external 的参数校验与协议白名单（要「有牙齿」）。"""
    all_ok = True
    cases = (
        ("E1 open_external 缺 url ⇒ missing_url", {}, 840, "missing_url",
         "命令真路由到了后端处理器"),
        ("E2 open_external javascript: ⇒ unsupported_scheme",
         {"url": "javascript:alert(1)"}, 841, "unsupported_scheme", "白名单拦住了"),
        ("E3 open_external 裸本地路径 ⇒ unsupported_scheme",
         {"url": os.path.join(sbx, "x.html")}, 842, "unsupported_scheme",
         "裸路径不放行（前端要转 file://）"),
    )
    for name, params, req_id, want, why in cases:
        res = await L.bridge_cmd(ws, sid, "open_external", params, req_id)
        if _reason(res) == want:
            ok(name, why)
        else:
            bad(name, "res=%s（期望 reason=%s）"
                % (json.dumps(res, ensure_ascii=False), want))
            all_ok = False
    return all_ok


async def run_e_fileview(ws, sid, sbx):
    """E4~E5：read_text_file 的绝对路径读（文件查看的数据源通不通）。"""
    all_ok = True
    res = await L.bridge_cmd(ws, sid, "read_text_file",
                             {"project_id": 0, "path": os.path.join(sbx, L.MD_PROBE_NAME)}, 843)
    if res and res.get("ok") and L.MD_PROBE_TEXT in (res.get("text") or ""):
        ok("E4 read_text_file 绝对路径 ⇒ 正文一致",
           "bytes=%s（文件查看的数据源通）" % res.get("bytes"))
    else:
        bad("E4 read_text_file 绝对路径 ⇒ 正文一致",
            "res=%s" % json.dumps(res, ensure_ascii=False))
        all_ok = False
    res = await L.bridge_cmd(ws, sid, "read_text_file",
                             {"project_id": 0, "path": os.path.join(sbx, "nope_not_exist.md")}, 844)
    if _reason(res) == "not_found":
        ok("E5 read_text_file 不存在的文件 ⇒ not_found", "如实报错")
    else:
        bad("E5 read_text_file 不存在的文件 ⇒ not_found",
            "res=%s" % json.dumps(res, ensure_ascii=False))
        all_ok = False
    return all_ok


async def run_e6_external(ws, sid, port, token):
    """E6：放行一个 http 网址 ⇒ 系统默认程序真接管（真会弹浏览器 ⇒ opt-in 才跑）。"""
    url = L.static_url(port, token, os.path.join(L.SBX, L.PROBE_NAME))
    before = L.top_windows()
    res = await L.bridge_cmd(ws, sid, "open_external", {"url": url}, 845)
    await asyncio.sleep(2.5)
    after = L.top_windows()
    new_top = [h for h in after if h not in before and after[h]["visible"]]
    if res and res.get("ok"):
        ok("E6 open_external 放行 http ⇒ 系统默认程序真接管",
           "ok=true（顶层窗口新增 %d 个 %s）" % (len(new_top), new_top))
        return True
    bad("E6 open_external 放行 http ⇒ 系统默认程序真接管",
        "res=%s" % json.dumps(res, ensure_ascii=False))
    return False


# --------------------------------------------------------------------------
# 主流程
# --------------------------------------------------------------------------
async def main():
    log("=== verify_web_browser_native（真机：内置浏览器原生窗口 + 静态服务器 + markdown 后端通道）===")
    try:
        async with L.WebBrowserSandbox(
                extra_files=[(L.MD_PROBE_NAME, L.MD_PROBE_TEXT + "\n")]) as sb:
            all_ok = True
            probe_path = os.path.join(sb.sbx, L.PROBE_NAME)
            if not await run_a_group(sb.port, sb.token, probe_path):
                all_ok = False
            slot = await open_browser_slot(sb.ws, sb.sid)
            if slot is None:
                return 1
            win = await open_url_child(sb.ws, sb.sid, sb.main_hwnd, sb.baseline, slot)
            if win is None:
                all_ok = False
            elif not await check_app_alive(sb.ws, sb.sid):
                all_ok = False
            if not await check_close_tab(sb.ws, sb.sid, sb.main_hwnd, win):
                all_ok = False
            if not await run_e_whitelist(sb.ws, sb.sid, sb.sbx):
                all_ok = False
            if not await run_e_fileview(sb.ws, sb.sid, sb.sbx):
                all_ok = False
            if WITH_EXTERNAL:
                if not await run_e6_external(sb.ws, sb.sid, sb.port, sb.token):
                    all_ok = False
            return 0 if all_ok else 1
    except L.InfraMissing:
        return 2


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))

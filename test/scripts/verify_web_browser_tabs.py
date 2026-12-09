#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_web_browser_tabs.py —— 真机验证：内置浏览器的**多网址 tab** 与**外链不逃出程序**。

为什么单独一个脚本：
    原 verify_web_browser_native.py 一把塞了「静态服务器 / 原生窗口 / 多网址 tab / 外链策略 /
    markdown 后端通道」五组断言 ⇒ 文件顶破 30KB 红线（AGENTS.md 三·代码规则）⇒ 按业务域拆开：
    本脚本管 **tab 生命周期 + 外链策略**，静态服务器与 markdown 后端通道留在 native 脚本。
    两条脚本共用同一份底座（wsb_native_lib.py：Win32 窗口 / CDP / HTTP / JS 片段 / 沙箱）。

验什么（全部从真实运行的进程读，不猜）：
    S 组（前置）：
      S1 点启动器 ⇒ 内置浏览器页签出现；地址栏回车 ⇒ 主窗下多出一个原生 browser 子窗
    C 组（多网址 tab）：
      C1 点「+」⇒ 网址 tab 变成 2 颗
      C2 第二个网址 ⇒ 多出一个原生 browser 子窗
      C3 同一时刻只有激活的那个可见
      C4 切回第一个网址 tab ⇒ 可见的原生子窗仍是 1 个
      C5 切 tab 不改 tab 数量
    D 组（🔴 网页里的链接不逃出程序 + tab 生命周期）：
      D1 打开带 target=_blank 链接的本地页 ⇒ 点链接（CDP 真实点击，带用户手势）
      D2 🔴 没有**新增顶层窗口** ⇒ 没被系统默认浏览器接管（CEF 旧默认行为会外泄）
      D3 目标页已在内置浏览器里加载（弹窗变成了程序内的 tab）
      D4 主窗下多出一个原生子窗 ⇒ 弹窗变成了内置浏览器里的新 tab
      D5 前端页签条 +1 ⇒ 前端通过 web_tabs 事件知道了这个后端开的 tab
      D6 🔴 关掉外链新开的 tab ⇒ **原页面仍然活着**（关一个 browser 不能连带把另一个的
          渲染进程带走 ⇒ 原页面变空白）
      D7 关掉外链新开的 tab ⇒ 原生子窗只剩 1 个可见
      D8 🔴 第 2 个外链起**在当前页面打开**（不再新开 tab ⇒ tab 数不增长）
      D9 🔴 关掉一个**还在创建**的 tab ⇒ 状态机收口正确（不崩 / tab 不复活 / 无残留原生子窗）
      D10 🔴 同一个 tab id 立刻重开 ⇒ 能开出来（前端 id 是「当前最大 + 1」⇒ 会复用）

三态：PASS(0) / FAIL(1) / INFRA_MISSING(2)。
跑法：python test/scripts/verify_web_browser_tabs.py
约束：不碰用户真实工作区 —— 全程跑在 tmp/sbx_webbrowser_tabs 隔离沙箱里
      （build/release 的副本 + 专用 CDP 端口 9360 + 只杀沙箱实例）。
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

# 🔴 本脚本用**自己的**沙箱目录与 CDP 端口 ⇒ 与 native 脚本互不踩（可并行跑）。
SBX_DIR = os.path.join(L.ROOT, "tmp", "sbx_webbrowser_tabs")
CDP_PORT = 9360


# --------------------------------------------------------------------------
# S 组：前置（打开内置浏览器 + 载入第一个网址）
# --------------------------------------------------------------------------
async def open_first_tab(ws, sid, main_hwnd, baseline):
    """S1：点启动器 + 地址栏回车 ⇒ 第一个网址 tab 与它的原生子窗都到位。"""
    res, _err = await _eval(ws, sid, L.OPEN_BROWSER_JS, 810)
    if not res or not res.get("ok"):
        bad("S1 打开内置浏览器并载入第一个网址",
            "res=%s" % json.dumps(res, ensure_ascii=False))
        return False
    await asyncio.sleep(1.0)
    res, _err = await _eval(ws, sid, L.TYPE_URL_JS % json.dumps("about:blank"), 812)
    if not res or not res.get("ok"):
        bad("S1 打开内置浏览器并载入第一个网址",
            "res=%s" % json.dumps(res, ensure_ascii=False))
        return False
    await asyncio.sleep(2.0)
    fresh = [c for c in L.cef_child_windows(main_hwnd) if c["hwnd"] not in baseline]
    if not fresh:
        bad("S1 打开内置浏览器并载入第一个网址",
            "主窗下没有新的 Chrome_WidgetWin_* ⇒ 内置浏览器没起来")
        return False
    ok("S1 打开内置浏览器并载入第一个网址",
       "原生子窗 hwnd=%d" % fresh[0]["hwnd"])
    return True


# --------------------------------------------------------------------------
# C 组：多网址 tab（一个网址 = 一个原生 browser）
# --------------------------------------------------------------------------
async def run_c_group(ws, sid, main_hwnd, baseline):
    """C1~C5：页签条新建 / 切换 / 数量 / 可见性。"""
    all_ok = True
    await _eval(ws, sid, L.NEW_TAB_JS, 820)
    await asyncio.sleep(1.2)
    count1, _c1 = await _eval(ws, sid, L.TAB_COUNT_JS, 821)
    if count1 and count1.get("tabs") == 2:
        ok("C1 点「+」⇒ 网址 tab 变成 2 颗",
           "tabs=%s closes=%s" % (count1.get("tabs"), count1.get("closes")))
    else:
        bad("C1 点「+」⇒ 网址 tab 变成 2 颗",
            "count=%s" % json.dumps(count1, ensure_ascii=False))
        all_ok = False

    await _eval(ws, sid, L.TYPE_URL_JS % json.dumps("about:blank"), 822)
    await asyncio.sleep(2.0)
    fresh2 = [c for c in L.cef_child_windows(main_hwnd) if c["hwnd"] not in baseline]
    if len(fresh2) < 2:
        bad("C2 第二个网址 ⇒ 多出一个原生 browser 子窗", "原生子窗只有 %d 个" % len(fresh2))
        return False
    ok("C2 第二个网址 ⇒ 多出一个原生 browser 子窗",
       "原生子窗 %d 个（%s）" % (len(fresh2), ", ".join(str(c["hwnd"]) for c in fresh2)))
    vis = [c["hwnd"] for c in fresh2 if c["visible"]]
    if len(vis) == 1:
        ok("C3 同一时刻只有激活的那个可见", "可见子窗 %s" % vis)
    else:
        bad("C3 同一时刻只有激活的那个可见", "可见子窗 %s（期望 1 个）" % vis)
        all_ok = False

    await _eval(ws, sid, L.TAB_CLICK_JS % 0, 823)
    await asyncio.sleep(1.2)
    after2 = {c["hwnd"]: c for c in L.cef_child_windows(main_hwnd)}
    vis2 = [h for h, c in after2.items() if c["visible"] and h not in baseline]
    if len(vis2) == 1:
        ok("C4 切回第一个网址 tab ⇒ 可见的原生子窗仍是 1 个", "可见子窗 %s" % vis2)
    else:
        bad("C4 切回第一个网址 tab ⇒ 可见的原生子窗仍是 1 个", "可见子窗 %s（期望 1 个）" % vis2)
        all_ok = False

    await _eval(ws, sid, L.TAB_CLICK_JS % 1, 824)
    await asyncio.sleep(1.2)
    count2, _c2 = await _eval(ws, sid, L.TAB_COUNT_JS, 825)
    if count2 and count2.get("tabs") == 2:
        ok("C5 切 tab 不改 tab 数量", "count=%s" % json.dumps(count2, ensure_ascii=False))
    else:
        bad("C5 切 tab 不改 tab 数量", "count=%s" % json.dumps(count2, ensure_ascii=False))
        all_ok = False
    return all_ok


# --------------------------------------------------------------------------
# D 组：网页里的链接不逃出程序
# --------------------------------------------------------------------------
async def prepare_link_page(ws, sid, sb):
    """D 组前置：把「整页都是 target=_blank 链接」的本地页载入当前 tab ⇒ 返回子 sessionId。"""
    if sb.port <= 0 or not sb.token:
        # 🔴 静态服务器没起是**产品缺陷**（不是测试环境缺失）⇒ 判 FAIL 而不是 INFRA_MISSING。
        bad("D1 打开带 target=_blank 链接的本地页",
            "静态服务器没起（端口=%d 令牌=%d 位）⇒ 没法用本地页做链接探针"
            % (sb.port, len(sb.token)))
        return None
    target_path = os.path.join(sb.sbx, L.TARGET_NAME)
    target2_path = os.path.join(sb.sbx, L.TARGET2_NAME)
    link_path = os.path.join(sb.sbx, L.LINK_NAME)
    with open(target_path, "w", encoding="utf-8") as fh:
        fh.write(L.TARGET_HTML)
    with open(target2_path, "w", encoding="utf-8") as fh:
        fh.write(L.TARGET2_HTML)
    with open(link_path, "w", encoding="utf-8") as fh:
        fh.write(L.CLICK_LINK_HTML % L.static_url(sb.port, sb.token, target_path))
    url = L.static_url(sb.port, sb.token, link_path)
    await _eval(ws, sid, L.TYPE_URL_JS % json.dumps(url), 830)
    await asyncio.sleep(2.5)
    tgt = await L.find_page_target(ws, L.LINK_NAME, 831)
    csid = await L.attach_page_target(ws, tgt["targetId"], 832) if tgt else None
    if not csid:
        bad("D1 打开带 target=_blank 链接的本地页",
            "找不到该页的 CDP target（内置浏览器的 browser 没暴露？）")
        return None
    ok("D1 打开带 target=_blank 链接的本地页", "子 target 已 attach（session=%s）" % csid)
    return csid


async def check_d2_d5(ws, sid, csid, sb):
    """D2~D5：点链接 ⇒ 不逃出程序 + 变成新 tab + 前端页签条同步。"""
    all_ok = True
    tabs_before, _tb = await _eval(ws, sid, L.TAB_COUNT_JS, 833)
    top_before = L.top_windows()
    kids_before = {c["hwnd"] for c in L.cef_child_windows(sb.main_hwnd)}
    clicked, cerr = await L.eval_child(ws, csid, L.CLICK_LINK_JS, 834)
    if not clicked or not clicked.get("ok"):
        bad("D1 点开 target=_blank 链接", "res=%s err=%s"
            % (json.dumps(clicked, ensure_ascii=False), cerr))
        return False
    await asyncio.sleep(3.0)
    top_after = L.top_windows()
    new_top = [h for h in top_after
               if h not in top_before and top_after[h]["visible"] and h != sb.main_hwnd]
    if new_top:
        bad("D2 点链接没有逃到程序外（顶层窗口没多出新的）",
            "新增可见顶层窗口 %s（cls=%s）⇒ 被系统程序接管了"
            % (new_top, [top_after[h]["cls"] for h in new_top]))
        all_ok = False
    else:
        ok("D2 点链接没有逃到程序外（顶层窗口没多出新的）",
           "顶层窗口数 %d 未变（内置浏览器的原生窗口是主窗的子窗）" % len(top_after))
    pop_tgt = await L.find_page_target(ws, L.TARGET_NAME, 835)
    if pop_tgt:
        ok("D3 链接在程序内打开了（目标页已在内置浏览器里加载）",
           "target=%s" % pop_tgt.get("url", "")[:70])
    else:
        bad("D3 链接在程序内打开了（目标页已在内置浏览器里加载）",
            "找不到加载了目标页的 target ⇒ 链接没在程序内打开")
        all_ok = False
    kids_after = {c["hwnd"] for c in L.cef_child_windows(sb.main_hwnd)}
    fresh3 = kids_after - kids_before
    if fresh3:
        ok("D4 弹窗变成了内置浏览器里的新 tab（多一个原生子窗）", "新增子窗 %s" % sorted(fresh3))
    else:
        bad("D4 弹窗变成了内置浏览器里的新 tab（多一个原生子窗）",
            "主窗下没有新的 Chrome_WidgetWin_*（现有 %d 个）" % len(kids_after))
        all_ok = False
    tabs_after, _ta = await _eval(ws, sid, L.TAB_COUNT_JS, 836)
    before_n = int((tabs_before or {}).get("tabs") or 0)
    after_n = int((tabs_after or {}).get("tabs") or 0)
    if after_n == before_n + 1:
        ok("D5 前端页签条 +1（web_tabs 事件同步到了后端开的 tab）",
           "tabs %d ⇒ %d" % (before_n, after_n))
    else:
        bad("D5 前端页签条 +1（web_tabs 事件同步到了后端开的 tab）",
            "tabs %d ⇒ %d（前端没学到后端开的 tab）" % (before_n, after_n))
        all_ok = False
    return all_ok


async def check_d6_d7(ws, sid, csid, sb):
    """D6/D7：关掉外链新开的 tab ⇒ 原页面仍然活着 + 只剩 1 个可见原生子窗。"""
    all_ok = True
    closed, _c6 = await _eval(ws, sid, L.CLOSE_LAST_TAB_JS, 837)
    if not closed or not closed.get("ok"):
        bad("D6 关掉外链新开的 tab", "res=%s" % json.dumps(closed, ensure_ascii=False))
        return False
    await asyncio.sleep(2.5)
    alive, aerr = await L.eval_child(ws, csid, L.PAGE_ALIVE_JS, 838)
    if alive and alive.get("hasLink") and int(alive.get("textLen") or 0) > 0:
        ok("D6 关掉外链新 tab ⇒ 原页面仍然活着",
           "内容 %d 字 url=%s" % (alive.get("textLen"), str(alive.get("url"))[:60]))
    else:
        bad("D6 关掉外链新 tab ⇒ 原页面仍然活着",
            "res=%s err=%s（原页面变空白了 ⇒ 关一个 browser 连带把另一个的渲染进程带走了）"
            % (json.dumps(alive, ensure_ascii=False), aerr))
        all_ok = False
    vis3 = [c["hwnd"] for c in L.cef_child_windows(sb.main_hwnd)
            if c["visible"] and c["hwnd"] not in sb.baseline]
    if len(vis3) == 1:
        ok("D7 关掉外链新 tab ⇒ 原生子窗只剩 1 个可见", "可见子窗 %s" % vis3)
    else:
        bad("D7 关掉外链新 tab ⇒ 原生子窗只剩 1 个可见", "可见子窗 %s（期望 1 个）" % vis3)
        all_ok = False
    return all_ok


async def check_d8(ws, sid, csid, sb):
    """D8：第 2 个外链起在当前页面打开（不再新开 tab ⇒ tab 数不增长）。"""
    target2_path = os.path.join(sb.sbx, L.TARGET2_NAME)
    await L.eval_child(ws, csid, L.CLICK_LINK_JS, 839)
    await asyncio.sleep(3.0)
    cnt_a, _ca = await _eval(ws, sid, L.TAB_COUNT_JS, 840)
    n_a = int((cnt_a or {}).get("tabs") or 0)
    await L.eval_child(ws, csid, L.INJECT_LINK_JS
                       % json.dumps(L.static_url(sb.port, sb.token, target2_path)), 841)
    await asyncio.sleep(3.5)
    cnt_b, _cb = await _eval(ws, sid, L.TAB_COUNT_JS, 842)
    n_b = int((cnt_b or {}).get("tabs") or 0)
    tgt2 = await L.find_page_target(ws, L.TARGET2_NAME, 843)
    if n_b == n_a and tgt2:
        ok("D8 第 2 个外链起在当前页面打开（不再新开 tab）",
           "tab 数 %d ⇒ %d，且第 2 个目标页已在程序内加载" % (n_a, n_b))
        return True
    bad("D8 第 2 个外链起在当前页面打开（不再新开 tab）",
        "tab 数 %d ⇒ %d，第 2 个目标页 target=%s" % (n_a, n_b, "有" if tgt2 else "没有"))
    return False


# --------------------------------------------------------------------------
# D9/D10：tab 生命周期（关掉「还在创建」的 tab ⇒ 不能留孤儿；同 id 重开要能开出来）
# --------------------------------------------------------------------------
# 🔴 打开与关闭在**同一次求值**里连发 ⇒ 后端收到的两条命令之间 browser 一定还没建出来
#    （CEF 的 OnAfterCreated 是投递到 UI 线程的任务）⇒ 正好命中「Creating 态」这条最危险的路径。
OPEN_CLOSE_JS = r"""
((url, tabId, x, y, w, h) => {
  if (!window.cppBridge) return { ok: false, why: 'no cppBridge' };
  const oa = JSON.stringify({ url: url, tabId: tabId, x: x, y: y, w: w, h: h });
  const ca = JSON.stringify({ ids: String(tabId), active: 0 });
  window.cppBridge('web_open', oa, '', '9101', '0');
  window.cppBridge('web_close', ca, '', '9102', '0');
  return { ok: true };
})(%s, %d, %d, %d, %d, %d)
"""

# 前端的 tab id 是它自己算的「当前最大 + 1」⇒ 关掉最大的那颗后**会复用这个 id** ⇒ 后端必须扛得住。
REOPEN_SAME_ID_JS = r"""
((url, tabId, x, y, w, h) => {
  if (!window.cppBridge) return { ok: false, why: 'no cppBridge' };
  const oa = JSON.stringify({ url: url, tabId: tabId, x: x, y: y, w: w, h: h });
  const ca = JSON.stringify({ ids: String(tabId), active: 0 });
  window.cppBridge('web_open', oa, '', '9111', '0');
  window.cppBridge('web_close', ca, '', '9112', '0');
  window.cppBridge('web_open', oa, '', '9113', '0');
  return { ok: true };
})(%s, %d, %d, %d, %d, %d)
"""


async def slot_rect(ws, sid):
    """当前占位 div 的几何（设备像素）⇒ 新开的 tab 落在同一个位置（别把已有的 tab 挪走）。"""
    slot, _e = await _eval(ws, sid, L.SLOT_JS, 850)
    if slot and slot.get("ok"):
        dpr = float(slot.get("dpr") or 1)
        return {"x": int(slot["x"] * dpr), "y": int(slot["y"] * dpr),
                "w": int(slot["w"] * dpr), "h": int(slot["h"] * dpr)}
    return {"x": 0, "y": 0, "w": 800, "h": 600}


async def check_d9_orphan(ws, sid, sb):
    """D9：关掉一个**还在创建**的 tab ⇒ 状态机收口正确（不崩 / tab 不复活 / 无残留原生子窗）。

    🔴 为什么这条断言**不**直接判「渲染进程少了没」：实测（2026-11-02）没人管的 browser
    在进程外**完全不可见** —— 没有原生子窗（CEF 的子窗是首次显示时才建）、不在 CDP target 列表里、
    渲染进程还会被 Chromium 与同站页面**复用** ⇒ 外部数不出来。
    ⇒ 「没人管的 browser 会不会留下」的回归锁在进程内：
       test/scripts/web_browser_tabs/tab_state_test.cpp（35 条，红绿对照已做）。
    """
    tab_id = 9001
    rect = await slot_rect(ws, sid)
    r0 = L.sandbox_renderer_count(sb.sbx)
    before = {c["hwnd"] for c in L.cef_child_windows(sb.main_hwnd)}
    res, _e = await _eval(ws, sid, OPEN_CLOSE_JS % (json.dumps("about:blank"), tab_id,
                                                    rect["x"], rect["y"], rect["w"], rect["h"]), 851)
    if not res or not res.get("ok"):
        bad("D9 关掉还在创建的 tab ⇒ 状态机收口正确",
            "res=%s" % json.dumps(res, ensure_ascii=False))
        return False
    await asyncio.sleep(4.0)
    r1 = L.sandbox_renderer_count(sb.sbx)
    after = {c["hwnd"] for c in L.cef_child_windows(sb.main_hwnd)}
    state = await L.bridge_cmd(ws, sid, "web_state", {}, 852)
    ids = [int(t.get("id") or 0) for t in ((state or {}).get("tabs") or [])]
    if sorted(after - before):
        bad("D9 关掉还在创建的 tab ⇒ 状态机收口正确",
            "多出原生子窗 %s" % sorted(after - before))
        return False
    if tab_id in ids:
        bad("D9 关掉还在创建的 tab ⇒ 状态机收口正确", "web_state 里还有 tab %d" % tab_id)
        return False
    ok("D9 关掉还在创建的 tab ⇒ 状态机收口正确",
       "无残留子窗，web_state 无 tab %d，渲染进程 %d ⇒ %d" % (tab_id, r0, r1))
    return True


async def check_d10_reuse(ws, sid, sb):
    """D10：关掉还在创建的 tab 后**用同一个 id 立刻重开** ⇒ 能开出来（前端 id 会复用）。"""
    tab_id = 9002
    rect = await slot_rect(ws, sid)
    r0 = L.sandbox_renderer_count(sb.sbx)
    res, _e = await _eval(ws, sid, REOPEN_SAME_ID_JS % (json.dumps("about:blank"), tab_id,
                                                        rect["x"], rect["y"], rect["w"], rect["h"]), 853)
    if not res or not res.get("ok"):
        bad("D10 同一个 id 立刻重开 ⇒ 能开出来",
            "res=%s" % json.dumps(res, ensure_ascii=False))
        return False
    await asyncio.sleep(4.0)
    r1 = L.sandbox_renderer_count(sb.sbx)
    state = await L.bridge_cmd(ws, sid, "web_state", {}, 854)
    tabs = (state or {}).get("tabs") or []
    hit = [t for t in tabs if int(t.get("id") or 0) == tab_id]
    if not hit:
        bad("D10 同一个 id 立刻重开 ⇒ 能开出来", "web_state 里没有 tab %d" % tab_id)
        return False
    ok("D10 同一个 id 立刻重开 ⇒ 能开出来",
       "tab %d 在位，渲染进程 %d ⇒ %d" % (tab_id, r0, r1))
    return True


# --------------------------------------------------------------------------
# 主流程
# --------------------------------------------------------------------------
async def main():
    log("=== verify_web_browser_tabs（真机：内置浏览器多网址 tab + 外链不逃出程序）===")
    try:
        async with L.WebBrowserSandbox(
                extra_files=[(L.TARGET_NAME, L.TARGET_HTML),
                             (L.TARGET2_NAME, L.TARGET2_HTML)],
                sbx_dir=SBX_DIR, cdp_port=CDP_PORT) as sb:
            all_ok = True
            if not await open_first_tab(sb.ws, sb.sid, sb.main_hwnd, sb.baseline):
                return 1
            if not await run_c_group(sb.ws, sb.sid, sb.main_hwnd, sb.baseline):
                all_ok = False
            csid = await prepare_link_page(sb.ws, sb.sid, sb)
            if csid is None:
                return 1
            if not await check_d2_d5(sb.ws, sb.sid, csid, sb):
                all_ok = False
            if not await check_d6_d7(sb.ws, sb.sid, csid, sb):
                all_ok = False
            if not await check_d8(sb.ws, sb.sid, csid, sb):
                all_ok = False
            if not await check_d9_orphan(sb.ws, sb.sid, sb):
                all_ok = False
            if not await check_d10_reuse(sb.ws, sb.sid, sb):
                all_ok = False
            return 0 if all_ok else 1
    except L.InfraMissing:
        return 2


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))

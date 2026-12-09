#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""logpage_probe.py —— 日志页（Z2）的**DOM 探针**：读树 / 读表 / 切页签 / 切视图 + 坐标取点。

从 verify_logpage_db.py 拆出来的独立模块（30KB 红线）：那里还塞着阶段断言与查库，
只把「怎么从页面里取数据」这一层抽到这里，断言与流程仍留在主脚本。

被测需求的 DOM 取数口径见 doc/product/official/app/log_page.md。
"""
import asyncio
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gui_long_cdp  # noqa: E402

# 输入框位置 / 焦点 / 文本（真人路径的第一步）。
# 🔴 自带 w/h：gui_long_cdp.JS_BOX 只回坐标，没有尺寸 ⇒ 用它判「已就绪」会永远拿不到。
JS_BOX = """(() => {
  const el = document.querySelector('textarea.cin');
  if (!el) return null;
  const r = el.getBoundingClientRect();
  return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
           w: r.width, h: r.height };
})()"""
JS_FOCUS = gui_long_cdp.JS_FOCUS
JS_VALUE = gui_long_cdp.JS_VALUE

# Z2 页签「日志」的坐标（外层再真点）。
JS_TAB_LOG = """(() => {
  const bs = Array.from(document.querySelectorAll('.ae-tabs .tab'));
  const b = bs.find((x) => (x.textContent || '').replace(/\\s+/g, '').startsWith('日志'));
  if (!b) return null;
  const r = b.getBoundingClientRect();
  return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) };
})()"""

# 日志表：行（时间/类型/状态/内容）+ 左栏轮次导航 + 空态文案。
JS_LOG_ROWS = """(() => {
  const rows = Array.from(document.querySelectorAll('.lg-body .lrow'))
    .filter((r) => !r.classList.contains('head'))
    .map((r) => ({
      t: (r.querySelector('.lt') || {}).textContent || '',
      k: (r.querySelector('.lk') || {}).textContent || '',
      s: (r.querySelector('.ls') || {}).textContent || '',
      c: (r.querySelector('.lc') || {}).textContent || '',
    }));
  const nav = Array.from(document.querySelectorAll('.lg-nav .ni'))
    .map((e) => (e.textContent || '').replace(/\\s+/g, ' ').trim());
  const empty = (document.querySelector('.lg-body .rempty') || {}).textContent || '';
  return JSON.stringify({ rows: rows, nav: nav, empty: empty.trim() });
})()"""

# 层级树 DOM：消息节点 / 轮次节点 / 明细行 / 占用块 / 左栏导航 / 视图切换按钮。
JS_TREE = """(() => {
  const msgs = Array.from(document.querySelectorAll('.lt-msg')).map((m) => ({
    title: ((m.querySelector('.lt-mtitle') || {}).textContent || '').trim(),
    rounds: Array.from(m.querySelectorAll('.lt-round')).map((r) => ({
      no: ((r.querySelector('.lt-no') || {}).textContent || '').trim(),
      pct: ((r.querySelector('.lt-pct') || {}).textContent || '').trim(),
      num: ((r.querySelector('.lt-num') || {}).textContent || '').trim(),
      dets: Array.from(r.querySelectorAll('.lt-det')).map((d) => ({
        name: ((d.querySelector('.lt-name') || {}).textContent || '').trim(),
        body: ((d.querySelector('.lt-body') || {}).textContent || '').trim(),
        bad: d.classList.contains('bad'),
        col: ((d.querySelector('.lt-name i') || {}).textContent || '').trim(),
      })),
      cgs: r.querySelectorAll('.lt-cg').length,
    })),
    cgs: m.querySelectorAll('.lt-cg').length,
  }));
  const nav = Array.from(document.querySelectorAll('.lg-nav .ni'))
    .map((e) => (e.textContent || '').replace(/\\s+/g, ' ').trim());
  const heads = Array.from(document.querySelectorAll('.lg-nav .ni-h'))
    .map((e) => (e.textContent || '').replace(/\\s+/g, ' ').trim());
  const segs = Array.from(document.querySelectorAll('.lg-bar .seg button'))
    .map((b) => (b.textContent || '').trim());
  const empty = ((document.querySelector('.lg-body .rempty') || {}).textContent || '').trim();
  return JSON.stringify({ msgs: msgs, nav: nav, heads: heads, segs: segs, empty: empty });
})()"""

# 视图切换按钮（层级树 / 平铺）的坐标 —— 真点。
JS_SEG = """(() => {
  const bs = Array.from(document.querySelectorAll('.lg-bar .seg button'));
  const b = bs.find((x) => (x.textContent || '').replace(/\\s+/g, '').includes('%s'));
  if (!b) return null;
  const r = b.getBoundingClientRect();
  return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) };
})()"""

# 明细行「展开原文」按钮的坐标 —— 真点（用户 2026-10-23：展开内容要另起一行、撑满整行宽度）。
JS_TG_POS = """(() => {
  const d = Array.from(document.querySelectorAll('.lt-det')).find((e) => e.querySelector('.lt-tg'));
  if (!d) return null;
  const b = d.querySelector('.lt-tg');
  const r = b.getBoundingClientRect();
  return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) };
})()"""

# 展开块 vs 所在明细行的几何：用来判「另起一行 + 撑满整行宽度」。
JS_OPEN_GEOM = """(() => {
  const d = Array.from(document.querySelectorAll('.lt-det.open')).find((e) => e.querySelector('.lt-open'));
  if (!d) return null;
  const o = d.querySelector('.lt-open');
  const b = d.querySelector('.lt-tg');
  const dr = d.getBoundingClientRect();
  const or = o.getBoundingClientRect();
  const br = b ? b.getBoundingClientRect() : null;
  return JSON.stringify({
    detTop: Math.round(dr.top), detBottom: Math.round(dr.bottom),
    detLeft: Math.round(dr.left), detWidth: Math.round(dr.width),
    tgBottom: br ? Math.round(br.bottom) : 0,
    openTop: Math.round(or.top), openLeft: Math.round(or.left),
    openWidth: Math.round(or.width), openHeight: Math.round(or.height),
  });
})()"""

# 明细行**正文区域**的坐标 —— 真点「行内任意位置」（用户 2026-10-23：整行可点，不必精确点箭头）。
JS_ROW_POS = """(() => {
  const d = Array.from(document.querySelectorAll('.lt-det')).find((e) => e.querySelector('.lt-tg'));
  if (!d) return null;
  const b = d.querySelector('.lt-body');
  if (!b) return null;
  const r = b.getBoundingClientRect();
  return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) };
})()"""

# 该明细行此刻是不是展开着（有 .open 类且有展开块）—— 返回字符串标志（cdp.ev 原样回传值）。
JS_ROW_OPEN = """(() => {
  const d = Array.from(document.querySelectorAll('.lt-det')).find((e) => e.querySelector('.lt-tg'));
  if (!d) return null;
  return (d.classList.contains('open') && d.querySelector('.lt-open')) ? '1' : '0';
})()"""

# 展开块**内部**的坐标 —— 点它不该把这一行收起（要能选字/复制）。
JS_OPEN_INNER_POS = """(() => {
  const d = Array.from(document.querySelectorAll('.lt-det.open')).find((e) => e.querySelector('.lt-open'));
  if (!d) return null;
  const r = d.querySelector('.lt-open').getBoundingClientRect();
  return { x: Math.round(r.left + 8), y: Math.round(r.top + 6) };
})()"""

# 左栏会话行：按 React props 里的 conversation_id 认人（标题可能为空）。
JS_RAIL = """(() => {
  const out = [];
  document.querySelectorAll('.z-it').forEach((e) => {
    const key = Object.keys(e).find((k) => k.startsWith('__reactFiber$')
      || k.startsWith('__reactInternalInstance$'));
    let cid = '', fiber = key ? e[key] : null;
    for (let d = 0; fiber && d < 12; d++) {
      const p = fiber.memoizedProps;
      if (p && p.s && p.s.conversation_id) { cid = p.s.conversation_id; break; }
      fiber = fiber.return;
    }
    const r = e.getBoundingClientRect();
    out.push({ cid: cid, title: e.getAttribute('title') || '',
               x: r.left + r.width / 2, y: r.top + r.height / 2 });
  });
  return JSON.stringify(out);
})()"""

JS_USER_TEXT = """(() => {
  const rows = Array.from(document.querySelectorAll('.conv .msg .mav.u'));
  return rows.map((e) => ((e.parentElement || {}).innerText || '')).join('|');
})()"""


async def click(cdp, x, y):
    """真鼠标点击（CEF 里 el.click() 不触发 React onClick ⇒ 必须走 CDP 事件）。"""
    for kind in ("mousePressed", "mouseReleased"):
        await cdp.call("Input.dispatchMouseEvent",
                       {"type": kind, "x": x, "y": y, "button": "left", "clickCount": 1})
    await asyncio.sleep(0.2)


async def wait_ready(cdp, timeout_s=60):
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        box = await cdp.ev(JS_BOX)
        if box and box.get("w", 0) > 0:
            return box
        await asyncio.sleep(1.0)
    return None


async def open_log_tab(cdp):
    """真点 Z2 的「日志」页签（切过去再读表，避免读到隐藏页的旧渲染）。"""
    for _ in range(3):
        pos = await cdp.ev(JS_TAB_LOG)
        if not pos:
            return False
        await click(cdp, pos["x"], pos["y"])
        await asyncio.sleep(0.6)
        return True
    return False


async def read_log_page(cdp, timeout_s=20):
    """读日志表（等 React 重渲：轮询到有行或到超时）。"""
    deadline = time.time() + timeout_s
    last = {"rows": [], "nav": [], "empty": ""}
    while time.time() < deadline:
        raw = await cdp.ev(JS_LOG_ROWS)
        last = json.loads(raw) if raw else last
        if last.get("rows") or last.get("empty"):
            return last
        await asyncio.sleep(0.8)
    return last


async def read_tree(cdp, timeout_s=20):
    """读层级树（等 React 重渲：轮询到有消息节点或到超时）。"""
    deadline = time.time() + timeout_s
    last = {"msgs": [], "nav": [], "heads": [], "segs": [], "empty": ""}
    while time.time() < deadline:
        raw = await cdp.ev(JS_TREE)
        last = json.loads(raw) if raw else last
        if last.get("msgs") or last.get("empty"):
            return last
        await asyncio.sleep(0.8)
    return last


async def switch_view(cdp, name):
    """真点工具条上的视图切换按钮（层级树 / 平铺）。"""
    pos = await cdp.ev(JS_SEG % name)
    if not pos:
        return False
    await click(cdp, pos["x"], pos["y"])
    await asyncio.sleep(0.8)
    return True

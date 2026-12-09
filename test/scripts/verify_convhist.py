#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_convhist.py —— 「对话历史索引条」端到端（沙箱 + 真 CEF + 真实库快照）。

被测需求（用户 2026-10-21，两轮澄清后的最终形态）：
  ① 竖条**不允许隐藏** —— 常驻；
  ② 宽度 25px；
  ③ **没有边框、没有特殊设定的背景色**；
  ④ 条内是 messagelist 表里的 message 标签（每条消息一个目录条目）；
  ⑤ 点击某个标签 => 对话历史**滚动到那条消息**显示。

为什么要有这条（L2 静态契约查不出的部分）：
  静态契约只能查「代码里写了没」（webui/e2e/convhist.test.mjs），
  查不出「条真的是 25px 吗」「真的有条目吗」「点了到底滚没滚到那条消息」。
  => 必须真起 app、真点、真量 DOM。

数据：把**真实** project.db 用 SQLite backup API 做只读一致快照拷进沙箱
  （真实库开着 WAL => 只拷主库文件会丢数据；全程不写真实工作区）。
  真实库里没有带消息的会话 => 跳过退出 0（不制造假红）。

断言：
  H1 常驻：索引条在 DOM 里且可见（高度 > 0）—— 不是悬停才出现
  H2 宽度 = 25px、高度撑满 ae-body
  H3 无边框、无特殊背景色（computed 口径）
  H4 条目数 = 对话区**用户**消息数（只列用户发的，不含 LLM 回复）
  H4b 每个刻度带 title（悬停知道是哪条提问）
  H9 刻度默认宽 = 18px；命中区高度 ≥ 10px（横杠只有 3px，命中区另算）
  H10 hover 层次：自己 25px / 紧邻上下两条 22px / 其余 18px / 移开收回 18px
  H5 点击**最后**一条标签 => 对话区真的滚过去（scrollTop 变大）+ 落点被标记高亮
  H6 点击**第一条**标签 => 滚回顶部（scrollTop 变小）
  H7 展开/滚动都不改对话区宽度（不挤布局）
  H8 条内条目整列**竖向居中**（上下留白相等且 > 0，不是顶在最上面；
     条内内容超出条高时改为验「贴顶 + 条内可滚」）

前置：build/release 已构建（scripts\\build.ps1 -Config Release，含前端产物）。
用法：python test/scripts/verify_convhist.py
"""
import asyncio
import glob
import json
import os
import sqlite3
import sys
import time
import urllib.request

# 🔴 Windows 控制台是 GBK(936) => 打印 =>/✓/✗ 这类符号会抛 UnicodeEncodeError，
#    脚本**在打印处崩溃**（断言全过也白搭，表现为"莫名其妙的红"）。
#    只降级错误处理、不改编码 => 中文仍正常显示。
for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(errors="replace")
    except Exception:
        pass

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sandbox_lib  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_hist")
REAL_WS = os.path.join(SRC, ".memoc", "workspace")
CDP_PORT = 9376

FAILS = []
CHECKS = [0]


def check(name, ok, detail=""):
    CHECKS[0] += 1
    print("%s  %s%s" % ("PASS" if ok else "FAIL", name, ("  [" + detail + "]") if detail else ""))
    if not ok:
        FAILS.append(name)
    return ok


def log(msg):
    print("  " + msg)


def snapshot_project_dbs():
    """真实 project.db → 沙箱（backup API => 含 WAL 内容）。返回拷贝数量。"""
    n = 0
    for src in glob.glob(os.path.join(REAL_WS, "*", "*", "project.db")):
        rel = os.path.relpath(src, REAL_WS)
        dst = os.path.join(SBX, ".memoc", "workspace", rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        try:
            s = sqlite3.connect("file:%s?mode=ro" % src.replace("\\", "/"), uri=True)
            d = sqlite3.connect(dst)
            try:
                s.backup(d)
                n += 1
            finally:
                s.close()
                d.close()
        except sqlite3.Error as ex:
            log("[snapshot] 跳过 %s: %s" % (src, ex))
    return n


# 左栏会话行（按 React props 里的 conversation_id 认人）。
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
    out.push({cid: cid, title: e.getAttribute('title') || '',
              x: r.left + r.width / 2, y: r.top + r.height / 2});
  });
  return JSON.stringify(out);
})()"""

# 索引条 + 对话区的当前状态（一次读完）。
JS_STATE = """(() => {
  const h = document.querySelector('.conv-hist');
  const items = h ? Array.from(h.querySelectorAll('.conv-hist-item')) : [];
  const ae = document.querySelector('.ae-body');
  const conv = document.querySelector('.conv');
  const scroll = document.querySelector('.conv .scroll');
  const msgs = Array.from(document.querySelectorAll('.conv .msg[data-msg-key]'));
  const userMsgs = Array.from(document.querySelectorAll('.conv .msg[data-msg-role="user"]'));
  const hb = h ? h.getBoundingClientRect() : null;
  const cs = h ? getComputedStyle(h) : null;
  const is = items[0] ? getComputedStyle(items[0]) : null;
  // 横杠刻度的宽度在 ::before 上（按钮本体是透明命中区）=> 量伪元素。
  const dashW = (el) => Math.round(parseFloat(getComputedStyle(el, '::before').width) || 0);
  // 条内条目整列的上下留白：用来判「是不是竖向居中」（而不是顶在最上面）。
  const firstR = items.length ? items[0].getBoundingClientRect() : null;
  const lastR = items.length ? items[items.length - 1].getBoundingClientRect() : null;
  return JSON.stringify({
    exists: !!h,
    hist: hb ? {w: Math.round(hb.width), h: Math.round(hb.height),
                display: cs.display, visibility: cs.visibility,
                border: cs.borderTopWidth + '/' + cs.borderLeftWidth,
                bg: cs.backgroundColor} : null,
    item: is ? {n: items.length, border: is.borderTopWidth, bg: is.backgroundColor,
                text: items.map((b) => b.innerText.trim()),
                titles: items.map((b) => b.getAttribute('title') || ''),
                dash: items.map(dashW),
                on: items.filter((b) => b.classList.contains('on')).length,
                hitH: Math.round(items[0] ? items[0].getBoundingClientRect().height : 0)} : null,
    aeH: ae ? Math.round(ae.getBoundingClientRect().height) : -1,
    convW: conv ? Math.round(conv.getBoundingClientRect().width) : -1,
    scrollTop: scroll ? Math.round(scroll.scrollTop) : -1,
    scrollH: scroll ? Math.round(scroll.scrollHeight) : -1,
    clientH: scroll ? Math.round(scroll.clientHeight) : -1,
    msgs: msgs.length,
    userMsgs: userMsgs.length,
    flashed: msgs.filter((m) => m.classList.contains('msg-flash')).length,
    gapTop: (firstR && hb) ? Math.round(firstR.top - hb.top) : -1,
    gapBottom: (lastR && hb) ? Math.round(hb.bottom - lastR.bottom) : -1,
    contentH: (firstR && lastR) ? Math.round(lastR.bottom - firstR.top) : 0,
    barScrollH: h ? Math.round(h.scrollHeight) : -1,
    barClientH: h ? Math.round(h.clientHeight) : -1
  });
})()"""

JS_CLICK_ITEM = """(idx) => {
  const items = document.querySelectorAll('.conv-hist-item');
  if (!items.length) return 'no-items';
  const el = items[idx < 0 ? items.length + idx : idx];
  if (!el) return 'out-of-range';
  el.click();
  return 'ok';
}"""

JS_SCROLL_TOP = """(() => {
  const s = document.querySelector('.conv .scroll');
  if (!s) return 'no-scroll';
  s.scrollTop = 0;
  return String(s.scrollTop);
})()"""

# 索引条第 idx 个条目的屏幕坐标（idx < 0 = 从末尾数）。
# ⚠ 必须是 **IIFE**：`(() => {...})()`。写成 `(idx) => {...}()` 是语法错误 => 表达式根本不执行
#   （踩过：闸门"点击没反应"其实是自己的 JS 报错，产品实现没问题）。
JS_ITEM_POS = """(idx) => {
  const items = document.querySelectorAll('.conv-hist-item');
  if (!items.length) return null;
  const el = idx < 0 ? items[items.length + idx] : items[idx];
  if (!el) return null;
  const r = el.getBoundingClientRect();
  const x = Math.round(r.left + r.width / 2), y = Math.round(r.top + r.height / 2);
  const hit = document.elementFromPoint(x, y);
  return {x: x, y: y, text: el.innerText.trim(),
          hitTag: hit ? (hit.tagName + '.' + (hit.className || '')) : null,
          isItem: hit === el};
}"""

# 第 i 个刻度的坐标（i 由 Python 填进 %d）—— IIFE，直接执行。
JS_ITEM_AT = """(() => {
  const items = document.querySelectorAll('.conv-hist-item');
  const i = %d;
  if (i < 0 || i >= items.length) return null;
  const el = items[i];
  const r = el.getBoundingClientRect();
  return {x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
          n: items.length};
})()"""

# 每根刻度（::before 横杠）的当前宽度（px）—— 量伪元素，不是量按钮。
JS_DASH = """(() => {
  const items = Array.from(document.querySelectorAll('.conv-hist-item'));
  return JSON.stringify(items.map((el) => {
    const cs = getComputedStyle(el, '::before');
    return Math.round(parseFloat(cs.width) || 0);
  }));
})()"""


async def main():
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    n = snapshot_project_dbs()
    log("[snapshot] 真实库副本 %d 个" % n)
    if not n:
        log("真实库不存在或无 project.db => SKIP（不制造假红）")
        print("\n== verify_convhist：SKIP（无真实库） ==")
        return

    proc = sandbox_lib.start_app(SBX)
    host = None
    for _ in range(45):
        host, _ = sandbox_lib.probe_cdp(CDP_PORT)
        if host:
            break
        time.sleep(1)
    if not host:
        check("沙箱 app 启动 / CDP 就绪", False)
        proc.terminate()
        return
    data = json.loads(urllib.request.urlopen(
        "http://%s:%d/json/list" % (host, CDP_PORT), timeout=5).read())
    page = next(t for t in data if t.get("type") == "page" and "devtools" not in (t.get("url") or ""))
    import websockets
    ws = await websockets.connect(page["webSocketDebuggerUrl"], max_size=64 * 1024 * 1024,
                                  ping_interval=None)
    try:
        await ws.send(json.dumps({"id": 1, "method": "Target.attachToTarget",
                                  "params": {"targetId": page["id"], "flatten": True}}))
        sid = None
        while True:
            msg = json.loads(await ws.recv())
            if msg.get("id") == 1:
                sid = msg["result"]["sessionId"]
                break
        n2 = [10]

        async def call(method, params=None):
            n2[0] += 1
            await ws.send(json.dumps({"id": n2[0], "method": method, "params": params or {},
                                      "sessionId": sid}))
            deadline = time.time() + 20
            while time.time() < deadline:
                msg = json.loads(await ws.recv())
                if msg.get("id") == n2[0]:
                    if "error" in msg:
                        raise RuntimeError("%s 失败: %s" % (method, msg["error"]))
                    return msg.get("result", {})
            return {}

        async def ev(expr):
            r = await call("Runtime.evaluate",
                           {"expression": expr, "returnByValue": True, "awaitPromise": True})
            res = r.get("result", {})
            if "exceptionDetails" in r:
                return "EXC: %s" % json.dumps(r["exceptionDetails"], ensure_ascii=False)[:200]
            return res.get("value")

        async def state():
            raw = await ev(JS_STATE)
            return json.loads(raw) if raw and raw.startswith("{") else {}

        await asyncio.sleep(4)
        # 🔴 页面可见性（2026-10-22 加）：CEF 页面可能是 hidden ⇒ Chromium 冻结动画时钟
        #   ⇒ CSS transition 永不推进 ⇒ 量到的永远是起始宽度（hover 应 25px 却恒 18px）
        #   ⇒ 看着像产品坏了，其实是**页面被隐藏**。先把页面拉成可见再测。
        await sandbox_lib.make_page_visible(call)
        await asyncio.sleep(0.8)
        vis = json.loads(await ev(sandbox_lib.JS_VISIBILITY) or "{}")
        check("H9c. 页面可见（隐藏页冻结动画时钟 ⇒ transition 不推进，量到的永远是起始值）",
              vis.get("vis") == "visible", json.dumps(vis, ensure_ascii=False))
        # 等左栏把真实库的会话列出来
        deadline = time.time() + 45
        rows = []
        while time.time() < deadline:
            rows = json.loads(await ev(JS_RAIL) or "[]")
            if rows:
                break
            await asyncio.sleep(1.0)
        if not check("H0. 左栏有真实库的会话可点", bool(rows), "rows=%d" % len(rows)):
            return

        # 逐个点开，找到**有消息**的那条。
        # 🔴 优先选「用户消息 ≥ 2」的那条：索引条只列 user 行，
        #    至少两条才能验「hover 时紧邻上下两条的宽度层次」。
        target = None
        fallback = None
        for r in rows[:12]:
            for kind in ("mousePressed", "mouseReleased"):
                await call("Input.dispatchMouseEvent",
                           {"type": kind, "x": r["x"], "y": r["y"],
                            "button": "left", "clickCount": 1})
            await asyncio.sleep(2.0)
            st = await state()
            if st.get("msgs", 0) < 2 or st.get("scrollH", 0) <= st.get("clientH", 0) + 20:
                continue
            if st.get("userMsgs", 0) >= 2:
                target = (r, st)
                break
            if fallback is None:
                fallback = (r, st)
        if target is None:
            target = fallback
        if not check("H0b. 找到有消息且可滚动的会话", target is not None):
            return

        st = target[1]
        hist = st.get("hist") or {}
        item = st.get("item") or {}
        check("H1. 索引条常驻在 DOM 里且可见", st.get("exists") and hist.get("h", 0) > 0
              and hist.get("display") != "none" and hist.get("visibility") != "hidden",
              json.dumps(hist, ensure_ascii=False))
        check("H2. 宽度 = 25px", hist.get("w") == 25, "w=%s" % hist.get("w"))
        check("H2b. 高度撑满 ae-body", abs(hist.get("h", 0) - st.get("aeH", -1)) <= 2,
              "hist_h=%s ae_body_h=%s" % (hist.get("h"), st.get("aeH")))
        check("H3. 无边框", hist.get("border") == "0px/0px", hist.get("border", ""))
        check("H3b. 无特殊背景色（透明）",
              hist.get("bg") in ("rgba(0, 0, 0, 0)", "transparent"), hist.get("bg", ""))
        check("H3c. 条目也无边框无背景",
              item.get("border") == "0px" and item.get("bg") in ("rgba(0, 0, 0, 0)", "transparent"),
              "border=%s bg=%s" % (item.get("border"), item.get("bg")))
        # 索引条只列**用户发送**的消息（用户要求：不要 LLM 的信息）。
        check("H4. 条目数 = 对话区**用户**消息数（不含 LLM 回复）",
              item.get("n", 0) == st.get("userMsgs", 0),
              "items=%s userMsgs=%s msgs=%s" % (item.get("n"), st.get("userMsgs"), st.get("msgs")))
        titles = item.get("titles") or []
        check("H4b. 每个刻度都带 title（悬停知道是哪条提问）",
              len(titles) == item.get("n", 0) and all(t for t in titles),
              json.dumps(titles, ensure_ascii=False)[:120])
        dash = item.get("dash") or []
        check("H9. 刻度默认宽 = 18px（横杠，不是文字）",
              len(dash) == item.get("n", 0) and all(abs(d - 18) <= 1 for d in dash),
              json.dumps(dash))
        check("H9b. 刻度是横杠（有高度、不是 0 高度的文字行）",
              item.get("hitH", 0) >= 10, "hitH=%s" % item.get("hitH"))

        # ---- H10 hover 的宽度层次：自己 25px / 紧邻上下两条 22px / 其余 18px ----
        # 🔴 必须走 CDP **真鼠标移动**（mouseMoved）⇒ 真实触发 :hover；
        #    过渡 0.25s ⇒ 等 0.6s 再量（量到的是过渡后的终值）。
        n_items = item.get("n", 0)
        if n_items >= 2:
            mid = n_items // 2
            pos_mid = await ev(JS_ITEM_AT % mid)
            if isinstance(pos_mid, dict):
                await call("Input.dispatchMouseEvent",
                           {"type": "mouseMoved", "x": pos_mid["x"], "y": pos_mid["y"]})
                await asyncio.sleep(0.7)
                dash2 = json.loads(await ev(JS_DASH) or "[]")
                near = []
                if mid - 1 >= 0:
                    near.append(dash2[mid - 1])
                if mid + 1 < len(dash2):
                    near.append(dash2[mid + 1])
                others = [d for i, d in enumerate(dash2)
                          if i not in ([mid] + ([mid - 1] if mid - 1 >= 0 else [])
                                       + ([mid + 1] if mid + 1 < len(dash2) else []))]
                check("H10. hover 的刻度 = 25px",
                      len(dash2) == n_items and dash2[mid] == 25,
                      "mid=%s widths=%s" % (mid, json.dumps(dash2)))
                check("H10b. 紧邻的上下两条 = 22px",
                      len(near) > 0 and all(abs(d - 22) <= 1 for d in near),
                      "near=%s widths=%s" % (json.dumps(near), json.dumps(dash2)))
                check("H10c. 其余刻度仍 = 18px",
                      all(abs(d - 18) <= 1 for d in others),
                      "others=%s" % json.dumps(others))
                # 鼠标挪开 => 宽度收回 18px（过渡可逆）
                await call("Input.dispatchMouseEvent",
                           {"type": "mouseMoved", "x": pos_mid["x"] + 260, "y": pos_mid["y"]})
                await asyncio.sleep(0.7)
                dash3 = json.loads(await ev(JS_DASH) or "[]")
                check("H10d. 鼠标移开 => 刻度收回 18px（过渡可逆）",
                      all(abs(d - 18) <= 1 for d in dash3),
                      json.dumps(dash3))
        else:
            log("[skip] H10 该会话只有 %d 条刻度 => 验不了邻居层次" % n_items)

        conv_w = st.get("convW", -1)

        # ---- H5 点最后一条 => 滚过去（先把对话区滚到顶，制造可观测的位移）----
        # 🔴 用 **CDP 真鼠标事件**（mousePressed + mouseReleased），不用 el.click()：
        #    合成 click 在 CEF 里没进 React 的事件委托（原生监听器收得到、React 的 onClick 不触发），
        #    而本闸门要验的正是「真人点标签会不会跳」=> 必须走真鼠标。
        await ev(JS_SCROLL_TOP)
        await asyncio.sleep(0.6)
        before = (await state()).get("scrollTop", -1)
        pos = await ev("(() => { const items = document.querySelectorAll('.conv-hist-item'); "
                       "if (!items.length) return null; const el = items[items.length - 1]; "
                       "const r = el.getBoundingClientRect(); "
                       "const x = Math.round(r.left + r.width / 2), y = Math.round(r.top + r.height / 2); "
                       "const hit = document.elementFromPoint(x, y); "
                       "return {x: x, y: y, "
                       "hitTag: hit ? (hit.tagName + '.' + (hit.className || '')) : null, "
                       "isItem: hit === el}; })()")
        log("[diag] 点击目标 %s" % json.dumps(pos, ensure_ascii=False))
        if isinstance(pos, dict):
            for kind in ("mousePressed", "mouseReleased"):
                await call("Input.dispatchMouseEvent",
                           {"type": kind, "x": pos["x"], "y": pos["y"],
                            "button": "left", "clickCount": 1})
        await asyncio.sleep(1.5)
        st2 = await state()
        check("H5. 点最后一条标签 => 对话区滚过去了（scrollTop 变大）",
              st2.get("scrollTop", -1) > before,
              "before=%s after=%s" % (before, st2.get("scrollTop")))
        check("H5b. 落点被标记高亮（msg-flash）", st2.get("flashed", 0) >= 1,
              "flashed=%s" % st2.get("flashed"))

        # ---- H6 点第一条 => 滚回顶部 ----
        pos0 = await ev("(() => { const items = document.querySelectorAll('.conv-hist-item'); "
                        "if (!items.length) return null; const el = items[0]; "
                        "const r = el.getBoundingClientRect(); "
                        "return {x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2)}; })()")
        if isinstance(pos0, dict):
            for kind in ("mousePressed", "mouseReleased"):
                await call("Input.dispatchMouseEvent",
                           {"type": kind, "x": pos0["x"], "y": pos0["y"],
                            "button": "left", "clickCount": 1})
        await asyncio.sleep(1.5)
        st3 = await state()
        check("H6. 点第一条标签 => 滚回顶部（scrollTop 变小）",
              st3.get("scrollTop", -1) < st2.get("scrollTop", -1),
              "%s -> %s" % (st2.get("scrollTop"), st3.get("scrollTop")))

        # ---- H8 条内条目整列竖向居中（用户要求「竖向居中，不要在最上面」）----
        #   量法：条顶到第一条的上留白 vs 条底到最后一条的下留白，两者应相等且 > 0。
        #   条内条目多到装不下时居中不适用（贴顶 + 自身可滚）⇒ 改验「贴顶且可滚」。
        content_h = st.get("contentH", 0)
        bar_h = hist.get("h", 0)
        gap_top = st.get("gapTop", -1)
        gap_bottom = st.get("gapBottom", -1)
        if content_h <= bar_h:
            check("H8. 条内条目整列竖向居中（不是顶在最上面）",
                  gap_top > 2 and abs(gap_top - gap_bottom) <= 3,
                  "topGap=%s bottomGap=%s contentH=%s barH=%s" % (gap_top, gap_bottom, content_h, bar_h))
        else:
            check("H8. 条内条目超出条高 => 贴顶且条内可滚",
                  gap_top == 0 and st.get("barScrollH", 0) > st.get("barClientH", 0),
                  "contentH=%s barH=%s gapTop=%s" % (content_h, bar_h, gap_top))

        # ---- H7 不挤布局 ----
        check("H7. 索引条不改变对话区宽度", st3.get("convW", -1) == conv_w,
              "%s -> %s" % (conv_w, st3.get("convW")))
    finally:
        await ws.close()
        proc.terminate()
        await asyncio.sleep(2)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except Exception as e:  # noqa: BLE001
        import traceback
        traceback.print_exc()
        FAILS.append("异常：%s" % e)
    print("\n== verify_convhist：PASS %d / FAIL %d ==" % (CHECKS[0] - len(FAILS), len(FAILS)))
    sys.exit(0 if not FAILS else 1)

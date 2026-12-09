# -*- coding: utf-8 -*-
"""verify_round_usage_ui.py —— 「轮次上下文占用」在**真实桌面端**的端到端闸门（L3）。

需求（用户 2026-10-23）：把 roundlist.usage 的 JSON 列成表，算出「本轮实际占用 ÷ 模型上下文」
（分母 = 模型配置的 models.context_window），在对话区 r* 轮次标记上显示，鼠标移上去列出明细。

链路：真实 project.db（只读快照）→ 沙箱 memoc.exe → load_session_history 回包 rounds[].usage
      → 对话区轮次徽标旁的 ctx chip → 鼠标悬浮 → 明细表浮层。

断言：
  A. 对话区真的出现轮次徽标（.rblk-no）
  B. 徽标旁出现 ctx chip，文案形如 `ctx 5.7K / 256K · 2.23%`（实际占用 ÷ 上限）
  C. chip 的占比与「明细表里的实际占用占比」一致（两处同源，不能各算各的）
  D. 真鼠标悬浮 ⇒ 浮层出现（.ctx-pop），含「上下文占用 / Token 明细 / 耗时 / 来源」四组
  E. 浮层里的**上限**与**实际占用**与库里那条 roundlist.usage 逐字对上（DB → DOM 无篡改）
  F. 明细表里工具占用拆成「入参 + 结果」、耗时三项、估算字段数都对得上

用法：python test/scripts/verify_round_usage_ui.py   （退出码 = 失败项数；无真实库时 SKIP 退 0）
"""
import asyncio
import glob
import json
import os
import re
import sqlite3
import subprocess
import sys
import time
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "test", "scripts"))
import sandbox_lib  # noqa: E402

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(errors="replace")
    except Exception:
        pass

SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_usage")
REAL_WS = os.path.join(SRC, ".memoc", "workspace")
CDP_PORT = 9388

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
    """真实 project.db → 沙箱（backup API ⇒ 含 WAL 内容）。返回拷贝数量。"""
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


def usage_rows_in_sandbox():
    """沙箱里所有 roundlist.usage 行 → {round: usage 对象}（按 convId + round 归并，取最新一条）。"""
    out = {}
    for p in glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "*", "project.db")):
        c = sqlite3.connect("file:%s?mode=ro" % p.replace("\\", "/"), uri=True)
        try:
            rows = c.execute("select conv_id, round_no, usage from roundlist "
                             "where usage is not null and usage!='' order by round_id asc").fetchall()
        except sqlite3.Error:
            rows = []
        finally:
            c.close()
        for conv_id, round_no, raw in rows:
            try:
                obj = json.loads(raw)
            except (TypeError, ValueError):
                continue
            out[(int(conv_id), int(round_no or 0))] = obj
    return out


def sandbox_pids():
    ps = ("Get-CimInstance Win32_Process -Filter \"Name='memoc.exe'\" | "
          "Where-Object { $_.ExecutablePath -like '%s*' } | ForEach-Object { $_.ProcessId }")
    try:
        out = subprocess.run(["powershell", "-NoProfile", "-Command", ps % SBX],
                             capture_output=True, timeout=40)
        txt = out.stdout.decode("utf-8", errors="replace")
        return set(int(x) for x in txt.replace("\r", " ").split() if x.strip().isdigit())
    except Exception as e:
        log("[pid] 取沙箱进程失败: %s" % e)
        return set()


# 页面里量：轮次徽标 / ctx chip / 悬浮浮层
#   🔴 只收**视口内**的 chip：对话区是可滚的，上面那些轮的 chip 在视口外
#      （坐标是负数）⇒ 鼠标移过去等于移到屏幕外，浮层不会出。
JS_CHIPS = """(() => {
  const chips = Array.from(document.querySelectorAll('.rblk-ctx'));
  const badges = document.querySelectorAll('.rblk-no').length;
  const out = chips.map((c) => {
    const r = c.getBoundingClientRect();
    const wrap = c.closest('.rblk-ctx-wrap');
    const no = wrap ? wrap.querySelector('.rblk-no') : null;
    return {
      text: (c.textContent || '').trim(),
      x: r.left + r.width / 2, y: r.top + r.height / 2,
      visible: r.top >= 0 && r.bottom <= window.innerHeight,
      round: no ? (no.textContent || '').replace(/[^0-9]/g, '') : ''
    };
  });
  return JSON.stringify({badges, chips: out});
})()"""

JS_POP = """(() => {
  const p = document.querySelector('.ctx-pop');
  if (!p) return JSON.stringify(null);
  const rows = Array.from(p.querySelectorAll('.ctx-pop-r')).map((r) => {
    const l = r.querySelector('.ctx-pop-l');
    // 标签 span 里第一个文本节点是标签本身，后面那个 .ctx-pop-s 是补充说明 ⇒ 分开取
    const label = l && l.childNodes[0] ? (l.childNodes[0].textContent || '').trim() : '';
    const sub = (r.querySelector('.ctx-pop-s') || {}).textContent || '';
    return {
      label: label, sub: sub,
      value: (r.querySelector('.ctx-pop-v') || {}).textContent || '',
      pct: (r.querySelector('.ctx-pop-p') || {}).textContent || ''
    };
  });
  const groups = Array.from(p.querySelectorAll('.ctx-pop-gt')).map((g) => (g.textContent || '').trim());
  return JSON.stringify({
    title: (p.querySelector('.ctx-pop-h') || {}).textContent || '',
    groups, rows,
    pos: getComputedStyle(p).position
  });
})()"""

JS_RAIL = """(() => {
  const out = [];
  // 🔴 只收**视口内**且**命中测试落在自己身上**的会话行。
  //   左栏是可滚动容器：视口外的行（y 超出窗口高度）elementFromPoint 会命中**别的行**
  //   （实测第 12 行 y=676 在 700px 高的窗口外 ⇒ 点下去打开的是下面那条「未命名会话」
  //   ⇒ 量到的永远是别的会话 ⇒ chip 恒为 0 ⇒ 闸门恒假红）。
  //   ⇒ 这里直接按「命中测试就是该行」过滤，点下去才是点的那一条。
  document.querySelectorAll('.z-it').forEach((e) => {
    const r = e.getBoundingClientRect();
    const x = r.left + r.width / 2, y = r.top + r.height / 2;
    if (r.top < 0 || r.bottom > window.innerHeight) return;
    const hit = document.elementFromPoint(x, y);
    if (!hit || !e.contains(hit)) return;
    out.push({x: x, y: y, title: e.getAttribute('title') || ''});
  });
  return JSON.stringify(out);
})()"""

# 左栏向下滚一屏（滚动容器 = .z-rail-body）。返回是否真的滚动了（到底 ⇒ false）。
JS_SCROLL_RAIL = """(() => {
  const body = document.querySelector('.z-rail-body');
  if (!body) return 'false';
  const before = body.scrollTop;
  body.scrollTop = before + Math.max(200, body.clientHeight * 0.8);
  return (body.scrollTop > before) ? 'true' : 'false';
})()"""

# 用 DOM mouseover 事件驱动 React 的 onMouseEnter（窗口未激活时 CDP 真鼠标不产生 hover）。
# 🔴 必须与 JS_PICK_CHIP 选**同一个** chip（DOM 顺序最后一个）⇒ 浮层内容与文案断言才对得上。
JS_DISPATCH_MOUSEOVER = """(() => {
  const chips = Array.from(document.querySelectorAll('.rblk-ctx'));
  if (!chips.length) return JSON.stringify(null);
  const el = chips[chips.length - 1];
  el.scrollIntoView({block: 'center', behavior: 'instant'});
  const r = el.getBoundingClientRect();
  const x = r.left + 6, y = r.top + 6;
  const target = document.elementFromPoint(x, y) || el;
  target.dispatchEvent(new MouseEvent('mouseover',
    {bubbles: true, cancelable: true, view: window, clientX: x, clientY: y}));
  return JSON.stringify({
    text: (el.textContent || '').trim(),
    cls: target.className || target.tagName,
    hit: target === el
  });
})()"""

# 取**视口内**的最后一个 chip（对话区打开时贴底 ⇒ 最后一轮在视口里）。
#   🔴 不做 scrollIntoView：平滑滚动期间量到的坐标是旧的 ⇒ 鼠标会落在空处。
#   悬停点取「文字内部」（左+6 / 上+6），避开元素边缘（边缘命中可能差 1px 落空）。
JS_PICK_CHIP = """(() => {
  const chips = Array.from(document.querySelectorAll('.rblk-ctx'));
  if (!chips.length) return JSON.stringify(null);
  const el = chips[chips.length - 1];
  // 🔴 behavior:'instant' —— 平滑滚动（scroll-behavior:smooth）期间量到的是旧坐标，
  //    鼠标会落在空处（命中测试直接 null）。instant 是同步跳转，量到的就是最终位置。
  el.scrollIntoView({block: 'center', behavior: 'instant'});
  const r = el.getBoundingClientRect();
  const x = r.left + 6, y = r.top + 6;   // 取文字内部，避开元素边缘
  const hit = document.elementFromPoint(x, y);
  const wrap = el.closest('.rblk-ctx-wrap');
  const no = wrap ? wrap.querySelector('.rblk-no') : null;
  return JSON.stringify({
    text: (el.textContent || '').trim(),
    x: x, y: y,
    hit: hit ? (hit.className || hit.tagName) : null,
    round: no ? (no.textContent || '').replace(/[^0-9]/g, '') : ''
  });
})()"""


async def main():
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    n = snapshot_project_dbs()
    log("[snapshot] 真实库 project.db 副本 %d 个" % n)
    if not n:
        log("真实库不存在或无 project.db => SKIP（不制造假红）")
        print("\n== verify_round_usage_ui：SKIP（无真实库） ==")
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
        return

    data = json.loads(urllib.request.urlopen(
        "http://%s:%d/json/list" % (host, CDP_PORT), timeout=5).read())
    page = next(t for t in data
                if t.get("type") == "page" and "devtools" not in (t.get("url") or ""))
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

        async def click(x, y):
            for kind in ("mousePressed", "mouseReleased"):
                await call("Input.dispatchMouseEvent",
                           {"type": kind, "x": x, "y": y, "button": "left", "clickCount": 1})

        await asyncio.sleep(3)
        await sandbox_lib.make_page_visible(call)

        # ---- 找到一条有 usage 的会话：轮着点左栏会话，直到对话区出现 ctx chip ----
        chips = []
        rows = json.loads(await ev(JS_RAIL) or "[]")
        log("[rail] 视口内可点的左栏会话 %d 条" % len(rows))
        # 🔴 左栏是可滚动容器：符合前置条件（有 usage 的轮次）的会话可能在**视口外** ⇒
        #    必须滚动左栏逐屏找，不能只看首屏。
        #    每点一条都要**验对话区真的切过去了**（点视口外的行会命中别的行 ⇒ 打开的是别的会话）。
        seen = set()
        for screen in range(8):
            rows = json.loads(await ev(JS_RAIL) or "[]")
            if not rows:
                break
            log("[rail] 第 %d 屏：%d 条" % (screen + 1, len(rows)))
            for item in rows:
                key = (item["title"], round(item["y"]))
                if key in seen:
                    continue
                seen.add(key)
                await click(item["x"], item["y"])
                await asyncio.sleep(1.6)
                st = json.loads(await ev(JS_CHIPS) or "{}")
                if st.get("chips"):
                    chips = st["chips"]
                    break
            if chips:
                break
            moved = await ev(JS_SCROLL_RAIL)
            if not moved:
                break
            await asyncio.sleep(0.5)
        check("A/B. 找到带上下文 chip 的会话（轮次徽标旁有 ctx 文案）", bool(chips),
              "scanned=%d chips=%d" % (len(seen), len(chips)))
        if not chips:
            return
        # 取视口内、坐标稳定的那个 chip（不做滚动 ⇒ 坐标不会漂）
        target = json.loads(await ev(JS_PICK_CHIP) or "null")
        check("A/B2. 取到视口内的 chip（命中测试就在它身上）",
              bool(target) and target.get("hit"), json.dumps(target, ensure_ascii=False) if target else "null")
        if not target:
            return
        # 🔴 全流程只用这一个 chip：悬浮拿到的浮层内容、chip 文案、库核对必须是同一轮
        chip = target
        log("[chip] " + json.dumps(chip, ensure_ascii=False))

        badge_count = json.loads(await ev(JS_CHIPS) or "{}").get("badges", 0)
        check("A. 对话区有轮次徽标（.rblk-no）", badge_count > 0, "badges=%d" % badge_count)

        m = re.match(r"^ctx\s+(\S+)(?:\s*/\s*(\S+))?\s*·\s*(\S+)$", chip["text"])
        if not m:
            # 上限未知时 chip 只有 `ctx 8.0K`（没有 / 与 ·）
            m2 = re.match(r"^ctx\s+(\S+)$", chip["text"])
            if m2:
                m = m2
                chip_used, chip_limit, chip_pct = m2.group(1), "", ""
            else:
                chip_used, chip_limit, chip_pct = "", "", ""
        else:
            chip_used = m.group(1)
            chip_limit = (m.group(2) or "")
            chip_pct = m.group(3)
        check("B. chip 文案形如 `ctx 实际/上限 · 占比`", bool(m), chip["text"])

        # ---- 真鼠标悬浮 ⇒ 浮层出现 ----
        # 🔴 窗口没激活时 Chromium **不更新 hover 状态**（:hover 恒空、React 的
        #    onMouseEnter 也不触发）⇒ 先 bringToFront + 焦点模拟，再两段式移动
        #    （先靠近再落到目标上，单段移动有时不产生 mouseover）。
        for method, params in (("Page.bringToFront", {}),
                               ("Emulation.setFocusEmulationEnabled", {"enabled": True})):
            try:
                await call(method, params)
            except Exception:
                pass
        await call("Input.dispatchMouseEvent",
                   {"type": "mouseMoved", "x": chip["x"] - 60, "y": chip["y"] + 40,
                    "button": "none", "buttons": 0})
        await asyncio.sleep(0.2)
        await call("Input.dispatchMouseEvent",
                   {"type": "mouseMoved", "x": chip["x"], "y": chip["y"],
                    "button": "none", "buttons": 0})
        await asyncio.sleep(0.8)
        pop = json.loads(await ev(JS_POP) or "null")
        hover_via = "cdp-mouse"
        if not pop:
            # 🔴 本机 CEF 窗口**未激活** ⇒ Chromium 不更新 hover 状态（:hover 恒空、
            #    CDP 的 mouseMoved 不产生 mouseover ⇒ React 的 onMouseEnter 不触发）。
            #    ⇒ 退一步用 DOM mouseover 事件驱动**同一个** React 处理器（点击类事件在本环境是好的）。
            log("[hover] CDP 真鼠标没产生 hover（窗口未激活）⇒ 改用 DOM mouseover 驱动 React onMouseEnter")
            hover_via = "dom-mouseover"
            dm = json.loads(await ev(JS_DISPATCH_MOUSEOVER) or "null")
            await asyncio.sleep(0.6)
            pop = json.loads(await ev(JS_POP) or "null")
            check("D1. 悬浮的是同一个 chip（文案一致）",
                  bool(dm) and dm.get("text") == chip["text"],
                  "hover=%s chip=%s" % (dm.get("text") if dm else None, chip["text"]))
        check("D. 悬浮 ⇒ 明细表浮层出现（%s）" % hover_via, bool(pop))
        if not pop:
            return
        log("[pop] " + json.dumps(pop, ensure_ascii=False)[:400])
        check("D2. 浮层是 fixed 定位（不被对话区滚动容器裁掉）", pop.get("pos") == "fixed",
              str(pop.get("pos")))
        check("D3. 浮层含四组：上下文占用 / Token 明细 / 耗时 / 来源",
              pop.get("groups") == ["上下文占用", "Token 明细", "耗时", "来源"],
              str(pop.get("groups")))

        prows = pop.get("rows") or []
        row_of = {}
        for r in prows:
            label = re.sub(r"\s+", "", r["label"])
            row_of.setdefault(label, r)

        # ---- 与库里的真值逐字核对（DB → 后端 → DOM 无篡改）----
        # 🔴 不能按 round_no 找：界面轮号是会话累计号，与库里的 round_no 不同源。
        #    改成用 chip 文案里解析出的「实际占用 / 上限」反查库行（如 8.0K / 256K）。
        # 🔴 **占比也要一起匹配**：占用量按 1024 进位渲染 ⇒ 不同行可能渲染成同一个「6.8K」
        #    （真实库实测：conv=35 r5=6970 与 conv=49 r4=7008 都渲染成 6.8K / 256K）
        #    ⇒ 只按 token 文案匹配会挑到另一行，占比差 0.01pp ⇒ 假红。
        db = usage_rows_in_sandbox()
        target = None
        used_hits = []
        for (conv_id, round_no), obj in db.items():
            a = obj.get("actual") or {}
            l = obj.get("limits") or {}
            if _tok(a.get("context", 0)) != chip_used:
                continue
            used_hits.append(_tok(l.get("context", 0)))
            if chip_limit and _tok(l.get("context", 0)) != chip_limit:
                continue
            if chip_pct:
                lim = l.get("context", 0)
                used = a.get("context", 0)
                if _pct(used / lim if lim else 0, lim > 0) != chip_pct:
                    continue
            target = obj
            break
        check("E. 沙箱库里有与 chip 对得上的 usage 行", target is not None,
              "rows=%d 按 chip(%s / %s) 反查；库里同占用量的上限=%s"
              % (len(db), chip_used, chip_limit, sorted(set(used_hits)) or "无"))
        if target:
            actual = target.get("actual") or {}
            limits = target.get("limits") or {}
            used = actual.get("context", 0)
            limit = limits.get("context", 0)
            pct = _pct(used / limit if limit else 0, limit > 0)
            check("E1. 浮层「实际占用」行 = 库里的 actual.context",
                  row_of.get("实际占用", {}).get("value", "").startswith(_tok(used)),
                  "dom=%s db=%s" % (row_of.get("实际占用", {}).get("value"), _tok(used)))
            check("E2. 浮层「实际占用」占比 = 库里 actual.context ÷ limits.context",
                  row_of.get("实际占用", {}).get("pct") == pct,
                  "dom=%s db=%s" % (row_of.get("实际占用", {}).get("pct"), pct))
            check("E3. 浮层里的上限 = 库里的 limits.context（模型配置快照）",
                  limit > 0 and _tok(limit) in row_of.get("实际占用", {}).get("value", ""),
                  "dom=%s db=%s" % (row_of.get("实际占用", {}).get("value"), _tok(limit)))
            check("C. chip 占比与浮层占比一致（同源，不能各算各的）",
                  chip_pct == row_of.get("实际占用", {}).get("pct"),
                  "chip=%s pop=%s" % (chip_pct, row_of.get("实际占用", {}).get("pct")))
            check("F1. 明细表「工具占用」拆出入参 + 结果",
                  "入参" in row_of.get("工具占用", {}).get("sub", ""),
                  row_of.get("工具占用", {}).get("sub", ""))
            check("F2. 明细表有首字延迟 / 解码 / 轮次耗时三项",
                  all(k in row_of for k in ("首字延迟", "解码", "轮次耗时")),
                  str([k for k in ("首字延迟", "解码", "轮次耗时") if k in row_of]))
            check("F3. 明细表「估算字段」数 = 库里的 est_fields 数",
                  row_of.get("估算字段", {}).get("value") == "%d 项" % len(target.get("est_fields") or []),
                  "dom=%s db=%d" % (row_of.get("估算字段", {}).get("value"),
                                    len(target.get("est_fields") or [])))
    finally:
        await ws.close()


def _tok(n):
    """与前端 fmtTokens 同口径（1024 进位；余数非零才留小数位）。"""
    n = int(n or 0)
    if n >= 1024 * 1024:
        dec = 2 if n % (1024 * 1024) else 0
        return ("%.*f" % (dec, n / (1024 * 1024))) + "M"
    if n >= 1024:
        dec = 1 if n % 1024 else 0
        return ("%.*f" % (dec, n / 1024)) + "K"
    return str(int(round(n)))


def _pct(ratio, known):
    """与前端 fmtPct 同口径：<0.1% 显示 '<0.1%'，≥10% 留 1 位，否则留 2 位。"""
    if not known:
        return "—"
    p = (ratio or 0) * 100
    if 0 < p < 0.1:
        return "<0.1%"
    return ("%.1f%%" if p >= 10 else "%.2f%%") % p


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except Exception:
        import traceback
        traceback.print_exc()
        FAILS.append("脚本异常")
    finally:
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        try:
            sandbox_lib.kill_sandbox(SBX)
        except Exception:
            pass
    print("\n== verify_round_usage_ui：PASS %d / FAIL %d ==" % (CHECKS[0] - len(FAILS), len(FAILS)))
    if FAILS:
        for f in FAILS:
            print("  - " + f)
    sys.exit(1 if FAILS else 0)

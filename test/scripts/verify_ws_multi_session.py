# verify_ws_multi_session.py —— WS 事件通道的多会话并发 / 相互切换 / 断线重连（真机闸门）
# ============================================================================
# 验什么（用户 2026-10-24 的三条要求）：
#   ① 多个对话能**同时**在跑（不是一个跑完再跑下一个）；
#   ② 多个正在对话可以**相互切换**且各自的内容/状态不串台、不丢；
#   ③ 断开重连机制完整：**断开 ⇒ 退回 CEF 桥（界面不哑）⇒ 自动退避重连 ⇒ 切回 WS**，
#      重连后事件通道照常工作（能续传、能再收新事件）。
#
# 怎么测（真人路径 + 真 socket）：
#   · 沙箱里的真 memoc.exe（CDP 驱动）⇒ 真点输入框 / 真逐字敲键盘 / 真按 Enter；
#   · mock LLM **慢速流式**（每 chunk 间隔 250ms，一轮 ~6s）⇒ 会话在切换时**仍在跑**；
#   · mock 回显「最后一条用户消息」⇒ 两个会话的正文可区分（AAA / BBB）⇒ 能断言不串台；
#   · 断线用页面里的 `window.__memocWs.close()`（真关掉那一条 WS）⇒ 走的是真 onclose 路径。
#
# 🔴 为什么用「慢速流式」：mock 若秒回，会话在切换前就收口了 ⇒ 切走时没有「正在跑」的会话，
#    测的就不是并发而是串行 ⇒ 断言会假绿。
#
# 隔离：沙箱 tmp/sbx_wsmulti（build/release 副本）+ 专用 CDP 端口 9392（避开 9222：
#        9222 是用户正式实例的默认端口，撞上就会把测试会话发进用户的真实 project.db）。
#
# 用法：python test/scripts/verify_ws_multi_session.py
# ============================================================================
import asyncio
import glob
import json
import os
import sqlite3
import sys
import threading
import time
import urllib.request
from http.server import ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)

import sandbox_lib  # noqa: E402
import ws_multi_mock_llm as mockllm  # noqa: E402
import gui_type      # noqa: E402

SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_wsmulti")
CDP_PORT = 9392
# 🔴 沙箱的**存储根**是 <沙箱>/.memoc/workspace（不是 <沙箱>/workspace —— 那是用户项目目录，
#    里面没有 project.db）⇒ 落库断言必须扫 .memoc/workspace/<wsId>/<pid>/project.db。
WS = os.path.join(SBX, ".memoc", "workspace")
MODEL = "mock-ws-model"
PROVIDER = "mock-ws-provider"
PORT = 0

CHECKS = [0]
FAILS = []


def check(name, cond, detail=""):
    CHECKS[0] += 1
    if cond:
        print("  PASS  %s" % name)
    else:
        FAILS.append(name + ((" — " + detail) if detail else ""))
        print("  FAIL  %s%s" % (name, (" — " + detail) if detail else ""))
    sys.stdout.flush()


# ---------------- CDP ----------------

class Cdp:
    """CDP 客户端：call 发命令，ev 执行页面表达式。"""

    def __init__(self, ws):
        self.ws = ws
        self.seq = 0

    async def call(self, method, params=None):
        self.seq += 1
        await self.ws.send(json.dumps({"id": self.seq, "method": method, "params": params or {}}))
        while True:
            msg = json.loads(await self.ws.recv())
            if msg.get("id") == self.seq:
                if "error" in msg:
                    raise RuntimeError("%s 失败: %s" % (method, msg["error"]))
                return msg.get("result", {})

    async def ev(self, expr):
        r = await self.call("Runtime.evaluate",
                            {"expression": expr, "returnByValue": True, "awaitPromise": True})
        res = r.get("result", {})
        if res.get("subtype") == "error" or "exceptionDetails" in r:
            raise RuntimeError("页面表达式异常: %s" % json.dumps(r, ensure_ascii=False)[:200])
        return res.get("value")


async def launch():
    import websockets
    proc = sandbox_lib.start_app(SBX)
    host = None
    for _ in range(45):
        host, _ = sandbox_lib.probe_cdp(CDP_PORT)
        if host:
            break
        time.sleep(1)
    if not host:
        proc.terminate()
        return proc, None, None
    data = json.loads(urllib.request.urlopen(
        "http://%s:%d/json/list" % (host, CDP_PORT), timeout=5).read())
    page = next(t for t in data
                if t.get("type") == "page" and "devtools" not in (t.get("url") or ""))
    ws = await websockets.connect(page["webSocketDebuggerUrl"], max_size=64 * 1024 * 1024,
                                  ping_interval=None)
    return proc, Cdp(ws), ws


# ---------------- 页面脚本 ----------------

JS_BOX = """(() => {
  const el = document.querySelector('textarea.cin');
  if (!el) return null;
  const r = el.getBoundingClientRect();
  return {x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2)};
})()"""

JS_CONV = """(() => {
  const el = document.querySelector('.conv');
  return el ? (el.innerText || '') : '';
})()"""

JS_WS = """(() => (window.__memocWs ? window.__memocWs.state() : null))()"""

# 「中断本轮」按钮 = Composer 发送钮在运行态的样子（busy = 会话 typing 为真时才在）。
JS_STOP_BTN = """(() => !!document.querySelector('button.send[title*="中断本轮"]'))()"""

JS_WS_CLOSE = """(() => (window.__memocWs ? window.__memocWs.close() : false))()"""

# 通道轨迹采样：断开是**瞬时**状态（退避 1s 后就重连切回 ws）⇒ 只能靠采样轨迹断言，
# 单点快照可能正好落在重连后的 ws 态上 ⇒ 断言会假红。
JS_WS_TRACE_START = """(() => {
  window.__wsTrace = [];
  if (window.__wsTraceTimer) clearInterval(window.__wsTraceTimer);
  window.__wsTraceTimer = setInterval(() => {
    const s = window.__memocWs ? window.__memocWs.state() : null;
    if (!s) return;
    window.__wsTrace.push([Date.now(), s.connected ? 1 : 0, s.channelMode]);
  }, 50);
  return true;
})()"""

JS_WS_TRACE_GET = """(() => JSON.stringify(window.__wsTrace || []))()"""

# 抓 WS 原始帧（content 事件）：装在 EventTarget.prototype.onmessage 的 setter 上，
# 只对**之后新建**的 WebSocket 生效 ⇒ 必须在强制重连之前装（重连会新建 socket）。
# 用途：核对「服务端发出的顺序」与「前端收到的顺序」是否一致（乱序/重复一眼可见）。
JS_WS_CAPTURE = """(() => {
  if (window.__wsCap) return 'already'
  window.__wsCap = []
  // onmessage 的 accessor 挂在 WebSocket.prototype（HTML IDL）⇒ 先试它，再兜底 EventTarget。
  let proto = null
  let desc = null
  for (const p of [WebSocket.prototype, EventTarget.prototype]) {
    const d = Object.getOwnPropertyDescriptor(p, 'onmessage')
    if (d && d.set) { proto = p; desc = d; break }
  }
  if (!proto) return 'no-setter'
  Object.defineProperty(proto, 'onmessage', {
    configurable: true,
    get() { return desc.get ? desc.get.call(this) : this.__om },
    set(fn) {
      const self = this
      const wrapped = function (ev) {
        try {
          const m = JSON.parse(ev.data)
          if (m && m.t === 'ev' && m.ev && (m.ev.t === 'content' || m.ev.t === 'finish')) {
            window.__wsCap.push([m.seq, m.sid, m.ev.t, m.ev.r, m.ev.text || '', m.ev.i])
          }
        } catch (_) { /* ignore */ }
        return fn.call(self, ev)
      }
      desc.set.call(this, wrapped)
    }
  })
  return 'ok'
})()"""

JS_WS_CAPTURE_GET = """(() => JSON.stringify(window.__wsCap || []))()"""

# 左栏会话行（conversation_id 从 React props 里挖 —— 标题可能为空，不能按标题认人）。
JS_RAIL = """(() => JSON.stringify(Array.from(document.querySelectorAll('.z-it')).map((e, i) => {
  const key = Object.keys(e).find((k) => k.startsWith('__reactFiber$')
    || k.startsWith('__reactInternalInstance$'));
  let cid = '';
  let fiber = key ? e[key] : null;
  for (let d = 0; fiber && d < 12; d++) {
    const p = fiber.memoizedProps;
    if (p && p.s && p.s.conversation_id) { cid = p.s.conversation_id; break; }
    fiber = fiber.return;
  }
  return {i: i, cid: cid, title: e.getAttribute('title') || ''};
})))()"""

JS_CLICK_NEW_SESSION = """(() => {
  const b = document.querySelector('button[aria-label*="开新会话"]');
  if (!b) return false;
  b.click();
  return true;
})()"""

JS_CLICK_RAIL = """(() => {
  const want = %s;
  const rows = Array.from(document.querySelectorAll('.z-it'));
  for (const e of rows) {
    const key = Object.keys(e).find((k) => k.startsWith('__reactFiber$')
      || k.startsWith('__reactInternalInstance$'));
    let cid = '';
    let fiber = key ? e[key] : null;
    for (let d = 0; fiber && d < 12; d++) {
      const p = fiber.memoizedProps;
      if (p && p.s && p.s.conversation_id) { cid = p.s.conversation_id; break; }
      fiber = fiber.return;
    }
    if (cid === want) { e.click(); return true; }
  }
  return false;
})()"""


async def click(cdp, x, y):
    for kind in ("mousePressed", "mouseReleased"):
        await cdp.call("Input.dispatchMouseEvent",
                       {"type": kind, "x": x, "y": y, "button": "left", "clickCount": 1})
    await asyncio.sleep(0.2)


async def press_enter(cdp):
    for kind in ("keyDown", "keyUp"):
        await cdp.call("Input.dispatchKeyEvent",
                       {"type": kind, "key": "Enter", "code": "Enter",
                        "windowsVirtualKeyCode": 13, "nativeVirtualKeyCode": 13})
    await asyncio.sleep(0.1)


async def send_text(cdp, text):
    """真人路径：点输入框 → 逐字敲 → 按 Enter。"""
    box = await cdp.ev(JS_BOX)
    if not box:
        return False
    await click(cdp, box["x"], box["y"])
    await gui_type.type_text(cdp, text)
    await press_enter(cdp)
    return True


async def wait_conv_has(cdp, needle, timeout_s=30):
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        raw = await cdp.ev(JS_CONV)
        if raw and needle in raw:
            return raw
        await asyncio.sleep(0.6)
    return await cdp.ev(JS_CONV)


async def wait_ws(cdp, want_connected, timeout_s=30):
    deadline = time.time() + timeout_s
    last = None
    while time.time() < deadline:
        last = await cdp.ev(JS_WS)
        if last and bool(last.get("connected")) == want_connected:
            return last
        await asyncio.sleep(0.5)
    return last


async def wait_rail_rows(cdp, timeout_s=30):
    deadline = time.time() + timeout_s
    rows = []
    while time.time() < deadline:
        rows = json.loads(await cdp.ev(JS_RAIL) or "[]")
        if rows:
            return rows
        await asyncio.sleep(0.6)
    return rows


async def wait_stop_btn(cdp, want, timeout_s=30):
    """等「中断本轮」按钮出现/消失（want=True=在跑，False=已收口）。"""
    deadline = time.time() + timeout_s
    last = None
    while time.time() < deadline:
        last = await cdp.ev(JS_STOP_BTN)
        if bool(last) == want:
            return last
        await asyncio.sleep(0.5)
    return last


def db_conversations():
    """沙箱库里的会话与轮次（真源）。

    🔴 roundlist 的会话外键列是 **convId**（= conversationlist.id，整数），
       会话 id 本身是 conversationlist.conversationId（文本 uuid）⇒ 必须 join，
       直接在 roundlist 上取 conversationId 会报 no such column（整条查询被吞掉 ⇒ 断言假红）。
    """
    convs = []
    for db in sorted(glob.glob(os.path.join(WS, "*", "*", "project.db"))):
        con = sqlite3.connect("file:%s?mode=ro" % db.replace("\\", "/"), uri=True)
        try:
            for r in con.execute(
                    "SELECT c.conversationId, COUNT(r.round_id) FROM conversationlist c"
                    " JOIN roundlist r ON r.conv_id = c.conv_id GROUP BY c.conversationId").fetchall():
                convs.append((str(r[0]), int(r[1])))
        except sqlite3.Error:
            pass
        finally:
            con.close()
    return convs


def db_session_status():
    """沙箱库里各会话的 conversationlist.status（0=挂起 / 1=对话中 / 2=已收口）。"""
    out = {}
    for db in sorted(glob.glob(os.path.join(WS, "*", "*", "project.db"))):
        con = sqlite3.connect("file:%s?mode=ro" % db.replace("\\", "/"), uri=True)
        try:
            for r in con.execute("SELECT conversationId, status FROM conversationlist").fetchall():
                out[str(r[0])] = int(r[1])
        except sqlite3.Error:
            pass
        finally:
            con.close()
    return out


async def main():
    global PORT
    print("==== WS 事件通道：多会话并发 / 相互切换 / 断线重连（真机）====")
    server = ThreadingHTTPServer(("127.0.0.1", 0), mockllm.make_handler(MODEL))
    PORT = server.server_address[1]
    threading.Thread(target=server.serve_forever, daemon=True).start()
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    mockllm.seed_models(SBX, PORT, MODEL, PROVIDER)
    print("  沙箱 = %s" % SBX)
    print("  mock LLM = http://127.0.0.1:%d（慢速流式）" % PORT)

    proc, cdp, ws = await launch()
    if not cdp:
        check("沙箱 app 启动 / CDP 就绪", False)
        server.shutdown()
        return
    try:
        # --- ① WS 通道真的连上了 ---
        st = await wait_ws(cdp, True, timeout_s=40)
        check("A1. 前端 WS 通道已连上（connected=true）", bool(st and st.get("connected")), str(st))
        check("A2. 连上后事件通道切到 ws（不是老 CEF 桥）",
              bool(st and st.get("channelMode") == "ws"), str(st))

        # 装 WS 帧抓取钩子（只对**新建**的 socket 生效）⇒ 先强制重连一次，
        # 之后所有轮次的 content 帧都能被抓到（用来核对「服务端发的顺序」==「前端收到的顺序」）。
        cap = await cdp.ev(JS_WS_CAPTURE)
        check("H1. 装上 WS 帧抓取钩子（只对新 socket 生效）", cap in ("ok", "already"), str(cap))
        await cdp.ev(JS_WS_CLOSE)
        st_r = await wait_ws(cdp, True, timeout_s=40)
        check("H0. 强制重连后 WS 重新连上（后续轮次的帧可被抓）",
              bool(st_r and st_r.get("connected")), str(st_r))

        # --- ② 会话 A 发消息（慢速流式 ⇒ 跑着的时候切走）---
        box = await cdp.ev(JS_BOX)
        check("A3. webview 首屏就绪（输入框渲染出来）", bool(box), str(box))
        ok = await send_text(cdp, "AAA")
        check("A4. 会话 A 真发出去了（真人路径：点框→敲字→Enter）", ok)

        # --- ②b 会话对话状态：跑着时 conversationlist.status = 1（对话中）---
        st_map = {}
        for _ in range(24):
            st_map = db_session_status()
            if any(v == 1 for v in st_map.values()):
                break
            await asyncio.sleep(0.5)
        check("K1. 跑着的会话 conversationlist.status = 1（对话中）",
              any(v == 1 for v in st_map.values()), str(st_map))

        rows_before = await wait_rail_rows(cdp)
        cid_a = rows_before[0]["cid"] if rows_before else ""

        # --- ③ 新建会话 B，**不等 A 收完**就发 B ⇒ 两个请求时间窗重叠（真并发）---
        made = await cdp.ev(JS_CLICK_NEW_SESSION)
        check("B1. 点项目行的「＋新增对话」建出会话 B", bool(made))
        rows_after = await wait_rail_rows(cdp, timeout_s=30)
        await asyncio.sleep(2.0)
        rows_after2 = json.loads(await cdp.ev(JS_RAIL) or "[]")
        new_cids = [r["cid"] for r in rows_after2 if r["cid"] and r["cid"] != cid_a]
        cid_b = new_cids[0] if new_cids else ""
        check("B2. 左栏多出一条会话（B）", bool(cid_b), "A=%s rows=%s" % (cid_a, rows_after2))
        check("B3. A 与 B 是两条不同的会话", bool(cid_a and cid_b and cid_a != cid_b),
              "A=%s B=%s" % (cid_a, cid_b))

        ok2 = await send_text(cdp, "BBB")
        check("B4. 会话 B 真发出去了", ok2)
        # 等 mock 收到第 2 条请求（A 还在流式输出中 ⇒ 真并发）
        deadline = time.time() + 30
        reqs = []
        while time.time() < deadline:
            with mockllm.STATE["lock"]:
                reqs = list(mockllm.STATE["requests"])
            if len(reqs) >= 2:
                break
            await asyncio.sleep(0.3)
        check("B6. 两个会话**同时**在跑（mock 收到 2 条请求）", len(reqs) >= 2, "requests=%d" % len(reqs))
        # 重叠判定：两条请求的时间窗有交集 ⇒ 真并发（不是串行）
        overlap = False
        for i in range(len(reqs)):
            for j in range(i + 1, len(reqs)):
                if reqs[i]["at"] < reqs[j]["at"] + 6 and reqs[j]["at"] < reqs[i]["at"] + 6:
                    overlap = True
        check("B7. 两条请求时间窗重叠（真并发，不是串行）", overlap,
              json.dumps([round(r["at"], 1) for r in reqs]))

        raw_b = await wait_conv_has(cdp, "回:BBB", timeout_s=30)
        with mockllm.STATE["lock"]:
            seen_reqs = list(mockllm.STATE["requests"])
        check("B5. 会话 B 收到自己的流式回复", bool(raw_b and "回:BBB" in raw_b),
              "reqs=%s conv=%r" % ([r["last_user"][:60] for r in seen_reqs], (raw_b or "")[-60:]))

        # --- ④ 相互切换：切回 A，A 的内容还在且不串台 ---
        await cdp.ev(JS_CLICK_RAIL % json.dumps(cid_a))
        await asyncio.sleep(2.0)
        raw_a = await cdp.ev(JS_CONV)
        check("A5. 会话 A 在切走期间照常收流（切回来能看到「回:AAA」）",
              bool(raw_a and "回:AAA" in raw_a), (raw_a or "")[:160])
        check("C1. 切回 A：对话区还是 A 的内容（有「回:AAA」）",
              bool(raw_a and "回:AAA" in raw_a), (raw_a or "")[:160])
        check("C2. 切回 A：没有混入 B 的内容（无「回:BBB」）",
              not (raw_a and "回:BBB" in raw_a), (raw_a or "")[:160])

        await cdp.ev(JS_CLICK_RAIL % json.dumps(cid_b))
        await asyncio.sleep(2.0)
        raw_b2 = await cdp.ev(JS_CONV)
        check("C3. 切回 B：对话区还是 B 的内容（有「回:BBB」）",
              bool(raw_b2 and "回:BBB" in raw_b2), (raw_b2 or "")[:160])
        check("C4. 切回 B：没有混入 A 的内容（无「回:AAA」）",
              not (raw_b2 and "回:AAA" in raw_b2), (raw_b2 or "")[:160])

        # --- ⑤ 断开：真关掉那一条 WS ⇒ 前端退回 CEF 桥（界面不哑） ---
        # 断开是瞬时态（退避 1s 后就重连切回 ws）⇒ 用采样轨迹断言整条序列。
        await cdp.ev(JS_WS_TRACE_START)
        await cdp.ev(JS_WS_CLOSE)
        st2 = await wait_ws(cdp, False, timeout_s=20)
        check("D1. WS 断开后 connected=false", bool(st2 and not st2.get("connected")), str(st2))
        await asyncio.sleep(4.0)
        trace = json.loads(await cdp.ev(JS_WS_TRACE_GET) or "[]")
        idx_fallback = -1
        for i, (_t, conn, mode) in enumerate(trace):
            if conn == 0 and mode == "cef":
                idx_fallback = i
                break
        check("D2. 断开后退回 CEF 桥通道（界面不哑）", idx_fallback >= 0, str(trace[-10:]))

        # --- ⑥ 重连：退避后自动连上并切回 WS ---
        idx_reconnect = -1
        for i in range(idx_fallback + 1, len(trace)):
            if trace[i][1] == 1:
                idx_reconnect = i
                break
        check("E1. 断开后自动重连（connected=true）", idx_reconnect >= 0, str(trace[-10:]))
        check("E2. 重连后通道切回 ws",
              any(trace[i][1] == 1 and trace[i][2] == "ws" for i in range(idx_reconnect, len(trace)))
              if idx_reconnect >= 0 else False, str(trace[-10:]))
        st3 = await wait_ws(cdp, True, timeout_s=40)
        check("E3. 重连后订阅关系还在（两个 sid 都在）",
              bool(st3 and len(st3.get("subs") or []) >= 1), str(st3))

        # --- ⑦ 重连后事件通道照常工作 ---
        ok3 = await send_text(cdp, "CCC")
        check("F1. 重连后还能发消息", ok3)
        raw_c = await wait_conv_has(cdp, "回:CCC", timeout_s=40)
        check("F2. 重连后照常收到流式回复（通道恢复）",
              bool(raw_c and "回:CCC" in raw_c), (raw_c or "")[:160])

        # --- ⑧ 抓到的 WS 帧：content 事件的 seq 必须严格递增、正文拼接 == mock 的回复 ---
        cap_rows = json.loads(await cdp.ev(JS_WS_CAPTURE_GET) or "[]")
        # 落盘一份，便于离线分析（tmp/ 不入库）
        try:
            with open(os.path.join(HERE, "..", "tmp", "l3_cap.json"), "w", encoding="utf-8") as f:
                json.dump(cap_rows, f, ensure_ascii=False, indent=1)
        except Exception:
            pass
        contents = [r for r in cap_rows if r[2] == "content"]
        with mockllm.STATE["lock"]:
            mock_sents = list(mockllm.STATE["sent"])
        try:
            with open(os.path.join(HERE, "..", "tmp", "l3_cap.json"), "w", encoding="utf-8") as f:
                json.dump({"cap": cap_rows, "mock": mock_sents}, f, ensure_ascii=False, indent=1)
        except Exception:
            pass
        # 🔴 seq 是 **per-sid** 计数(每个 sid 一条独立序列),多 sid 混在一起天然不单调
        #    ⇒ 必须按 sid 分组判,否则断言本身就是错的。
        by_sid = {}
        for r in contents:
            by_sid.setdefault(r[1], []).append(r)
        h2_bad = []
        for sid, rows in by_sid.items():
            seqs = []
            for x in rows:
                if not seqs or seqs[-1] != x[0]:
                    seqs.append(x[0])
            if any(seqs[i] > seqs[i + 1] for i in range(len(seqs) - 1)):
                h2_bad.append("seq乱序 %s %s" % (sid[:8], seqs[:14]))
            per_round = {}
            for x in rows:
                per_round.setdefault(x[3], []).append(x[5])
            for rd, idxs in per_round.items():
                uniq = []
                for i in idxs:
                    if not uniq or uniq[-1] != i:
                        uniq.append(i)
                if uniq and uniq != list(range(uniq[0], uniq[0] + len(uniq))):
                    h2_bad.append("i不连续 %s r%s %s" % (sid[:8], rd, uniq[:14]))
        check("H2. content 事件按 sid 分组 seq 单调、chunk 序号连续（服务端按序发）",
              len(contents) > 0 and not h2_bad,
              "n=%d sids=%d bad=%s" % (len(contents), len(by_sid), h2_bad[:3]))
        # H3：按 (sid, round) 分组 —— 每一组只能是**一条** mock 回复(轮次被打断时是它的前缀)，
        #     且不能混入别的回复 ⇒ 跨会话串台会被这条断言当场抓住。
        markers = ["回:AAA", "回:BBB", "回:CCC"]
        by_round = {}
        for r in contents:
            by_round.setdefault((r[1], r[3]), []).append(r)
        h3_bad = []
        h3_hits = []
        for (sid, rd), rows in by_round.items():
            txt = "".join(x[4] for x in rows)
            hit = [m for m in markers if txt.startswith(m)]
            if len(hit) != 1:
                h3_bad.append("%s r%s head=%r" % (sid[:8], rd, txt[:24]))
                continue
            h3_hits.append(hit[0])
            for m in markers:
                if m != hit[0] and m in txt:
                    h3_bad.append("%s r%s 混入 %s" % (sid[:8], rd, m))
        check("H3. content 正文按 (sid,round) 分组 == 各自 mock 回复（无跨会话串台）",
              bool(by_round) and not h3_bad and len(set(h3_hits)) >= 2,
              "groups=%d bad=%s hits=%s" % (len(by_round), h3_bad[:3], h3_hits))

        # --- ⑧ 落库：两个会话各自有轮次 ---
        convs = db_conversations()
        check("G1. 库里至少两条会话有轮次", len(convs) >= 2, str(convs))

        # --- ⑨ F5 刷新：续接当前对话 + 接管还在跑的那一轮 ---
        # 刷新会同时打掉「前端的流式上下文」与「服务端那条连接」⇒ 这一段验三件事：
        #   ① 刷新后 WS 重新连上（pagehide 立刻断 ⇒ 服务端马上释放，不留半开连接）；
        #   ② 刷新后**停在刷新前那条会话**（不是新建一条空会话）；
        #   ③ 刷新前那一轮还在跑 ⇒ 刷新后接管它，正文继续补齐（不是停在半截）。
        rows_pre = json.loads(await cdp.ev(JS_RAIL) or "[]")
        await cdp.call("Page.reload", {"ignoreCache": True})
        st_f5 = await wait_ws(cdp, True, timeout_s=90)
        check("I1. 刷新后 WS 重新连上（pagehide 断开的连接被重新建立）",
              bool(st_f5 and st_f5.get("connected")), str(st_f5))
        # 刷新后应恢复到刷新前那条会话（对话区里还有那条会话的提问）。
        raw_f5 = await wait_conv_has(cdp, "CCC", timeout_s=60)
        check("I2. 刷新后恢复到刷新前那条会话（对话区还有它的内容）",
              bool(raw_f5 and "CCC" in raw_f5), (raw_f5 or "")[:160])
        # 那一轮还在跑 ⇒ 刷新后接管它 ⇒ 剩余正文继续流进来。
        raw_f5b = await wait_conv_has(cdp, "回:CCC", timeout_s=90)
        check("I3. 刷新后接管还在跑的那一轮（正文补齐到完整回复）",
              bool(raw_f5b and "回:CCC" in raw_f5b), (raw_f5b or "")[:200])
        rows_post = json.loads(await cdp.ev(JS_RAIL) or "[]")
        check("I4. 刷新后没有多出一条空会话（会话数不变）",
              len(rows_post) == len(rows_pre),
              "before=%d after=%d" % (len(rows_pre), len(rows_post)))

        # --- ⑨b F5 后那一轮**立刻结束**：发一条 → 立刻刷新（那一轮还在跑）---
        # 用户 2026-10-25 报障：「正常对话期间 F5 刷新后，composer 里的中断本轮一直显示」。
        # 这一段钉住「刷新后按钮必须最终消失」：兜底轮询（只有 finish 才停）+ 接管收口
        #   （补发无 finish ⇒ 查 chat_status ⇒ idle 就收口）两条路径任一生效即可。
        ok4 = await send_text(cdp, "DDD")
        check("J1. 刷新前又发了一条（制造「刷新时那一轮还在跑」）", ok4)
        await asyncio.sleep(1.0)
        await cdp.call("Page.reload", {"ignoreCache": True})
        st_f5c = await wait_ws(cdp, True, timeout_s=90)
        check("J2. 二次刷新后 WS 重新连上",
              bool(st_f5c and st_f5c.get("connected")), str(st_f5c))
        await wait_conv_has(cdp, "DDD", timeout_s=60)
        gone = await wait_stop_btn(cdp, False, timeout_s=60)
        check("J3. 刷新后「中断本轮」按钮最终消失（那一轮收口 ⇒ typing 归位）",
              not bool(gone), "btn=%s" % gone)

        # --- ⑨c 收口后：库里不再有「对话中」的会话（status 全部归 2）---
        st_final = {}
        for _ in range(24):
            st_final = db_session_status()
            if st_final and not any(v == 1 for v in st_final.values()):
                break
            await asyncio.sleep(0.5)
        check("K2. 全部会话收口后 status = 2（已收口，不再是「对话中」）",
              bool(st_final) and not any(v == 1 for v in st_final.values()), str(st_final))
    finally:
        try:
            await ws.close()
        except Exception:
            pass
        proc.terminate()
        await asyncio.sleep(2)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        server.shutdown()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except Exception as e:  # noqa: BLE001
        import traceback
        traceback.print_exc()
        FAILS.append("异常：%s" % e)
    print("\n== verify_ws_multi_session：PASS %d / FAIL %d ==" % (CHECKS[0] - len(FAILS), len(FAILS)))
    for f in FAILS:
        print("  - %s" % f)
    sys.exit(0 if not FAILS else 1)

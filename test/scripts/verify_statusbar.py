#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_statusbar.py —— Z1 顶栏（.ae-topbar）端到端（沙箱 + mock LLM + 真人路径）。

被测需求（用户 2026-10-22）：
    「ae-topbar 里面 把中断本轮的按钮去掉，conversationid,projectid 也去掉。
      ae-meta 里面 增加 每秒 x token 信息。」

锁三件事：
  ① 顶栏里**没有**「中断本轮」按钮（中断能力仍在输入框区的发送按钮 + Esc 快捷键）
  ② 顶栏里**没有** conversation_id / project_id 两枚药丸
  ③ 顶栏的 ae-meta 里**真出现**「每秒 x token」（tok/s）

🔴 第 ③ 条的根因（实测，不是猜测）：
    **tps 以前根本到不了前端** —— C++ 只在**独立的 Token 事件**上算速率，
    content 事件的 tps 恒为 0 ⇒ encodeContent 的「tps>0 才写该字段」条件永不满足
    ⇒ 协议层压根不带这个字段 ⇒ 界面上的「tok/s」是**死的**（界面上写了、永远不显示）。
    本闸门分三层取证，把「协议层有没有 tps」和「界面有没有显示」分开验：
      B1 协议层：content 事件里带 tps 且 > 0
      B2 运行模型态：runmodel 的 tps > 0
      B3 界面层：.ae-meta 里出现 "N tok/s"

链路：沙箱里的真 memoc.exe（CDP 驱动）→ **真点输入框 / 真逐字敲键盘 / 真按 Enter** →
    app 自己发 chat_start（model_id = 沙箱里种下的 mock 模型）→ mock LLM **逐字慢放**回一段正文
    （放慢 ⇒ 速率是个像样的数，不是几万）→ C++ 算 tps → 协议上链 → 顶栏显示。

前置：build/release 已构建（scripts\\build.ps1 -Config Release，含前端产物）。
用法：python test/scripts/verify_statusbar.py
"""
import asyncio
import json
import os
import socket
import sqlite3
import sys
import threading
import time
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gui_type  # noqa: E402
import sandbox_lib  # noqa: E402

SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_topbar")
WS = os.path.join(SBX, ".memoc", "workspace")
REG = os.path.join(WS, "registry.db")
CDP_PORT = 9381

PROVIDER = "mock-topbar"
MODEL = "mock-topbar-model"
USER_TEXT = "顶栏速率回归测试"

# mock LLM 的回复：逐字慢放（每字 12ms）⇒ 速率是个像样的几十 token/s。
# 🔴 v1.48.6 起「任务完成」看**显式完成信号**：正文带 <resultsummary> 才算「这一轮做完了」
#    （零工具调用但没信号 ⇒ 判「未完成」⇒ 续轮 ⇒ 连续超限判失败）。
REPLY = "顶栏现在应该显示每秒多少个 token 了。\n<resultsummary>已经做完了。</resultsummary>"

FAILS = []
CHECKS = [0]


def check(name, ok, detail=""):
    CHECKS[0] += 1
    print("%s  %s%s" % ("PASS" if ok else "FAIL", name, ("  [" + detail + "]") if detail else ""))
    if not ok:
        FAILS.append(name)
    return ok


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


PORT = free_port()
STATE = {"requests": []}


def make_handler():
    import http.server

    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):
            pass

        def do_POST(self):
            length = int(self.headers.get("Content-Length", 0))
            raw = self.rfile.read(length) if length else b"{}"
            try:
                req = json.loads(raw.decode("utf-8", errors="replace"))
            except Exception:
                req = {}
            STATE["requests"].append(req)
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Content-Length", "0")
            self.end_headers()
            for ch in REPLY:
                chunk = {"id": "c", "object": "chat.completion.chunk",
                         "created": int(time.time()), "model": MODEL,
                         "choices": [{"index": 0, "delta": {"content": ch},
                                      "finish_reason": None}]}
                self.wfile.write(
                    ("data: %s\n\n" % json.dumps(chunk, ensure_ascii=False)).encode("utf-8"))
                self.wfile.flush()
                time.sleep(0.012)   # 慢放 ⇒ 速率是个像样的数（不是几万）
            self.wfile.write(b"data: [DONE]\n\n")
            self.wfile.flush()

    return Handler


def seed_models():
    """在沙箱 registry.db 里种 mock 模型（app 起来之前写好 ⇒ 启动时读得到）。"""
    con = sqlite3.connect(REG)
    try:
        cur = con.cursor()
        now = int(time.time() * 1000)
        cur.execute("UPDATE models SET is_default=0")
        cur.execute(
            "INSERT INTO providers (name, display_name, icon, api_type, base_url, api_key,"
            " api_format, status, sort_order, extra, created_at, updated_at)"
            " VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
            (PROVIDER, PROVIDER, "", "openai",
             "http://127.0.0.1:%d/v1/" % PORT, "mock-key", "chat_completions", 1, 999, "{}", now, now))
        pid = cur.lastrowid
        cur.execute(
            "INSERT INTO api_endpoints (provider_id, path, label, api_type, is_default,"
            " status, sort_order) VALUES (?,?,?,?,?,?,?)",
            (pid, "/chat/completions", "Chat Completions", "openai", 1, 1, 0))
        cur.execute(
            "INSERT INTO models (provider_id, model_id, display_name, model_type, is_default,"
            " status, context_window, max_output, pricing, extra, sort_order, created_at,"
            " updated_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)",
            (pid, MODEL, MODEL, "text", 1, 1, 131072, 2048, "{}", "{}", 999, now, now))
        con.commit()
    finally:
        con.close()


class Cdp:
    """CDP 客户端：call 发命令，ev 执行页面表达式。"""

    def __init__(self, ws):
        self.ws = ws
        self.seq = 0

    async def call(self, method, params=None):
        self.seq += 1
        await self.ws.send(json.dumps({"id": self.seq, "method": method, "params": params or {}}))
        deadline = time.time() + 20
        while time.time() < deadline:
            msg = json.loads(await self.ws.recv())
            if msg.get("id") == self.seq:
                if "error" in msg:
                    raise RuntimeError("%s 失败: %s" % (method, msg["error"]))
                return msg.get("result", {})
        return {}

    async def ev(self, expr):
        r = await self.call("Runtime.evaluate",
                            {"expression": expr, "returnByValue": True, "awaitPromise": True})
        res = r.get("result", {})
        if res.get("subtype") == "error" or "exceptionDetails" in r:
            raise RuntimeError("页面表达式异常: %s" % json.dumps(r, ensure_ascii=False)[:200])
        return res.get("value")


JS_BOX = """(() => {
  const el = document.querySelector('textarea.cin');
  if (!el) return null;
  const r = el.getBoundingClientRect();
  return {x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
          w: r.width, h: r.height};
})()"""

JS_FOCUS = """(() => {
  const el = document.querySelector('textarea.cin');
  if (!el) return false;
  return document.activeElement === el;
})()"""

JS_VALUE = """(() => {
  const el = document.querySelector('textarea.cin');
  return el ? el.value : null;
})()"""

# 顶栏内容：文本 / 按钮 / 药丸 / ae-meta 文本
JS_TOPBAR = """(() => {
  const el = document.querySelector('.ae-topbar');
  if (!el) return null;
  const pills = Array.from(el.querySelectorAll('.pill'));
  const meta = el.querySelector('.ae-meta');
  return JSON.stringify({
    text: el.textContent || '',
    buttons: el.querySelectorAll('button').length,
    buttonText: Array.from(el.querySelectorAll('button')).map(b => (b.textContent || '').trim()).join('|'),
    pills: pills.map(p => (p.textContent || '').trim()),
    meta: meta ? (meta.textContent || '').trim() : '',
  });
})()"""

# 协议层取样：**两条通道都要抓** —— WS 是默认主通道，老 CEF 桥是兜底通道。
# 🔴 WS 抓帧必须 patch **WebSocket.prototype** 的 onmessage setter
#    （EventTarget.prototype 上没有 setter），且只对**之后新建**的 socket 生效
#    ⇒ 装完钩子必须强制重连一次（重连会新建 socket），否则这轮的事件抓不到。
JS_HOOK_EVENTS = """(() => {
  if (window.__evLog) return 'already';
  window.__evLog = [];
  const orig = window.onCppEvent;
  window.onCppEvent = function (ev) {
    try {
      if (ev && ev.t === 'content') {
        window.__evLog.push({tps: ev.tps === undefined ? null : ev.tps, r: ev.r});
      }
    } catch (e) { /* ignore */ }
    return orig && orig.apply(this, arguments);
  };
  let proto = null;
  let desc = null;
  const cands = [window.WebSocket && window.WebSocket.prototype,
                 window.EventTarget && window.EventTarget.prototype];
  for (const p of cands) {
    if (!p) continue;
    const d = Object.getOwnPropertyDescriptor(p, 'onmessage');
    if (d && d.set) { proto = p; desc = d; break; }
  }
  if (!proto) return 'no-ws-setter';
  Object.defineProperty(proto, 'onmessage', {
    configurable: true,
    get() { return desc.get ? desc.get.call(this) : this.__om; },
    set(fn) {
      const self = this;
      const wrapped = function (ev) {
        try {
          const m = JSON.parse(ev.data);
          const inner = (m && m.t === 'ev' && m.ev) ? m.ev : null;
          if (inner && inner.t === 'content') {
            window.__evLog.push({tps: inner.tps === undefined ? null : inner.tps, r: inner.r});
          }
        } catch (_) { /* ignore */ }
        return fn && fn.call(self, ev);
      };
      desc.set.call(this, wrapped);
    }
  });
  return 'ok';
})()"""

# 强制断开当前 WS（让 transport 重建 socket ⇒ 上面装的钩子对新 socket 生效）。
JS_WS_CLOSE = """(() => {
  try {
    if (window.__memocWs && window.__memocWs.close) return window.__memocWs.close();
  } catch (e) { /* ignore */ }
  return false;
})()"""

# WS 连接状态（connected / channelMode）。
JS_WS_STATE = """(() => {
  try {
    if (window.__memocWs && window.__memocWs.state) return JSON.stringify(window.__memocWs.state());
  } catch (e) { /* ignore */ }
  return '{}';
})()"""

JS_EV_TPS = """(() => {
  const log = window.__evLog || [];
  const withTps = log.filter(e => typeof e.tps === 'number' && e.tps > 0);
  return JSON.stringify({total: log.length, withTps: withTps.length,
                          max: withTps.reduce((m, e) => Math.max(m, e.tps), 0)});
})()"""

# 运行模型态的 tps（React fiber 读真实 props，不从 DOM 反推）
JS_MODEL_TPS = """(() => {
  const el = document.querySelector('.ae-topbar');
  if (!el) return JSON.stringify({err: 'no .ae-topbar'});
  const key = Object.keys(el).find(k => k.startsWith('__reactFiber$')
    || k.startsWith('__reactInternalInstance$'));
  let fiber = key ? el[key] : null;
  for (let d = 0; fiber && d < 40; d++) {
    const p = fiber.memoizedProps;
    if (p && p.model && typeof p.model === 'object' && 'tps' in p.model) {
      return JSON.stringify({tps: p.model.tps, round: p.model.round, model: p.model.model});
    }
    fiber = fiber.return;
  }
  return JSON.stringify({err: 'no model prop'});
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
    await ws.send(json.dumps({"id": 1, "method": "Target.attachToTarget",
                              "params": {"targetId": page["id"], "flatten": True}}))
    sid = None
    while True:
        msg = json.loads(await ws.recv())
        if msg.get("id") == 1:
            sid = msg["result"]["sessionId"]
            break
    return proc, Cdp(ws), ws


async def wait_ready(cdp, timeout_s=60):
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        box = await cdp.ev(JS_BOX)
        if box and box.get("w", 0) > 0:
            return box
        await asyncio.sleep(1.0)
    return None


def parse_tps(meta_text):
    """从 '... 42.1 tok/s ...' 里抠出数值（抠不到返回 None）。"""
    import re
    m = re.search(r"([0-9]+(?:\.[0-9]+)?)\s*tok/s", meta_text or "")
    return float(m.group(1)) if m else None


async def main():
    import http.server

    print("==== 顶栏（.ae-topbar）端到端（沙箱 + mock LLM + 真人路径）====")
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    seed_models()

    server = http.server.ThreadingHTTPServer(("127.0.0.1", PORT), make_handler())
    threading.Thread(target=server.serve_forever, daemon=True).start()
    print("  沙箱 = %s" % SBX)
    print("  mock LLM = http://127.0.0.1:%d" % PORT)

    proc, cdp, ws = await launch()
    if not cdp:
        check("沙箱 app 启动 / CDP 就绪", False)
        server.shutdown()
        return
    print("  CDP 就绪")
    try:
        box = await wait_ready(cdp)
        if not check("A0. webview 首屏就绪（输入框渲染出来）", bool(box), str(box)):
            return

        # ---- 顶栏静态形态（还没跑任何一轮，界面上就该是「去掉后」的样子）----
        raw = await cdp.ev(JS_TOPBAR)
        tb = json.loads(raw) if raw else None
        if not check("B0. 顶栏渲染出来了", tb is not None, raw or ""):
            return
        check("B1. 顶栏里没有「中断本轮」按钮（0 个 button）", tb.get("buttons", 0) == 0,
              "buttons=%d text=%s" % (tb.get("buttons", -1), tb.get("buttonText", "")))
        check("B2. 顶栏文本里没有「中断本轮」", "中断本轮" not in tb.get("text", ""),
              tb.get("text", "")[:120])
        check("B3. 顶栏里没有 conv / project 药丸",
              not tb.get("pills") and "conv" not in tb.get("text", "").lower()
              and "project" not in tb.get("text", "").lower(),
              json.dumps(tb.get("pills", []), ensure_ascii=False))

        # ---- 真人路径跑一轮 ⇒ 顶栏要出现 tok/s ----
        await click(cdp, box["x"], box["y"])
        check("A1. 点击输入框后真的拿到焦点", await cdp.ev(JS_FOCUS) is True)

        # 先包住事件通道（协议层取样）
        check("A2. 事件通道取样钩子装上", (await cdp.ev(JS_HOOK_EVENTS)) in ("ok", "already"))
        # 🔴 WS 抓帧钩子只对**新建**的 socket 生效 ⇒ 强制重连一次再跑这轮。
        await cdp.ev(JS_WS_CLOSE)
        deadline = time.time() + 40
        ws_ok = False
        while time.time() < deadline:
            st = json.loads(await cdp.ev(JS_WS_STATE) or "{}")
            if st.get("connected"):
                ws_ok = True
                break
            await asyncio.sleep(0.5)
        check("A2b. 强制重连后 WS 重新连上（抓帧钩子对新 socket 生效）", ws_ok,
              await cdp.ev(JS_WS_STATE))

        await gui_type.type_text(cdp, USER_TEXT)
        value = await cdp.ev(JS_VALUE)
        check("A3. 逐字敲进去的字进了输入框", value == USER_TEXT, repr(value))

        await press_enter(cdp)
        deadline = time.time() + 120
        while time.time() < deadline and not STATE["requests"]:
            await asyncio.sleep(0.5)
        check("A4. mock LLM 真收到请求（这轮真的跑了）", len(STATE["requests"]) >= 1,
              "requests=%d" % len(STATE["requests"]))

        # 等这轮收口（正文落库 ⇒ 顶栏也该收口）
        deadline = time.time() + 60
        top = None
        while time.time() < deadline:
            raw = await cdp.ev(JS_TOPBAR)
            top = json.loads(raw) if raw else top
            if top and parse_tps(top.get("meta", "")) is not None:
                break
            await asyncio.sleep(1.0)

        # ---- 分层取证：协议层 / 运行模型态 / 界面层 ----
        ev_tps = json.loads(await cdp.ev(JS_EV_TPS) or "{}")
        check("C1. 协议层：content 事件带 tps 且 > 0（以前恒 0 ⇒ 字段压根不上链）",
              ev_tps.get("withTps", 0) > 0, json.dumps(ev_tps, ensure_ascii=False))
        check("C1b. 协议层：慢放流速是个像样的数（< 5000 tok/s，说明不是瞬间灌完的假值）",
              0 < ev_tps.get("max", 0) < 5000, "max=%s" % ev_tps.get("max"))

        model = json.loads(await cdp.ev(JS_MODEL_TPS) or "{}")
        check("C2. 运行模型态：runmodel 的 tps > 0（fiber 读真实 props）",
              model.get("tps", 0) > 0, json.dumps(model, ensure_ascii=False))

        if not check("C3. 界面层：顶栏 ae-meta 里出现 tok/s", top is not None
                     and parse_tps(top.get("meta", "")) is not None,
                     (top or {}).get("meta", "")):
            print("  [diag] 顶栏 meta = %r" % ((top or {}).get("meta", "")))
        else:
            v = parse_tps(top.get("meta", ""))
            check("C4. tok/s 数值合理（> 0）", v is not None and v > 0, str(v))
            check("C5. 顶栏里仍然没有「中断本轮」按钮（跑完之后也一样）",
                  top.get("buttons", 0) == 0, "buttons=%d" % top.get("buttons", -1))
            check("C6. 顶栏里仍然没有 conv / project 药丸（跑完之后也一样）",
                  not top.get("pills") and "conv" not in top.get("text", "").lower()
                  and "project" not in top.get("text", "").lower(),
                  json.dumps(top.get("pills", []), ensure_ascii=False))
            print("  [diag] 顶栏 meta = %r" % top.get("meta", ""))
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
    print("\n== verify_statusbar：PASS %d / FAIL %d ==" % (CHECKS[0] - len(FAILS), len(FAILS)))
    sys.exit(0 if not FAILS else 1)

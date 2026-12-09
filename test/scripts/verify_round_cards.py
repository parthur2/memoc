#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_round_cards.py —— 对话区「工具卡回到它发生的那一轮」端到端（真实 UI 路径）。

被测缺陷（用户 2026-10-21 报障：**新版本对话显示乱掉，工具卡全堆在最下面**）：

  一条助手消息 = 一次提问的**全部执行轮**。工具卡要回到它发生的那一轮，前提是
  「轮块（rounds[]）」在**收口后还在**、且**每轮正文各归各位**。两个前提各坏过一次：

  🔴 缺陷一：收口时轮块被清空 ⇒ 工具卡失去归属、全堆到最下面
    后端 finish 事件 / done 回包给的正文 = `assistant_stream_text` = **末轮正文**
    （事件流累加器每轮清空，见 src/midware/_util/midware.h）；
    而前端已流出的是**全轮拼接** ⇒ 多轮任务收口必然「对不上」⇒ 走覆盖分支。
    旧实现在覆盖时把 rounds 清空 ⇒ 助手消息退回「整条正文一段」渲染
    ⇒ 每张工具卡都失去所属轮号（coveredRounds 覆盖不到）⇒ 全被当成孤儿
    ⇒ 堆到对话最下面的「更早轮次」块（用户看到的现象）。
    现在收口只覆盖**末轮**正文，轮块结构保留 ⇒ 工具卡各归各位。

  🔴 缺陷二：轮号在薄封装里被吞 ⇒ 各轮正文互相覆盖、只剩末轮
    `useAppState.js` 的 `queueDelta` 薄封装只接 (sid, delta)，没接住调用方传的 ev.r
    ⇒ 缓冲里的轮号恒为 0 ⇒ 正文全灌进**最后一块**；再叠加 rAF 合帧的时序
    （工具事件立即 dispatch、正文晚一拍 flush）⇒ 收口时被末轮正文覆盖
    ⇒ **前几轮的正文彻底消失**（用户那条会话只剩最后一张天气表）。

  ⚠️ 为什么必须有这条（`verify_round_blocks.py` 只查后端回包，从不查 DOM）：
    轮号键对得上 ≠ 工具卡真的挂进了那一轮的块里。后端回包完全正确、DOM 照样可能全堆在底部。
    ⇒ 必须真点、真跑、真看 DOM。

链路：沙箱里的真 memoc.exe（CDP 驱动）→ **真点输入框 / 真逐字敲键盘 / 真按 Enter** →
  app 自己发 chat_start（model_id = 沙箱里种下的 mock 模型）→ mock LLM 回**三轮**
  （前两轮各带一次工具调用）→ 收口 → 断言对话区 DOM 的轮块与工具卡归属。

断言：
  A) 真人路径：输入框拿到焦点、敲进去的字真在输入框里、Enter 真触发了发送
  B) mock LLM 真收到 3 次请求（这轮真的是多轮任务）
  C) 助手消息被拆成 3 个轮块（r1/r2/r3）—— 分轮渲染
  D) 两张工具卡各自在**自己的轮块里**（r1 一张、r2 一张）
  E) **没有**「更早轮次」孤儿块（.rblk-extra）—— 工具卡没被堆到最下面
  F) 落库：roundlist 3 行、toolcalls 2 行且轮号 = 会话累计轮号 1/2
  G) **各轮正文互不覆盖**（第一轮/第二轮正文还在，没被末轮正文盖掉）
  H) 重开该会话（重启 app → 点左栏那条）后，工具卡与正文**仍**在各自的轮块里（历史回放同口径）

前置：build/release 已构建（scripts\\build.ps1 -Config Release，含前端产物）。
用法：python test/scripts/verify_round_cards.py
"""
import asyncio
import glob
import json
import os
import socket
import sqlite3
import sys
import threading
import time
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gui_type  # noqa: E402
import sandbox_lib  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_rcards")
WS = os.path.join(SBX, ".memoc", "workspace")
REG = os.path.join(WS, "registry.db")
CDP_PORT = 9371

PROVIDER = "mock-rcards"
MODEL = "mock-rcards-model"
USER_TEXT = "多轮工具卡回归测试"

# mock LLM 的三轮回复：前两轮各带一次工具调用（agent 解析协议 XML → 真的执行工具）。
R1 = "第一轮正文：先执行一条命令。"
R2 = "第二轮正文：再执行一条命令。"
# 🔴 v1.48.6 起「任务完成」看**显式完成信号**：末轮（没有工具调用的那轮）必须带 <resultsummary>，
#    否则判「未完成」⇒ 续轮 ⇒ 轮数变多（3 轮 → 5 轮）⇒ 本闸门的轮块/落库断言全乱。
R3 = "第三轮正文：结论已经明确。\n<resultsummary>已经做完了。</resultsummary>"

FAILS = []
CHECKS = [0]
STATE = {"requests": []}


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


def tool_call(name, params):
    inner = "".join("<parameter=%s>%s</parameter>" % (k, v) for k, v in params.items())
    return "<tool_call><function=%s>%s</function></tool_call>" % (name, inner)


REPLIES = [
    R1 + "\n" + tool_call("shell", {"cmd": "echo memoc-rc-1"}),
    R2 + "\n" + tool_call("shell", {"cmd": "echo memoc-rc-2"}),
    R3,
]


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
            idx = min(len(STATE["requests"]) - 1, len(REPLIES) - 1)
            body_text = REPLIES[idx]
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Content-Length", "0")
            self.end_headers()
            for ch in body_text:
                chunk = {"id": "c", "object": "chat.completion.chunk",
                         "created": int(time.time()), "model": MODEL,
                         "choices": [{"index": 0, "delta": {"content": ch},
                                      "finish_reason": None}]}
                self.wfile.write(
                    ("data: %s\n\n" % json.dumps(chunk, ensure_ascii=False)).encode("utf-8"))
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
            (PROVIDER, PROVIDER, "", "openai", "http://127.0.0.1:%d/v1/" % PORT, "mock-key",
             "chat_completions", 1, 999, "{}", now, now))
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


JS_BOX = """(() => {
  const el = document.querySelector('textarea.cin');
  if (!el) return null;
  const r = el.getBoundingClientRect();
  return {x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
          w: r.width, h: r.height};
})()"""

JS_FOCUS = """(() => {
  const el = document.querySelector('textarea.cin');
  return !!el && document.activeElement === el;
})()"""

JS_VALUE = """(() => {
  const el = document.querySelector('textarea.cin');
  return el ? el.value : null;
})()"""

# 对话区结构：每条消息的轮块（.rblk）+ 工具卡（.tc）分布。
JS_DOM = """(() => {
  const out = [];
  document.querySelectorAll('.conv .msg').forEach((m) => {
    const av = m.querySelector('.mav');
    const body = m.querySelector('.mb');
    const blocks = [];
    if (body) {
      body.querySelectorAll(':scope > .rblk').forEach((b) => {
        const no = b.querySelector('.rblk-no');
        blocks.push({
          no: no ? (no.innerText || '').trim() : '',
          extra: b.classList.contains('rblk-extra'),
          cards: b.querySelectorAll('.tc').length,
          text: (b.innerText || '').replace(/\\s+/g, ' ').slice(0, 60),
        });
      });
    }
    out.push({
      role: av && av.classList.contains('u') ? 'user' : 'assistant',
      blocks: blocks,
      tcTotal: m.querySelectorAll('.tc').length,
      tcInExtra: m.querySelectorAll('.rblk-extra .tc').length,
    });
  });
  return JSON.stringify(out);
})()"""

JS_CARDS = """(() => {
  const cards = [];
  document.querySelectorAll('.conv .tc').forEach((el) => {
    const blk = el.closest('.rblk');
    const no = blk ? blk.querySelector('.rblk-no') : null;
    const nm = el.querySelector('.tc-head-name');
    const sm = el.querySelector('.tc-head-summary');
    cards.push({
      name: nm ? (nm.innerText || '') : '',
      summary: sm ? (sm.innerText || '') : '',
      extra: !!(blk && blk.classList.contains('rblk-extra')),
      round: no ? (no.innerText || '').trim() : '',
      inBlock: !!blk,
    });
  });
  return JSON.stringify(cards);
})()"""

JS_RAIL = """(() => JSON.stringify(Array.from(document.querySelectorAll('.z-it')).map((e, i) => {
  const r = e.getBoundingClientRect();
  // 左栏行的 React props 里带 conversation_id（会话标题可能为空 ⇒ 不能按标题认人）。
  const key = Object.keys(e).find((k) => k.startsWith('__reactFiber$')
    || k.startsWith('__reactInternalInstance$'));
  let cid = '';
  let fiber = key ? e[key] : null;
  for (let d = 0; fiber && d < 12; d++) {
    const p = fiber.memoizedProps;
    if (p && p.s && p.s.conversation_id) { cid = p.s.conversation_id; break; }
    fiber = fiber.return;
  }
  return {i: i, cid: cid, title: e.getAttribute('title') || '',
          x: r.left + r.width / 2, y: r.top + r.height / 2};
})))()"""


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
    return proc, Cdp(ws), ws


async def wait_ready(cdp, timeout_s=60):
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        box = await cdp.ev(JS_BOX)
        if box and box.get("w", 0) > 0:
            return box
        await asyncio.sleep(1.0)
    return None


async def wait_dom(cdp, want_blocks, timeout_s=120):
    """等助手消息出现 want_blocks 个轮块（收口后轮块仍在 = 关键信号）。"""
    deadline = time.time() + timeout_s
    last = None
    while time.time() < deadline:
        raw = await cdp.ev(JS_DOM)
        last = json.loads(raw) if raw else []
        for m in last:
            if m["role"] == "assistant" and len(m["blocks"]) >= want_blocks:
                return m
        await asyncio.sleep(1.0)
    if last is not None:
        print("    [调试] 对话区消息数=%d 内容=%s" % (
            len(last), json.dumps(last, ensure_ascii=False)[:1200]))
    return None


def db_rows():
    """沙箱库里的 roundlist / toolcalls（轮号真源）+ 最新会话的 conversationId。"""
    rounds, tools = [], []
    cid = ""
    for db in sorted(glob.glob(os.path.join(WS, "*", "*", "project.db"))):
        con = sqlite3.connect("file:%s?mode=ro" % db.replace("\\", "/"), uri=True)
        try:
            for r in con.execute("SELECT round_no, content FROM roundlist ORDER BY round_id").fetchall():
                rounds.append((r[0], r[1] or ""))
            for r in con.execute("SELECT roundid, tool_name FROM toolcalls ORDER BY toolcall_id").fetchall():
                tools.append((r[0], r[1]))
            row = con.execute("SELECT conversationId FROM conversationlist ORDER BY conv_id DESC LIMIT 1").fetchone()
            if row and not cid:
                cid = row[0]
        except sqlite3.Error:
            pass
        finally:
            con.close()
    return rounds, tools, cid


def assert_layout(tag, msg, cards):
    """对一条助手消息断言「工具卡各归各位、没堆到最下面、正文各轮分开」。"""
    if not msg:
        check("%s 助手消息有轮块" % tag, False, "没拿到助手消息")
        return
    blocks = msg["blocks"]
    real = [b for b in blocks if not b["extra"]]
    extra = [b for b in blocks if b["extra"]]
    check("%s 助手消息拆成 3 个轮块" % tag, len(real) == 3,
          "轮块=%d %s" % (len(real), [b["no"] for b in real]))
    check("%s 轮块标签 = r1/r2/r3" % tag, [b["no"] for b in real] == ["r1", "r2", "r3"],
          str([b["no"] for b in real]))
    check("%s 没有「更早轮次」孤儿块（工具卡没被堆到最下面）" % tag, not extra,
          "孤儿块=%d" % len(extra))
    check("%s 工具卡总数 = 2" % tag, msg["tcTotal"] == 2, "tc=%d" % msg["tcTotal"])
    check("%s 孤儿块里没有工具卡" % tag, msg["tcInExtra"] == 0, "extra 里 %d 张" % msg["tcInExtra"])
    per = [b["cards"] for b in real]
    check("%s 工具卡在自己的轮块里（r1/r2 各一张、r3 没有）" % tag, per == [1, 1, 0], str(per))
    # 各轮正文不能互相覆盖（轮号漏传时，前几轮的正文会被末轮正文盖掉）。
    texts = [b["text"] for b in real]
    check("%s 第一轮正文还在（没被末轮覆盖）" % tag, "第一轮" in texts[0], texts[0])
    check("%s 第二轮正文还在（没被末轮覆盖）" % tag, "第二轮" in texts[1], texts[1])
    check("%s 第三轮正文 = 末轮结论" % tag, "第三轮" in texts[2], texts[2])
    # 🔴 每张卡都必须挂在**某个**轮块里（不许有游离的卡）。
    check("%s 每张工具卡都在轮块里" % tag, all(c["inBlock"] for c in cards),
          str([c for c in cards if not c["inBlock"]]))
    # 🔴 卡头摘要 = 工具的**主目标**（命令内容），不是工具名（用户 2026-10-25 报障：
    #    协议字段 desc 在 midware 端恒等于工具名 ⇒ 卡头显示成字面量 "shell"）。
    check("%s 卡头显示命令内容（不是工具名）" % tag,
          bool(cards) and all(c["summary"].startswith("echo memoc-rc") for c in cards),
          str([(c["name"], c["summary"]) for c in cards]))
    # 🔴 没有工具卡掉进「更早轮次」块（那正是用户报的「更早轮次以下的内容还是出现了」）。
    check("%s 没有工具卡掉进「更早轮次」块" % tag, not any(c["extra"] for c in cards),
          str([c["summary"] for c in cards if c["extra"]]))


async def fetch_cards(cdp):
    raw = await cdp.ev(JS_CARDS)
    return json.loads(raw) if raw else []


async def phase_live(cdp):
    """阶段一：真人路径跑一轮多轮任务 → 断言实时对话区的 DOM。"""
    box = await wait_ready(cdp)
    if not check("A0. webview 首屏就绪（输入框渲染出来）", bool(box), str(box)):
        return
    await click(cdp, box["x"], box["y"])
    check("A1. 点击输入框后真的拿到焦点", await cdp.ev(JS_FOCUS) is True)

    await gui_type.type_text(cdp, USER_TEXT)
    value = await cdp.ev(JS_VALUE)
    check("A2. 逐字敲进去的字进了输入框", value == USER_TEXT, repr(value))

    await press_enter(cdp)
    deadline = time.time() + 120
    while time.time() < deadline and len(STATE["requests"]) < 3:
        time.sleep(0.5)
    check("B. mock LLM 真收到 3 次请求（这轮真是多轮任务）", len(STATE["requests"]) >= 3,
          "requests=%d" % len(STATE["requests"]))
    if STATE["requests"]:
        used = str(STATE["requests"][0].get("model") or "")
        check("B2. 请求里的 model 是 mock 模型", MODEL in used, used[:80])

    msg = await wait_dom(cdp, 3, timeout_s=120)
    assert_layout("C", msg, await fetch_cards(cdp))

    rounds, tools, cid = db_rows()
    check("F1. 落库 3 个执行轮", len(rounds) == 3, "rounds=%d" % len(rounds))
    check("F2. 落库 2 条工具调用行", len(tools) == 2, "tools=%d" % len(tools))
    check("F3. 工具行轮号 = 会话累计轮号 1/2", sorted(t[0] for t in tools) == [1, 2],
          str([t[0] for t in tools]))
    # 🔴 界面上的工具卡数 == 库里的工具行数（用户 2026-10-25 报障：
    #    「roundlist 里面的内容跟显示的内容就不一样」⇒ 显示与库必须逐条对得上）。
    cards = await fetch_cards(cdp)
    check("F4. 界面工具卡数 == 库里的工具行数（显示与库一致）", len(cards) == len(tools),
          "界面=%d 库=%d" % (len(cards), len(tools)))
    return cid


JS_USER_TEXT = """(() => {
  const rows = Array.from(document.querySelectorAll('.conv .msg .mav.u'));
  return rows.map((e) => ((e.parentElement || {}).innerText || '')).join('|');
})()"""


async def conv_has_user_text(cdp):
    """对话区里有没有我们那条用户消息（= 左栏那一行真的被点开了）。"""
    raw = await cdp.ev(JS_USER_TEXT)
    return bool(raw and USER_TEXT in raw)


async def wait_rail(cdp, cid, timeout_s=45):
    """等左栏把目标会话行加载出来（左栏的会话列表是异步拉的，不能一上来就点）。"""
    deadline = time.time() + timeout_s
    rows = []
    while time.time() < deadline:
        rows = json.loads(await cdp.ev(JS_RAIL) or "[]")
        for r in rows:
            if cid and r.get("cid") == cid:
                return r
        await asyncio.sleep(1.0)
    return None


async def phase_reopen(cid):
    """阶段二：重启 app（同一沙箱库）→ 点左栏那条会话 → 断言历史回放的 DOM。"""
    proc, cdp, ws = await launch()
    if not cdp:
        check("G0. 重启 app / CDP 就绪", False)
        return
    try:
        await wait_ready(cdp)
        hit = await wait_rail(cdp, cid)
        if not check("G1. 左栏能找到刚跑的那条会话", hit is not None,
                     "cid=%s" % cid):
            return
        # 🔴 刚启动的窗口，第一个鼠标事件可能只被「激活窗口」吃掉 ⇒ 真点并**验证是否切过去了**，
        #    没切过去就再点一次（最多 3 次）。每次都重新量坐标（左栏可能重排过）。
        opened = False
        for _ in range(3):
            hit = await wait_rail(cdp, cid, timeout_s=10) or hit
            await click(cdp, hit["x"], hit["y"])
            await asyncio.sleep(2.5)
            if await conv_has_user_text(cdp):
                opened = True
                break
        check("G1b. 点左栏后对话区真的切到了那条会话", opened)
        msg = await wait_dom(cdp, 3, timeout_s=60)
        assert_layout("G", msg, await fetch_cards(cdp))
    finally:
        await ws.close()
        proc.terminate()
        await asyncio.sleep(2)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)


async def main():
    import http.server

    print("==== 对话区工具卡归属端到端（沙箱 + mock 多轮 LLM + 真人路径）====")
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
        cid = await phase_live(cdp)
    finally:
        await ws.close()
        proc.terminate()
        await asyncio.sleep(2)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)

    try:
        await phase_reopen(cid)
    finally:
        server.shutdown()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except Exception as e:  # noqa: BLE001
        import traceback
        traceback.print_exc()
        FAILS.append("异常：%s" % e)
    print("\n== verify_round_cards：PASS %d / FAIL %d ==" % (CHECKS[0] - len(FAILS), len(FAILS)))
    sys.exit(0 if not FAILS else 1)

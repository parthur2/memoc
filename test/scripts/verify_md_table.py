#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_md_table.py —— 桌面端对话区「Markdown 表格」渲染端到端（真实 UI 路径）。

链路：沙箱里的真 memoc.exe（CDP 驱动）→ **真点输入框 / 真逐字敲键盘 / 真按 Enter** →
app 自己发 chat_start（model_id = 沙箱里种下的 mock 模型）→ mock LLM 回一段**含表格**的正文
→ 桌面端把表格渲染成 <table> → 结果落库。

🔴 为什么走真实 UI 路径（而不是直接调 window.cppBridge('chat_start')）：
   直接调桥**绕过了 React 的 sendMessage** ⇒ 前端既不把用户消息塞进会话状态、
   也不订阅该 sid 的事件 ⇒ 对话区 DOM 里根本没有这条消息（只有开场白）⇒ 测不到渲染。
   （`verify_web_desktop.py` 也有这个盲区：它只查请求体 + 落库，从没查过 DOM。）

🔴 为什么必须有这条：
   · `webui/selftest-markdown.mjs`（L2）只验**解析**（纯函数 ⇒ 出了块节点），
     渲染层（Markdown.jsx 出 <table>）没人验；
   · 前端改版很容易把渲染层改坏而 L2 照样全绿（解析没动）⇒ 假绿。

断言：
  A) 真人路径：输入框拿到焦点、敲进去的字真在输入框里、Enter 真触发了发送
  B) mock LLM 真收到请求（app 选中的确是沙箱里种的 mock 模型）
  C) 对话区 DOM 里有 .md-table（表格**真的渲染成了表**，不是一坨带竖线的纯文本）
  D) 表头 4 列、单元格文本与源文一致
  E) 数据行 3 行、每行单元格文本与源文一致
  F) 列对齐类正确（:--- 左 / :---: 中 / ---: 右 / 无冒号不设）
  G) 表格前后的段落**没被吞掉**（表格是独立块，不影响前后文）
  H) 助手正文真落库（roundlist.content 含表格原文）

前置：build/release 已构建（scripts\\build.ps1 -Config Release，含前端产物）。
用法：python test/scripts/verify_md_table.py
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
SBX = os.path.join(ROOT, "tmp", "sbx_table")
WS = os.path.join(SBX, ".memoc", "workspace")
REG = os.path.join(WS, "registry.db")
CDP_PORT = 9365

PROVIDER = "mock-e2e"
MODEL = "mock-model"
USER_TEXT = "show weather table"

# mock LLM 回的正文：段落 + 表格 + 段落（表格前后都有话 ⇒ 验「表格不吞前后文」）
LEAD = "下面是未来几天的天气。"
TAIL = "表格结束。"
TABLE_MD = (
    "| 日期 | 天气 | 气温 | 风力 |\n"
    "|:---|:---:|---:|---|\n"
    "| 21日 今天 | 多云转晴 | 20 / 8℃ | 3-4 级 |\n"
    "| 22日 周二 | 多云 | 19 / 11℃ | 3-4 级 |\n"
    "| 24日 周六 | 晴转多云 | 22 / 17℃ | — |"
)
HEAD_CELLS = ["日期", "天气", "气温", "风力"]
ROW_CELLS = [
    ["21日 今天", "多云转晴", "20 / 8℃", "3-4 级"],
    ["22日 周二", "多云", "19 / 11℃", "3-4 级"],
    ["24日 周六", "晴转多云", "22 / 17℃", "—"],
]
ALIGN_KEYS = ["l", "c", "r", ""]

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


def make_handler():
    import http.server

    body_text = LEAD + "\n\n" + TABLE_MD + "\n\n" + TAIL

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
            for ch in body_text:
                chunk = {"id": "c", "object": "chat.completion.chunk",
                         "created": int(time.time()), "model": MODEL,
                         "choices": [{"index": 0, "delta": {"content": ch},
                                      "finish_reason": None}]}
                self.wfile.write(
                    f"data: {json.dumps(chunk, ensure_ascii=False)}\n\n".encode("utf-8"))
            self.wfile.write(b"data: [DONE]\n\n")
            self.wfile.flush()

    return Handler


def seed_models():
    """在沙箱 registry.db 里种 mock 模型（app 起来之前写好 ⇒ 启动时读得到）。

    🔴 is_default=1 只有一个（先全清）⇒ app 的模型下拉默认值 = mock 模型
    （前端 defaultChatModel 取 is_default===1 的第一条，见 providerApi.js）
    ⇒ 真人路径下 app 会把 model_id=mock-model 发给后端 ⇒ 打到 mock LLM。
    """
    con = sqlite3.connect(REG)
    try:
        cur = con.cursor()
        now = int(time.time() * 1000)
        cur.execute("UPDATE models SET is_default=0")
        cur.execute(
            "INSERT INTO providers (name, display_name, icon, api_type, base_url, api_key,"
            " api_format, status, sort_order, extra, created_at, updated_at)"
            " VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
            (PROVIDER, PROVIDER, "", "openai", f"http://127.0.0.1:{PORT}/v1/", "mock-key",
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
            raise RuntimeError("页面表达式异常: %s" % json.dumps(r)[:200])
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

JS_TABLE = """(() => {
  const all = document.querySelectorAll('.md-table');
  const t = all[0];
  if (!t) return {found:false, tables:all.length,
                  msgs:document.querySelectorAll('.conv .msg').length,
                  bodyText:(document.querySelector('.conv')||{}).innerText||''};
  const md = t.closest('.md');
  return {
    found:true,
    tables:all.length,
    head:[...t.querySelectorAll('thead th')].map(th=>({text:th.innerText, cls:th.className})),
    rows:[...t.querySelectorAll('tbody tr')].map(tr=>[...tr.querySelectorAll('td')].map(td=>td.innerText)),
    mdBlocks: md ? [...md.children].map(el=>el.tagName.toLowerCase()+'.'+el.className) : [],
    mdParas: md ? [...md.querySelectorAll(':scope > p')].map(p=>p.innerText) : [],
    tableInMd: md ? md.querySelectorAll('.md-table').length : 0,
  };
})()"""


async def click(cdp, x, y):
    for kind in ("mousePressed", "mouseReleased"):
        await cdp.call("Input.dispatchMouseEvent",
                       {"type": kind, "x": x, "y": y, "button": "left", "clickCount": 1})
    await asyncio.sleep(0.15)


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
        f"http://{host}:{CDP_PORT}/json/list", timeout=5).read())
    page = next(t for t in data
                if t.get("type") == "page" and "devtools" not in (t.get("url") or ""))
    ws = await websockets.connect(page["webSocketDebuggerUrl"], max_size=64 * 1024 * 1024,
                                  ping_interval=None)
    return proc, Cdp(ws), ws


async def wait_ready(cdp, timeout_s=60):
    """等 webview 首屏就绪（输入框已渲染出来）。"""
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        box = await cdp.ev(JS_BOX)
        if box and box.get("w", 0) > 0:
            return box
        await asyncio.sleep(1.0)
    return None


def wait_requests(n, timeout_s=120):
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        if len(STATE["requests"]) >= n:
            return True
        time.sleep(0.5)
    return False


async def wait_table(cdp, timeout_s=90):
    """等表格渲染**稳定**（正文是逐字流式渲染的：表头先到、数据行后到）。

    🔴 只等「出现 .md-table」会抓到半成品：mock 每个字符发一个 SSE chunk，app 逐 delta
    重渲染 ⇒ 表格是**一点点长出来**的；机器忙时（整套回归里尤其明显）采样正好落在
    「表头已渲染、数据行还在路上」⇒ 「数据行 3 行」「表格前后段落没被吞掉」假红。
    ⇒ 判据 = **连续多次采样内容不变**（流写完了）。
    🔴 判据里**不写死期望值**（不拿 ROW_CELLS/LEAD/TAIL 当等待条件）——
    那样会把断言变成恒真；这里只等「不再变化」，真缺陷仍会超时后照常红。
    """
    deadline = time.time() + timeout_s
    last = None
    prev_sig = None
    stable = 0
    first_found = 0.0
    while time.time() < deadline:
        cur = await cdp.ev(JS_TABLE)
        last = cur
        if cur and cur.get("found"):
            if not first_found:
                first_found = time.time()
            sig = json.dumps([cur.get("rows"), cur.get("mdParas"), cur.get("mdBlocks")],
                             ensure_ascii=False)
            # 表头出现后再宽限 3s（流可能还在写），且连续 4 次采样一致 ⇒ 内容已稳定
            if sig == prev_sig:
                stable += 1
                if stable >= 3 and (time.time() - first_found) >= 3.0:
                    return cur
            else:
                stable = 0
            prev_sig = sig
        await asyncio.sleep(1.0)
    return last


def round_contents():
    out = []
    for db in sorted(glob.glob(os.path.join(WS, "*", "*", "project.db"))):
        con = sqlite3.connect(db)
        try:
            out.extend([(r[0] or "") for r in con.execute("SELECT content FROM roundlist").fetchall()])
        except sqlite3.Error:
            pass
        finally:
            con.close()
    return out


async def main():
    import http.server

    print("==== 桌面端 Markdown 表格渲染端到端（沙箱 + mock LLM + 真人路径）====")
    # 🔴 v1.48.6 起「任务完成」看**显式完成信号**（<resultsummary> / 步骤清单全部 done）。
    #    本闸门要的是「这一轮的**渲染结构**」⇒ mock 的正文是「段落/表格/段落」三块，
    #    追加任何完成标记都会多出一段（断言 mdParas == [LEAD, TAIL] 就不是 2 段了）。
    #    ⇒ 本闸门不测完成判定 ⇒ 沙箱把 completion_signal 置 0（走旧口径：零工具调用即完成）。
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT, extra_config=[
        ("agent.round", "completion_signal", "0"),
    ])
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

    box = await wait_ready(cdp)
    if not check("A0. webview 首屏就绪（输入框渲染出来）", bool(box), str(box)):
        await ws.close()
        proc.terminate()
        await asyncio.sleep(1)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        server.shutdown()
        return

    await click(cdp, box["x"], box["y"])
    check("A1. 点击输入框后真的拿到焦点", await cdp.ev(JS_FOCUS) is True)

    await gui_type.type_text(cdp, USER_TEXT)
    value = await cdp.ev(JS_VALUE)
    check("A2. 逐字敲进去的字进了输入框", value == USER_TEXT, repr(value))

    await press_enter(cdp)
    got = wait_requests(1, 120)
    check("B. mock LLM 真收到请求（app 选中的确是沙箱里的 mock 模型）", got,
          "requests=%d" % len(STATE["requests"]))
    if STATE["requests"]:
        used = STATE["requests"][0].get("model") or ""
        check("B2. 请求里的 model 是 mock 模型", MODEL in str(used), str(used)[:80])

    info = await wait_table(cdp)
    check("C. 对话区渲染出了 <table>（不是带竖线的纯文本）", bool(info and info.get("found")),
          json.dumps(info, ensure_ascii=False)[:300] if info else "没拿到 DOM")

    if info and info.get("found"):
        head_texts = [h["text"] for h in info["head"]]
        check("D1. 表头 4 列且文本正确", head_texts == HEAD_CELLS, str(head_texts))
        check("D2. 表头列数 = 4", len(info["head"]) == 4, "n=%d" % len(info["head"]))
        check("E. 数据行 3 行且单元格文本正确", info["rows"] == ROW_CELLS,
              json.dumps(info["rows"], ensure_ascii=False))
        keys = [(h["cls"].replace("md-a-", "") if h["cls"] else "") for h in info["head"]]
        check("F. 列对齐类正确（l/c/r/无）", keys == ALIGN_KEYS, str([h["cls"] for h in info["head"]]))
        check("G1. 表格前后的段落没被吞掉", info["mdParas"] == [LEAD, TAIL], str(info["mdParas"]))
        check("G2. .md 里的块序 = 段落/表格/段落",
              [b for b in info["mdBlocks"] if b.startswith("p.")] == ["p.md-p", "p.md-p"]
              and info["tableInMd"] == 1, str(info["mdBlocks"]))
    else:
        check("D1. 表头 4 列且文本正确", False)
        check("D2. 表头列数 = 4", False)
        check("E. 数据行 3 行且单元格文本正确", False)
        check("F. 列对齐类正确（l/c/r/无）", False)
        check("G1. 表格前后的段落没被吞掉", False)
        check("G2. .md 里的块序 = 段落/表格/段落", False)

    await asyncio.sleep(2)
    contents = "\n".join(round_contents())
    check("H. 助手正文真落库（roundlist.content 含表格原文）",
          "| 日期 | 天气 | 气温 | 风力 |" in contents,
          contents[-260:].replace("\n", " | "))

    await ws.close()
    proc.terminate()
    await asyncio.sleep(2)
    sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
    server.shutdown()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except Exception as e:
        import traceback
        traceback.print_exc()
        FAILS.append("异常：%s" % e)
    print("\n== verify_md_table：PASS %d / FAIL %d ==" % (CHECKS[0] - len(FAILS), len(FAILS)))
    sys.exit(0 if not FAILS else 1)

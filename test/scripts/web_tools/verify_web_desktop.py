#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_web_desktop.py —— 桌面端（memoc.exe）上 web_search 的端到端验证。

链路：沙箱里的真 memoc.exe（CDP 驱动）→ mock LLM 发 web_search 工具调用 →
桌面端**真的出网**打 mock 搜索后端 → 结果回传给 LLM → 落库。

🔴 为什么必须有这条（不能拿 agent_cli 那条顶替）：
`verify_web_e2e.py` 走的是 **agent_cli.exe**，装配点是 `registry_bootstrap` 填 `ctx->web`；
桌面端走 **memoc.exe**，装配点是 `midware/chat/chat_assemble.cpp` 填 `ctx.web`
——**是另一段独立代码**。CLI 能用 ≠ 桌面端能用（白名单、提示词、配置读取点都各自一份）。

断言：
  A) 桌面端发给 LLM 的工具清单含 web_search（白名单 + 基线在桌面端也生效）
  B) 桌面端**真的出网**（mock 搜索后端被打到）
  C) 搜索结果（标题/链接/摘要）回到 LLM 的下一轮请求
  D) 工具调用真落库（project.db 的 toolcalls 表有 web_search 行）+ 输入/输出内容对
  E) 助手收尾正文真落库（roundlist.content）

前置：build/release 已构建（scripts\\buildall.bat）。
用法：python test/scripts/web_tools/verify_web_desktop.py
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

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import sandbox_lib  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.dirname(os.path.abspath(__file__)))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_web")
WS = os.path.join(SBX, ".memoc", "workspace")
REG = os.path.join(WS, "registry.db")
CDP_PORT = 9363

ENGINE = "mock"
SEARCH_TITLE = "桌面端 mock 搜索标题"
SEARCH_URL = "https://mock.example/desktop/1"
SEARCH_SNIPPET = "桌面端 mock 搜索摘要"
FINAL_TEXT = "桌面端联网检索已完成，抓到了候选结果。"
PROVIDER = "mock-e2e"
MODEL = "mock-model"

FAILS = []
CHECKS = [0]
STATE = {"requests": [], "search_hits": 0}


def check(name, ok, detail=""):
    CHECKS[0] += 1
    print(f"{'PASS' if ok else 'FAIL'}  {name}" + (f"  [{detail}]" if detail else ""))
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


def rss_body():
    return ('<?xml version="1.0" encoding="utf-8" ?><rss version="2.0"><channel>'
            f'<title>mock</title><item><title>{SEARCH_TITLE}</title>'
            f'<link>{SEARCH_URL}</link><description>{SEARCH_SNIPPET}</description></item>'
            '</channel></rss>')


def make_handler():
    import http.server

    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):
            pass

        def do_GET(self):
            if self.path.startswith("/search"):
                STATE["search_hits"] += 1
                body = rss_body().encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "application/rss+xml; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()

        def do_POST(self):
            length = int(self.headers.get("Content-Length", 0))
            raw = self.rfile.read(length) if length else b"{}"
            body = raw.decode("utf-8", errors="replace")
            try:
                req = json.loads(body)
            except Exception:
                req = {}
            STATE["requests"].append(req)
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Content-Length", "0")
            self.end_headers()
            if len(STATE["requests"]) == 1:
                text = ("<tool_call><function=web_search>"
                        "<parameter=query>桌面端联网测试</parameter>"
                        f"<parameter=engine>{ENGINE}</parameter>"
                        "</function></tool_call>")
            else:
                text = FINAL_TEXT * 6
            for ch in text:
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


def pick_proj_id():
    if not os.path.exists(REG):
        return None
    con = sqlite3.connect(REG)
    try:
        rows = con.execute("SELECT project_id, display_name FROM projectlist "
                           "ORDER BY project_id").fetchall()
    finally:
        con.close()
    for pid, name in rows:
        if (name or "").lower() != "default":
            return pid
    return rows[0][0] if rows else None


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
    n = [0]

    async def ev(expr):
        n[0] += 1
        await ws.send(json.dumps({"id": n[0], "method": "Runtime.evaluate",
                                  "params": {"expression": expr, "returnByValue": True,
                                             "awaitPromise": True}}))
        while True:
            m = json.loads(await ws.recv())
            if m.get("id") == n[0]:
                return (m.get("result") or {}).get("result", {}).get("value")

    return proc, ws, ev


def call(cmd, content, extra, req, sid):
    esc = content.replace("\\", "\\\\").replace("'", "\\'")
    return f"window.cppBridge('{cmd}','{esc}','{extra}','{req}','{sid}')"


def tool_names_of(req):
    return [((t.get("function") or {}).get("name", "")) for t in req.get("tools") or []]


def tool_result_text(req):
    """把请求里所有 tool 角色的消息拼起来（工具结果回传就在这里）。"""
    parts = []
    for m in req.get("messages") or []:
        if m.get("role") == "tool":
            c = m.get("content")
            if isinstance(c, list):
                c = " ".join(str(x.get("text", "")) for x in c if isinstance(x, dict))
            parts.append(str(c or ""))
    return "\n".join(parts)


def wait_requests(n, timeout_s=120):
    """等 mock LLM 收到第 n 个请求。"""
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        if len(STATE["requests"]) >= n:
            return True
        time.sleep(0.5)
    return False


def all_dbs():
    return sorted(glob.glob(os.path.join(WS, "*", "*", "project.db")))


def toolcall_rows():
    rows = []
    for db in all_dbs():
        con = sqlite3.connect(db)
        try:
            rows.extend(con.execute(
                "SELECT tool_name, input, output, status FROM toolcalls "
                "WHERE tool_name='web_search'").fetchall())
        except sqlite3.Error:
            pass
        finally:
            con.close()
    return rows


def round_contents():
    out = []
    for db in all_dbs():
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

    print("==== 桌面端 web_search 端到端（沙箱 + mock LLM + mock 搜索后端）====")
    extra_cfg = [
        ("agent.tool.web", "enabled", "1"),
        ("agent.tool.web", "default_engine", ENGINE),
        ("agent.tool.web.engine." + ENGINE, "type", "rss"),
        ("agent.tool.web.engine." + ENGINE, "endpoint",
         f"http://127.0.0.1:{PORT}/search?q={{query}}&count={{count}}"),
    ]
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT, extra_config=extra_cfg)
    seed_models()

    server = http.server.ThreadingHTTPServer(("127.0.0.1", PORT), make_handler())
    threading.Thread(target=server.serve_forever, daemon=True).start()
    print(f"  沙箱 = {SBX}")
    print(f"  mock LLM / 搜索后端 = http://127.0.0.1:{PORT}")

    proc, ws, ev = await launch()
    if not ev:
        check("沙箱 app 启动 / CDP 就绪", False)
        server.shutdown()
        return
    print("  CDP 就绪")

    proj_id = pick_proj_id()
    sid = "webdesktop-1"
    await ev(call("create_session", "", "", "901", sid))
    await asyncio.sleep(3)
    extra = json.dumps({"model_id": MODEL, "project_id": proj_id}).replace('"', '\\"')
    await ev(call("chat_start", "搜一下测试资料", extra, "902", sid))

    got2 = wait_requests(2, 150)
    check("桌面端跑完了两轮 LLM 请求（工具调用 → 回传 → 收尾）", got2,
          "requests=%d search_hits=%d" % (len(STATE["requests"]), STATE["search_hits"]))
    await asyncio.sleep(2)

    if STATE["requests"]:
        names = tool_names_of(STATE["requests"][0])
        check("A. 桌面端发给 LLM 的工具清单含 web_search", "web_search" in names,
              "tools=%s" % names)
    else:
        check("A. 桌面端发给 LLM 的工具清单含 web_search", False, "没有任何 LLM 请求")

    check("B. 桌面端真的出网请求了 mock 搜索后端", STATE["search_hits"] >= 1,
          "hits=%d" % STATE["search_hits"])

    if len(STATE["requests"]) >= 2:
        txt = tool_result_text(STATE["requests"][1])
        check("C1. 搜索结果标题回到 LLM", SEARCH_TITLE in txt, txt[-300:].replace("\n", " | "))
        check("C2. 搜索结果链接回到 LLM", SEARCH_URL in txt)
        check("C3. 搜索结果摘要回到 LLM", SEARCH_SNIPPET in txt)
    else:
        check("C1. 搜索结果标题回到 LLM", False, "没有第 2 轮请求")

    rows = toolcall_rows()
    check("D. 工具调用真落库（toolcalls 有 web_search 行）", len(rows) >= 1, "rows=%d" % len(rows))
    if rows:
        check("D2. 落库的输入含引擎名与查询词",
              ENGINE in (rows[0][1] or "") and "桌面端联网测试" in (rows[0][1] or ""),
              (rows[0][1] or "")[:120])
        check("D3. 落库的输出含搜索结果", SEARCH_TITLE in (rows[0][2] or ""),
              (rows[0][2] or "")[:200].replace("\n", " | "))

    contents = "\n".join(round_contents())
    check("E. 助手收尾正文真落库", FINAL_TEXT[:12] in contents,
          contents[-200:].replace("\n", " | "))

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
    print(f"\n== verify_web_desktop：PASS {CHECKS[0] - len(FAILS)} / FAIL {len(FAILS)} ==")
    sys.exit(0 if not FAILS else 1)

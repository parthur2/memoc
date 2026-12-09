#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_web_e2e.py —— 内置网络工具 web_search 的端到端验证（真 agent_cli.exe + mock LLM）。

链路：mock LLM 发出 web_search 的 tool_call → agent_cli 真的调内置工具 →
真的出网（打本地 mock 搜索后端）→ 工具结果回到 LLM 请求里 → mock LLM 校验并收尾。

同时覆盖 mode=fetch：把 URL 当 query 传，抓回网页正文。

断言：
  1) agent_cli 退出码为 0
  2) 模型看到的工具清单里有 web_search
  3) 搜索结果（标题/链接/摘要）回到 LLM 请求里
  4) fetch 抓回的正文回到 LLM 请求里
  5) **重定向到白名单外的地址被 SSRF 防护拦下**（公网 URL 302 到内网是经典绕过）
  6) agent_cli 的 stdout 里有模型收尾正文

前置：build/release/agent_cli.exe 已构建（scripts\\buildall.bat）。
用法：python test/scripts/web_tools/verify_web_e2e.py
"""
import http.server
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.dirname(os.path.abspath(__file__)))))
EXE = os.path.join(ROOT, "build", "release", "agent_cli.exe")
SEARCH_TITLE = "mock 搜索结果标题"
SEARCH_URL = "https://mock.example/result/1"
SEARCH_SNIPPET = "mock 搜索结果摘要"
PAGE_BODY = "这是被抓回来的网页正文"

state = {
    "requests": 0,
    "search_result": "",   # 第 2 次请求带回的搜索结果
    "fetch_result": "",    # 第 3 次请求带回的抓取正文
    "redirect_result": "", # 第 4 次请求带回的重定向拦截结果
    "tool_names": [],
    "system_text": "",
    "search_hits": 0,
    "page_hits": 0,
    "redirect_hits": 0,
}


def sys_out(text):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    print(text)


def rss_payload():
    return (
        '<?xml version="1.0" encoding="utf-8" ?><rss version="2.0"><channel>'
        f'<title>mock</title><item><title>{SEARCH_TITLE}</title>'
        f'<link>{SEARCH_URL}</link><description>{SEARCH_SNIPPET}</description></item>'
        '</channel></rss>')


class MockHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def do_GET(self):
        if self.path.startswith("/search"):
            state["search_hits"] += 1
            body = rss_payload().encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/rss+xml; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if self.path.startswith("/redirect"):
            state["redirect_hits"] += 1
            self.send_response(302)
            self.send_header("Location", f"http://localhost:{self.server.server_address[1]}/page.html")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if self.path.startswith("/page.html"):
            state["page_hits"] += 1
            body = ("<html><head><title>mock 页面</title></head><body>"
                    "<script>bad()</script><nav>导航</nav>"
                    f"<p>{PAGE_BODY}</p></body></html>").encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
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

        state["requests"] += 1
        dump = os.environ.get("MEMOC_WEB_E2E_DUMP")
        if dump:
            os.makedirs(dump, exist_ok=True)
            with open(os.path.join(dump, f"req_{state['requests']}.json"), "w",
                      encoding="utf-8") as f:
                f.write(body)
        if state["requests"] == 1:
            state["tool_names"] = [
                t.get("function", {}).get("name", "")
                for t in req.get("tools", [])
            ]
            for m in req.get("messages", []):
                if m.get("role") == "system":
                    state["system_text"] += str(m.get("content", ""))

        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()

        call = ""
        if state["requests"] == 1:
            call = ("<tool_call><function=web_search>"
                    "<parameter=query>mock 查询</parameter>"
                    "<parameter=engine>mock</parameter>"
                    "</function></tool_call>")
        elif state["requests"] == 2:
            for m in req.get("messages", []):
                state["search_result"] += str(m.get("content", ""))
            call = ("<tool_call><function=web_search>"
                    f"<parameter=query>{BASE_URL}/page.html</parameter>"
                    "<parameter=mode>fetch</parameter>"
                    "</function></tool_call>")
        elif state["requests"] == 3:
            for m in req.get("messages", []):
                state["fetch_result"] += str(m.get("content", ""))
            call = ("<tool_call><function=web_search>"
                    f"<parameter=query>{BASE_URL}/redirect</parameter>"
                    "<parameter=mode>fetch</parameter>"
                    "</function></tool_call>")
        elif state["requests"] == 4:
            for m in req.get("messages", []):
                state["redirect_result"] += str(m.get("content", ""))

        if call:
            for ch in call:
                chunk = {
                    "id": "chatcmpl-mock",
                    "object": "chat.completion.chunk",
                    "created": int(time.time()),
                    "model": "mock",
                    "choices": [{"index": 0, "delta": {"content": ch}, "finish_reason": None}],
                }
                self.wfile.write(f"data: {json.dumps(chunk, ensure_ascii=False)}\n\n".encode("utf-8"))
                self.wfile.flush()
            self.wfile.write(b"data: [DONE]\n\n")
            self.wfile.flush()
            return

        text = ("已完成联网检索并取回页面正文，关键信息已确认。" * 8)
        chunk = {
            "id": "chatcmpl-mock",
            "object": "chat.completion.chunk",
            "created": int(time.time()),
            "model": "mock",
            "choices": [{"index": 0, "delta": {"content": text}, "finish_reason": None}],
        }
        self.wfile.write(f"data: {json.dumps(chunk, ensure_ascii=False)}\n\n".encode("utf-8"))
        self.wfile.write(b"data: [DONE]\n\n")
        self.wfile.flush()


BASE_URL = ""


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def seed_registry(storage_dir, port):
    """把 mock provider / model 与 web 工具配置写进 registry.db。"""
    import sqlite3
    db = os.path.join(storage_dir, "registry.db")
    conn = sqlite3.connect(db)
    cur = conn.cursor()
    cur.execute(
        "INSERT INTO providers (name, display_name, icon, api_type, base_url, api_key,"
        " api_format, status, sort_order, extra, created_at, updated_at)"
        " VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
        ("mock-e2e", "mock-e2e", "", "openai", f"http://127.0.0.1:{port}/v1", "mock-key",
         "chat_completions", 1, 99, "{}", 0, 0),
    )
    pid = cur.lastrowid
    cur.execute(
        "INSERT INTO api_endpoints (provider_id, path, label, api_type, is_default, status, sort_order)"
        " VALUES (?,?,?,?,?,?,?)",
        (pid, "/chat/completions", "Chat Completions", "openai", 1, 1, 0),
    )
    cur.execute(
        "INSERT INTO models (provider_id, model_id, display_name, model_type, is_default, status,"
        " context_window, max_output, pricing, extra, sort_order, created_at, updated_at)"
        " VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)",
        (pid, "mock-model", "mock-model", "text", 1, 1, 131072, 2048, "{}", "{}", 99, 0, 0),
    )
    rows = [
        ("agent.tool.web", "enabled", "1"),
        ("agent.tool.web", "default_engine", "mock"),
        ("agent.tool.web", "fetch_allow_private", "1"),
        ("agent.tool.web", "fetch_allow_hosts", "127.0.0.1"),
        ("agent.tool.web.engine.mock", "type", "rss"),
        ("agent.tool.web.engine.mock", "endpoint",
         f"http://127.0.0.1:{port}/search?q={{query}}&count={{count}}"),
    ]
    for keypath, keyname, val in rows:
        cur.execute(
            "INSERT OR REPLACE INTO agent_config(keypath, \"desc\", keyname, val, createtime, lastupdate)"
            " VALUES (?,?,?,?,0,0)",
            (keypath, "e2e", keyname, val),
        )
    conn.commit()
    conn.close()


def main():
    global BASE_URL
    failures = []

    def check(ok, name, detail=""):
        sys_out(("PASS " if ok else "FAIL ") + name + ((" | " + detail) if detail else ""))
        if not ok:
            failures.append(name)

    if not os.path.exists(EXE):
        sys_out(f"FAIL 交付产物缺失：{EXE} —— 请先跑 scripts\\buildall.bat")
        return 1
    check(True, "交付产物齐全（agent_cli.exe）")

    port = free_port()
    BASE_URL = f"http://127.0.0.1:{port}"
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), MockHandler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()

    base = tempfile.mkdtemp(prefix="memoc_web_e2e_")
    proj = os.path.join(base, "proj")
    storage = os.path.join(base, "storage")
    os.makedirs(proj)
    os.makedirs(storage)

    env = os.environ.copy()
    env["MEMOC_STORAGE_ROOT"] = storage

    def run_cli():
        return subprocess.run(
            [EXE, "--storage", storage, "--content", "查一下 mock 资料并把页面正文带回来"],
            cwd=proj, env=env, capture_output=True, text=True,
            encoding="utf-8", errors="replace", timeout=180,
        )

    first = run_cli()
    registry = os.path.join(storage, "registry.db")
    check(os.path.exists(registry), "registry.db 已生成（隔离存储根）", registry)
    if not os.path.exists(registry):
        server.shutdown()
        return 1

    seed_registry(storage, port)
    second = run_cli()
    server.shutdown()

    check(second.returncode == 0, "agent_cli 退出码 0",
          f"rc={second.returncode} err={second.stderr[:200]}")
    check("web_search" in state["tool_names"] or "web_search" in state["system_text"],
          "模型看到的工具清单含 web_search",
          f"tools={state['tool_names']} system_has={('web_search' in state['system_text'])}")
    check(state["search_hits"] >= 1, "工具真的出网请求了 mock 搜索后端",
          f"hits={state['search_hits']}")
    check(SEARCH_TITLE in state["search_result"], "搜索结果标题回到 LLM",
          state["search_result"][-300:].replace("\n", " | "))
    check(SEARCH_URL in state["search_result"], "搜索结果链接回到 LLM")
    check(SEARCH_SNIPPET in state["search_result"], "搜索结果摘要回到 LLM")
    check(state["page_hits"] >= 1, "fetch 模式真的抓了页面", f"hits={state['page_hits']}")
    check(PAGE_BODY in state["fetch_result"], "fetch 正文回到 LLM",
          state["fetch_result"][-300:].replace("\n", " | "))
    check("bad()" not in state["fetch_result"], "fetch 正文剔除了 script 内容")
    check(state["redirect_hits"] >= 1, "重定向端点真被请求了",
          f"hits={state['redirect_hits']}")
    check("[web_fetch_blocked]" in state["redirect_result"],
          "重定向到白名单外的地址被 SSRF 防护拦下",
          state["redirect_result"][-300:].replace("\n", " | "))
    check(state["page_hits"] == 1, "被拦的重定向目标页没被抓回来",
          f"page_hits={state['page_hits']}（>1 说明重定向被跟到了内网）")
    check("已完成联网检索" in second.stdout, "agent_cli stdout 有模型收尾正文",
          second.stdout[:160].replace("\n", " "))

    shutil.rmtree(base, ignore_errors=True)
    sys_out("")
    sys_out("ALL PASS" if not failures else "HAS FAILURE: " + ", ".join(failures))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_grep_e2e.py —— 内置 grep_search 工具的端到端验证（真 agent_cli.exe + mock LLM）。

链路：mock LLM 发出 grep_search 的 tool_call → agent_cli 真的调内置工具 →
Rust 引擎 DLL 真的扫描 → 工具结果回到 LLM 请求里 → mock LLM 校验结果并收尾。

断言：
  1) agent_cli 退出码为 0
  2) 第二次 LLM 请求里带着**工具真实结果**（含 相对路径:行号: 命中行）
  3) 模型看到的工具清单里有 grep_search（LLM 请求的 tools 数组）
  4) agent_cli 的 stdout 里有模型收尾正文

前置：build/release/agent_cli.exe + build/release/memoc_grep.dll 已构建（scripts\\buildall.bat）。
用法：python test/scripts/grep_tools/verify_grep_e2e.py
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
DLL = os.path.join(ROOT, "build", "release", "memoc_grep.dll")
NEEDLE = "memoc_grep_e2e_needle"

state = {
    "requests": 0,
    "tool_result": "",      # 后续请求里带回的工具结果（任意角色的正文）
    "tool_names": [],       # 第一次请求里模型看到的工具名（原生 tools 数组）
    "system_text": "",      # 第一次请求里的 system prompt（工具清单渲染在正文里）
}


def sys_out(text):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    print(text)


class MockHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(length) if length else b"{}"
        body = raw.decode("utf-8", errors="replace")
        try:
            req = json.loads(body)
        except Exception:
            req = {}

        state["requests"] += 1
        dump = os.environ.get("MEMOC_GREP_E2E_DUMP")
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

        if state["requests"] == 1:
            # XML 工具调用协议（infra/llm/tool_protocol.h：非 minimax 系模型走 XML）：
            #  <tool_call><function=NAME><parameter=KEY>VALUE</parameter></function></tool_call>
            call = (f"<tool_call><function=grep_search>"
                    f"<parameter=pattern>{NEEDLE}</parameter>"
                    f"</function></tool_call>")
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

        for m in req.get("messages", []):
            state["tool_result"] += str(m.get("content", ""))

        text = ("已在项目中找到目标内容并确认命中位置，后续按该行号精读即可。" * 12)
        # 🔴 「任务完成」判定要求正文里有 <resultsummary>（agent.round.completion_signal=1）：
        #    mock 不给这个标记 ⇒ 连续 2 轮「无工具调用且无完成信号」⇒ 判「提前收尾」
        #    ⇒ ##finish##fail ⇒ 退出码 1。mock 要演得像一个守规矩的模型。
        text = "<resultsummary>" + text + "</resultsummary>"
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


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def seed_registry(storage_dir, port):
    """把 mock provider / model 写进 registry.db（is_default=1）。"""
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
    conn.commit()
    conn.close()


def main():
    failures = []

    def check(ok, name, detail=""):
        sys_out(("PASS " if ok else "FAIL ") + name + ((" | " + detail) if detail else ""))
        if not ok:
            failures.append(name)

    if not os.path.exists(EXE):
        sys_out(f"FAIL 交付产物缺失：{EXE} —— 请先跑 scripts\\buildall.bat")
        return 1
    if not os.path.exists(DLL):
        sys_out(f"FAIL 引擎 DLL 缺失：{DLL} —— 请先跑 scripts\\buildall.bat")
        return 1
    check(True, "交付产物齐全（agent_cli.exe + memoc_grep.dll）")

    port = free_port()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), MockHandler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()

    base = tempfile.mkdtemp(prefix="memoc_grep_e2e_")
    proj = os.path.join(base, "proj")
    storage = os.path.join(base, "storage")
    os.makedirs(os.path.join(proj, "src"))
    os.makedirs(storage)
    with open(os.path.join(proj, "src", "app.txt"), "w", encoding="utf-8") as f:
        f.write(f"第一行\n{NEEDLE} 在这里\n第三行\n")

    env = os.environ.copy()
    env["MEMOC_STORAGE_ROOT"] = storage

    def run_cli(timeout=180):
        return subprocess.run(
            [EXE, "--storage", storage, "--content", "在项目里找出目标内容"],
            cwd=proj, env=env, capture_output=True, text=True,
            encoding="utf-8", errors="replace", timeout=timeout,
        )

    # 第一跑：只建表（**不跑任务 ⇒ 不碰 LLM ⇒ 零网络、零超时风险**）。
    # 🔴 为什么必须单独建表：providers/api_endpoints/models 三张表由 C++ 侧 DDL 建，
    #    脚本自己写 DDL 会与代码漂移；而「跑一次任务来建表」时库里还没模型 ⇒
    #    agent 会带着硬编码兜底端点（api.openai.com）真发请求 ⇒ 本机 DNS 常把它解析到
    #    不可达地址 ⇒ TCP 一直 SYN_SENT ⇒ 挂到 180s 超时（现场实测：CPU 0、无连接、
    #    只在退避里睡）。
    #    现在改用纯配置命令开库：--cfg-list 只建表建种子、读完就退（实测 89ms）。
    init = subprocess.run(
        [EXE, "--cfg-list", "llm", "--storage", storage],
        cwd=proj, env=env, capture_output=True, text=True,
        encoding="utf-8", errors="replace", timeout=60,
    )
    registry = os.path.join(storage, "registry.db")
    check(os.path.exists(registry), "registry.db 已生成（隔离存储根）", registry)
    if not os.path.exists(registry):
        server.shutdown()
        return 1
    tabs = set()
    if init.returncode == 0:
        import sqlite3
        conn = sqlite3.connect(registry)
        tabs = {r[0] for r in conn.execute("select name from sqlite_master where type='table'")}
        conn.close()
    check({"providers", "api_endpoints", "models"} <= tabs,
          "registry 三张表已建（可种 mock provider/model）",
          f"init_rc={init.returncode} tables={sorted(tabs)}")
    if not {"providers", "api_endpoints", "models"} <= tabs:
        server.shutdown()
        return 1

    seed_registry(storage, port)
    second = run_cli()
    server.shutdown()

    check(second.returncode == 0, "agent_cli 退出码 0",
          f"rc={second.returncode} err={second.stderr[:200]}")
    check("grep_search" in state["tool_names"] or "grep_search" in state["system_text"],
          "模型看到的工具清单含 grep_search",
          f"tools={state['tool_names']} system_has={('grep_search' in state['system_text'])}")
    check("src/app.txt:2:" in state["tool_result"],
          "工具结果回到 LLM（相对路径:行号: 命中行）",
          state["tool_result"][-300:].replace("\n", " | "))
    check("匹配 1 处" in state["tool_result"],
          "工具结果含统计头", state["tool_result"][-200:].replace("\n", " | "))
    check("已在项目中找到目标内容" in second.stdout,
          "agent_cli stdout 有模型收尾正文", second.stdout[:160].replace("\n", " "))

    shutil.rmtree(base, ignore_errors=True)
    sys_out("")
    sys_out("ALL PASS" if not failures else "HAS FAILURE: " + ", ".join(failures))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())

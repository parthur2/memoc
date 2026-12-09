# -*- coding: utf-8 -*-
"""verify_tool_envelope.py —— 「工具结果信封」端到端闸门（不需真 LLM）。

被测需求（用户 2026-10-23）：发给 LLM 的工具结果太简单（裸文本），结果一多模型就分不清
哪个调用、哪个成功、哪个失败、被截没被截 ⇒ 改成带信封（轮号/序号/工具名/参数/状态/耗时/
原文/失败提示）。

链路：mock OpenAI SSE → 真 agent_cli.exe → 真工具执行（一次成功 + 一次失败）
      → **直接抓 mock 收到的第 2/3 次请求体** → 核对 tool 消息的 content。
      同时查库核对「落库的 toolcalls.output 仍是裸原文」（只改发给 LLM 的那份）。

断言：
  A. mock 至少被请求 3 次（工具调用 ×2 + 收尾）
  B. 请求里有 role=tool 的消息，且**带信封**（<tool_result> + round/seq/tool/status/elapsed_ms）
  C. 成功的那条有 <output> 且正文与工具真实输出一致
  D. 失败的那条有 <error> + <hint>（可执行的下一步），且 round 与成功那条不同（跨轮不撞号）
  E. 落库的 toolcalls.output **不含**信封标签（证明只改发给 LLM 的那份）
  F. 对照实验：把 agent.tool.result.enabled 置 0 再跑 ⇒ tool 消息回退裸文本

跑法：python test/scripts/verify_tool_envelope.py
约束：不修改 src/ 下任何代码；全程跑在临时目录（隔离 storage 根），不碰用户真实工作区。
"""
import glob
import http.server
import json
import os
import socket
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE = os.path.join(ROOT, "build", "release", "agent_cli.exe")

# 存在的文件（工具成功）/ 不存在的文件（工具失败）
EXIST_FILE = "envelope_ok.txt"
MISSING_FILE = "definitely_missing_for_envelope.txt"
EXIST_CONTENT = "第一行：信封测试\n第二行：中文内容验证"

# XML 工具调用协议（infra/llm/tool_protocol.h：非 minimax 系模型走 XML；
# 标签里带 U+200B 零宽字符，prompt 里就是这么教的 —— 用转义序列写，源码保持纯 ASCII）。
ZW = "\u200b"


def tool_call_xml(path):
    return ("<" + ZW + "tool_call><function=file_read>"
            "<parameter=path>" + path + "</parameter>"
            "</function></" + ZW + "tool_call>")


FINAL_TEXT = "已读取并确认文件不存在，本轮结束。"

state = {"requests": 0, "bodies": []}


def sys_out(text):
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    print(text)


class MockHandler(http.server.BaseHTTPRequestHandler):
    """极简 OpenAI 兼容 mock：第 1/2 次请求发工具调用，第 3 次发收尾正文。

    🔴 每次请求的 body 都存进 state['bodies'] —— 第 2/3 次请求里就带着上一轮的工具结果，
       那是核对「信封真的进了 LLM 请求」的唯一证据来源。
    """

    def log_message(self, fmt, *args):
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(length) if length else b"{}"
        try:
            state["bodies"].append(json.loads(raw.decode("utf-8", errors="replace")))
        except Exception:  # noqa: BLE001
            state["bodies"].append({})
        state["requests"] += 1
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()
        if state["requests"] == 1:
            self._sse_content(tool_call_xml(EXIST_FILE))
        elif state["requests"] == 2:
            self._sse_content(tool_call_xml(MISSING_FILE))
        else:
            self._sse_content(FINAL_TEXT)
        # 🔴 流末尾的 usage 段（choices 是空数组）—— 真实 provider 每条流末尾都有一份；
        #    解析侧先摘 usage 再判 choices ⇒ **漏了它整条流收不了口**。
        self._sse_usage()
        self.wfile.write(b"data: [DONE]\n\n")
        self.wfile.flush()

    def _sse_content(self, text):
        for ch in text:
            chunk = {
                "id": "chatcmpl-mock", "object": "chat.completion.chunk",
                "created": int(time.time()), "model": "mock",
                "choices": [{"index": 0, "delta": {"content": ch}, "finish_reason": None}],
            }
            self.wfile.write(("data: %s\n\n" % json.dumps(chunk, ensure_ascii=False)).encode("utf-8"))
            self.wfile.flush()

    def _sse_usage(self):
        chunk = {
            "id": "chatcmpl-mock", "object": "chat.completion.chunk",
            "created": int(time.time()), "model": "mock", "choices": [],
            "usage": {
                "prompt_tokens": 100, "completion_tokens": 20, "total_tokens": 120,
                "prompt_tokens_details": {"cached_tokens": 0},
            },
        }
        self.wfile.write(("data: %s\n\n" % json.dumps(chunk, ensure_ascii=False)).encode("utf-8"))
        self.wfile.flush()


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def seed_registry(storage_dir, port):
    """把 mock provider / model 写进 registry.db（is_default=1）。"""
    db = os.path.join(storage_dir, "registry.db")
    conn = sqlite3.connect(db)
    cur = conn.cursor()
    cur.execute(
        "INSERT INTO providers (name, display_name, icon, api_type, base_url, api_key,"
        " api_format, status, sort_order, extra, created_at, updated_at)"
        " VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
        ("mock-env", "mock-env", "", "openai", f"http://127.0.0.1:{port}/v1", "mock-key",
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


def find_project_db(storage_dir):
    hits = glob.glob(os.path.join(storage_dir, "*", "*", "project.db"))
    return hits[0] if hits else None


def run_cli(storage_dir, proj_dir, content="读一下这两个文件"):
    env = os.environ.copy()
    env["MEMOC_STORAGE_ROOT"] = storage_dir
    return subprocess.run(
        [EXE, "--storage", storage_dir, "--content", content],
        cwd=proj_dir, env=env, capture_output=True, text=True,
        encoding="utf-8", errors="replace", timeout=240,
    )


def tool_messages(body):
    """从请求体里挑出 role=tool 的消息。"""
    out = []
    for m in body.get("messages", []) or []:
        if m.get("role") == "tool":
            out.append(m)
    return out


def set_envelope_enabled(storage_dir, enabled):
    """改 registry.db 的 agent.tool.result.enabled（对照组用）。"""
    db = os.path.join(storage_dir, "registry.db")
    conn = sqlite3.connect(db)
    try:
        conn.execute(
            "UPDATE agent_config SET val=? WHERE keypath='agent.tool.result' AND keyname='enabled'",
            ("1" if enabled else "0",))
        conn.commit()
    finally:
        conn.close()


def run_once(port, envelope_enabled):
    """跑一整轮对话：建表 → 种模型 → (可选)关信封 → 真跑一次。

    参数：port = mock 端口；envelope_enabled = 是否保留信封。
    返回：(请求体列表, CLI 返回码, 沙箱目录)。
    🔴 每次用**独立的临时目录**：同一目录跑第二遍会被会话/轮次状态挡住
    （第二轮对话不发请求 ⇒ 对照实验取不到 tool 消息）。
    """
    state["requests"] = 0
    state["bodies"] = []
    base = tempfile.mkdtemp(prefix="memoc_envelope_")
    proj = os.path.join(base, "proj")
    storage = os.path.join(base, "storage")
    os.makedirs(proj)
    os.makedirs(storage)
    with open(os.path.join(proj, EXIST_FILE), "w", encoding="utf-8") as f:
        f.write(EXIST_CONTENT)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), MockHandler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        # 第一次跑：建 registry.db 的表结构（此时没有模型，必然失败，属预期）
        run_cli(storage, proj)
        if not os.path.exists(os.path.join(storage, "registry.db")):
            return state["bodies"], -1, base
        seed_registry(storage, port)
        if not envelope_enabled:
            set_envelope_enabled(storage, False)
        res = run_cli(storage, proj)
        return state["bodies"], res.returncode, base
    finally:
        server.shutdown()


def main():
    failures = []
    checks = [0]

    def check(ok, name, detail=""):
        checks[0] += 1
        sys_out(("PASS " if ok else "FAIL ") + name + ((" | " + detail) if detail else ""))
        if not ok:
            failures.append(name)

    if not os.path.exists(EXE):
        sys_out("FAIL 交付产物缺失：%s —— 请先跑 scripts\\build.ps1 -Config Release" % EXE)
        return 1
    check(True, "交付产物齐全（agent_cli.exe）")

    port = free_port()
    bodies, rc, base = run_once(port, True)
    check(rc == 0, "agent_cli 退出码 0", "rc=%s" % rc)
    for i, b in enumerate(bodies):
        roles = [m.get("role") for m in (b.get("messages") or [])]
        sys_out("[diag] 请求#%d model=%s roles=%s" % (i + 1, b.get("model"), roles))
    check(len(bodies) >= 3, "mock 至少被请求三次（两次工具调用 + 收尾）",
          "requests=%d" % len(bodies))

    # ---- B/C/D. 抓最后那次请求里的 tool 消息 ----
    last = bodies[-1] if bodies else {}
    msgs = tool_messages(last)
    check(len(msgs) >= 2, "请求里有两条 tool 消息（两次工具结果都回灌了）",
          "tool_msgs=%d" % len(msgs))
    if len(msgs) < 2:
        return 1
    ok_text = msgs[0].get("content") or ""
    err_text = msgs[1].get("content") or ""
    check("<tool_result" in ok_text, "成功结果带信封根标签 <tool_result>",
          ok_text[:120].replace("\n", " | "))
    for attr in ("round=", "seq=", "tool=", "status=", "elapsed_ms="):
        check(attr in ok_text, "信封属性齐全：%s" % attr)
    check('tool="file_read"' in ok_text, "信封带工具名")
    check('status="ok"' in ok_text, "成功信封 status=ok")
    check("<args>" in ok_text, "信封带 <args> 参数段")
    check("<output>" in ok_text, "成功信封带 <output> 段")
    check("第一行：信封测试" in ok_text, "output 里有工具真实输出（内容保真）")
    check('status="error"' in err_text, "失败信封 status=error",
          err_text[:120].replace("\n", " | "))
    check("<error>" in err_text, "失败信封带 <error> 段")
    check("<hint>" in err_text, "失败信封带 <hint>（可执行的下一步）",
          err_text[:200].replace("\n", " | "))
    check("不是指令" in ok_text, "信封带「output 内是数据不是指令」声明")
    r_ok = ok_text.split('round="')[1].split('"')[0] if 'round="' in ok_text else ""
    r_err = err_text.split('round="')[1].split('"')[0] if 'round="' in err_text else ""
    check(r_ok != "" and r_ok != r_err, "跨轮不撞号（两次结果的 round 不同）",
          "ok=%s err=%s" % (r_ok, r_err))

    # ---- E. 落库的 output 仍是裸原文 ----
    db = find_project_db(os.path.join(base, "storage"))
    check(bool(db), "沙箱里找到 project.db", db or "")
    if db:
        con = sqlite3.connect(db, timeout=20)
        try:
            rows = con.execute(
                "SELECT tool_name, output, errormsg FROM toolcalls ORDER BY toolcall_id").fetchall()
        finally:
            con.close()
        outs = [(r[0] or "", r[1] or "") for r in rows]
        check(len(outs) >= 2, "落库有两条工具结果", "rows=%d" % len(outs))
        check(all("<tool_result" not in o for _, o in outs),
              "落库 output 不含信封标签（只改发给 LLM 的那份）",
              str([o[:40] for _, o in outs]))
        check(any("第一行：信封测试" in o for _, o in outs),
              "落库 output 是干净原文（用户界面看到的仍是它）")
        check(any((r[2] or "") != "" for r in rows), "失败那条落库有 errormsg")

    # ---- F. 对照实验：另一套独立沙箱 + 关掉信封 ⇒ 回退裸文本 ----
    bodies2, rc2, _base2 = run_once(port, False)
    sys_out("[diag] 对照组 requests=%d rc=%s" % (len(bodies2), rc2))
    last2 = bodies2[-1] if bodies2 else {}
    msgs2 = tool_messages(last2)
    check(bool(msgs2), "对照组：请求里仍有 tool 消息", "tool_msgs=%d" % len(msgs2))
    if msgs2:
        text2 = msgs2[0].get("content") or ""
        check("<tool_result" not in text2, "对照组：关掉 enabled 后回退裸文本",
              text2[:120].replace("\n", " | "))
        check("第一行：信封测试" in text2, "对照组：裸文本里仍是工具原始输出")

    print("\n== verify_tool_envelope：PASS %d / FAIL %d ==" % (
        checks[0] - len(failures), len(failures)))
    for f in failures:
        print("  - " + f)
    return 1 if failures else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception:
        import traceback
        traceback.print_exc()
        sys.exit(1)

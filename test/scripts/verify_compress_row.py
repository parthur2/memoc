#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_compress_row.py —— 「压缩标签行（roundlist.rtype=1）」的端到端验证。

被测需求（用户 2026-10-25）：
  「压缩确实生效了。但看不到发送给 llm 的内容和接收到的 llm 内容。」
  ⇒ roundlist 增加 rtype（0 普通轮 / 1 压缩标签行），压缩行要**独立成行**保存
     systemmsg / usermsg / think / content / usage_tokens / round_no / usage，
     并且压缩内容同时写文件 logs\\<projectid>_<roundid>_compress.log。

链路（真 agent_cli.exe + mock LLM + 真 project.db）：
  mock 回两次工具调用（造出「可压的旧工具结果」）→ 第 3 轮触发上下文压缩
  → 内部机制**真的调了一次 LLM**（mock 按 compress.yaml 的 prompt 特征识别出这次调用）
  → 压缩结果落成 roundlist 的一行（rtype=1）→ 同时写 logs\\<pid>_<rid>_compress.log。

断言：
  A) roundlist 有 rtype 列（老库补列生效）
  B) 库里出现 rtype=1 的压缩行，且 systemmsg/usermsg/content/usage/usage_tokens 齐全
  C) 压缩行与某个普通轮**同轮号**（业务键扩成 (convId,subid,round_no,rtype)）
  D) 普通轮那行**没被**压缩行污染（正文仍是助手正文，不是摘要）
  E) 压缩行的 usage JSON 带 compress 统计段（ctx/material/summary 字节 + 两个百分比）
  F) logs\\<pid>_<roundid>_compress.log 存在，且含「发送:system / 发送:user / 接收:content」
  G) mock 侧自证：确实多出一次**压缩专用**的 LLM 调用（请求里带 compress.yaml 的 prompt 特征）

前置：build/release/agent_cli.exe + build/release/memoc_grep.dll 已构建（scripts\\build.ps1 -Config Release）。
用法：python test/scripts/verify_compress_row.py
"""
import http.server
import json
import os
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE = os.path.join(ROOT, "build", "release", "agent_cli.exe")
DLL = os.path.join(ROOT, "build", "release", "memoc_grep.dll")

# compress.yaml 的 prompt 模板特征（用户当前需求 / 待压缩的历史上下文）⇒ 用来识别「压缩那次内部调用」。
COMPRESS_MARK = "用户当前需求"
SUMMARY = "【上下文摘要】目录清单已拿到，关键文件 3 个，结论：压缩生效。"

# mock 报的 usage：prompt_tokens 故意报很大 ⇒ 预计上下文占用 > 模型上限的一半
# （阈值 = context_window × threshold_ratio = 131072 × 0.5 = 65536）⇒ 压缩必然触发。
MOCK_USAGE = {"prompt_tokens": 100000, "completion_tokens": 64, "total_tokens": 100064}

state = {
    "main_requests": 0,        # 非压缩请求的次数（主会话轮次）
    "compress_requests": 0,    # 压缩那次内部调用
    "compress_seen": [],       # 压缩请求的 system / user 原文
    "requests": 0,
}


def out(text):
    print(text)


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def sse(chunk):
    return ("data: " + json.dumps(chunk, ensure_ascii=False) + "\n\n").encode("utf-8")


def text_chunk(text):
    return {"id": "c", "object": "chat.completion.chunk", "created": int(time.time()),
            "model": "mock",
            "choices": [{"index": 0, "delta": {"content": text}, "finish_reason": None}]}


def usage_chunk():
    return {"id": "c", "object": "chat.completion.chunk", "created": int(time.time()),
            "model": "mock", "choices": [], "usage": MOCK_USAGE}


def is_compress_request(req):
    """这次请求是不是「压缩那次内部 LLM 调用」？

    认法：按 compress.yaml 的 **system 模板**特征（"过滤用户需求无效信息"）——
    它在块标量里没有 '#' 开头行 ⇒ 一定会被完整送到 LLM ⇒ 认它最稳。
    （user 模板里的 "## 用户当前需求" 小标题依赖 yaml 解析器保留块标量字面量，
      作为**次级**特征一起认，兼容两种情况。）
    """
    for m in req.get("messages", []):
        c = str(m.get("content", ""))
        if "过滤用户需求无效信息" in c or COMPRESS_MARK in c:
            return True
    return False


class MockHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(length) if length else b"{}"
        try:
            req = json.loads(raw.decode("utf-8", errors="replace"))
        except Exception:
            req = {}
        state["requests"] += 1

        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()

        if is_compress_request(req):
            # ---- 压缩那次内部调用 ⇒ 回摘要 ----
            state["compress_requests"] += 1
            for m in req.get("messages", []):
                role = m.get("role")
                if role in ("system", "user"):
                    state["compress_seen"].append((role, str(m.get("content", ""))))
            self.wfile.write(sse(text_chunk(SUMMARY)))
            self.wfile.write(sse(usage_chunk()))
            self.wfile.write(b"data: [DONE]\n\n")
            self.wfile.flush()
            return

        # ---- 主会话轮次 ----
        state["main_requests"] += 1
        n = state["main_requests"]
        if n <= 2:
            # 前两轮：各发一次工具调用（XML 协议；非 minimax 系模型走 XML）
            call = ("<tool_call><function=grep_search>"
                    "<parameter=pattern>memoc_compress_e2e_needle</parameter>"
                    "</function></tool_call>")
        else:
            call = "上下文已压缩，结论如上，本轮收尾。"
        for ch in call:
            self.wfile.write(sse(text_chunk(ch)))
        self.wfile.write(sse(usage_chunk()))
        self.wfile.write(b"data: [DONE]\n\n")
        self.wfile.flush()


def seed_registry(storage_dir, port):
    """把 mock provider / model 写进 registry.db（context_window 决定压缩阈值）。"""
    db = os.path.join(storage_dir, "registry.db")
    conn = sqlite3.connect(db)
    try:
        cur = conn.cursor()
        cur.execute(
            "INSERT INTO providers (name, display_name, icon, api_type, base_url, api_key,"
            " api_format, status, sort_order, extra, created_at, updated_at)"
            " VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
            ("mock-compress", "mock-compress", "", "openai", f"http://127.0.0.1:{port}/v1",
             "mock-key", "chat_completions", 1, 99, "{}", 0, 0))
        pid = cur.lastrowid
        cur.execute(
            "INSERT INTO api_endpoints (provider_id, path, label, api_type, is_default, status, sort_order)"
            " VALUES (?,?,?,?,?,?,?)",
            (pid, "/chat/completions", "Chat Completions", "openai", 1, 1, 0))
        cur.execute(
            "INSERT INTO models (provider_id, model_id, display_name, model_type, is_default, status,"
            " context_window, max_output, pricing, extra, sort_order, created_at, updated_at)"
            " VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)",
            (pid, "mock-model", "mock-model", "text", 1, 1, 131072, 2048, "{}", "{}", 99, 0, 0))
        conn.commit()
    finally:
        conn.close()


def find_project_dbs(storage):
    """存储根下的项目库：<root>/<wsId>/<pid>/project.db（跳过 .trash）。"""
    found = []
    for dirpath, dirnames, filenames in os.walk(storage):
        dirnames[:] = [d for d in dirnames if d != ".trash"]
        if "project.db" in filenames:
            found.append(os.path.join(dirpath, "project.db"))
    return found


def q1(con, sql, args=()):
    cur = con.execute(sql, args)
    row = cur.fetchone()
    return row[0] if row else None


def main():
    failures = []

    def check(ok, name, detail=""):
        out(("PASS " if ok else "FAIL ") + name + ((" | " + detail) if detail else ""))
        if not ok:
            failures.append(name)

    if not os.path.exists(EXE):
        out(f"FAIL 交付产物缺失：{EXE} —— 请先跑 scripts\\build.ps1 -Config Release")
        return 1
    if not os.path.exists(DLL):
        out(f"FAIL 引擎 DLL 缺失：{DLL} —— 请先跑 scripts\\build.ps1 -Config Release")
        return 1

    port = free_port()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), MockHandler)
    threading.Thread(target=server.serve_forever, daemon=True).start()

    base = tempfile.mkdtemp(prefix="memoc_compress_e2e_")
    proj = os.path.join(base, "proj")
    storage = os.path.join(base, "storage")
    logs = os.path.join(base, "logs")
    os.makedirs(os.path.join(proj, "src"))
    os.makedirs(storage)
    os.makedirs(logs)
    # 造一份「命中很多行」的文件 ⇒ 工具返回很大 ⇒ 被压素材有体积（比例才有意义）
    with open(os.path.join(proj, "src", "big.txt"), "w", encoding="utf-8") as f:
        for i in range(400):
            f.write(f"第{i}行 memoc_compress_e2e_needle 命中内容\n")

    env = os.environ.copy()
    env["MEMOC_STORAGE_ROOT"] = storage
    env["MEMOC_LOGS_ROOT"] = logs

    def run_cli():
        return subprocess.run(
            [EXE, "--storage", storage, "--content", "在项目里找出目标内容并汇总"],
            cwd=proj, env=env, capture_output=True, text=True,
            encoding="utf-8", errors="replace", timeout=300)

    # 第一次跑：建 registry.db 的表结构（此时还没有模型，必然失败，属预期）
    run_cli()
    registry = os.path.join(storage, "registry.db")
    if not os.path.exists(registry):
        server.shutdown()
        out(f"FAIL registry.db 未生成：{registry}")
        return 1

    seed_registry(storage, port)
    second = run_cli()
    server.shutdown()

    check(second.returncode == 0, "agent_cli 退出码 0",
          f"rc={second.returncode} err={second.stderr[-300:]}")

    # G) mock 侧自证：压缩那次内部调用真的发生了（请求里带 compress.yaml 的 prompt 特征）
    check(state["compress_requests"] >= 1, "压缩机制真的调了一次内部 LLM",
          f"compress_requests={state['compress_requests']} main={state['main_requests']}")
    sys_txt = " ".join(c for role, c in state["compress_seen"] if role == "system")
    user_txt = " ".join(c for role, c in state["compress_seen"] if role == "user")
    check("过滤用户需求无效信息" in sys_txt, "压缩请求的 system 是 compress.yaml 那段", sys_txt[:120])
    check("待压缩的历史上下文" in user_txt, "压缩请求的 user 带被压素材（按轮分块）", user_txt[:120])

    dbs = find_project_dbs(storage)
    check(len(dbs) >= 1, "找到 project.db", ",".join(dbs))
    if not dbs:
        shutil.rmtree(base, ignore_errors=True)
        return 1

    con = sqlite3.connect(dbs[0])
    con.row_factory = sqlite3.Row
    try:
        # A) rtype 列存在（老库补列 / 新库 DDL 都要有）
        cols = [r["name"] for r in con.execute("PRAGMA table_info(roundlist)")]
        check("rtype" in cols, "roundlist 有 rtype 列", ",".join(cols))

        comp = list(con.execute(
            "SELECT * FROM roundlist WHERE rtype=1 ORDER BY round_id"))
        check(len(comp) >= 1, "库里出现压缩标签行(rtype=1)",
              f"count={len(comp)} rounds={q1(con, 'SELECT COUNT(*) FROM roundlist')}")
        if not comp:
            shutil.rmtree(base, ignore_errors=True)
            return 1
        row = comp[0]

        # B) 字段齐全且是「发给 LLM 的 / 收到的 LLM 的」原文
        check("过滤用户需求无效信息" in (row["systemmsg"] or ""),
              "压缩行 systemmsg = 内部调用的 system 原文", (row["systemmsg"] or "")[:100])
        check("待压缩的历史上下文" in (row["usermsg"] or ""),
              "压缩行 usermsg = 内部调用的 user 原文（含按轮分块的素材）", (row["usermsg"] or "")[:100])
        check((row["content"] or "") == SUMMARY,
              "压缩行 content = 内部 LLM 返回的摘要原文", (row["content"] or "")[:100])
        check((row["usage_tokens"] or 0) > 0, "压缩行 usage_tokens > 0",
              str(row["usage_tokens"]))

        # C) 与某个普通轮同轮号
        same = q1(con, "SELECT COUNT(*) FROM roundlist WHERE conv_id=? AND subid=? AND round_no=? AND rtype=0",
                  (row["convId"], row["subid"], row["round_no"]))
        check(same == 1, "压缩行与所属普通轮同轮号（同 (convId,subid,round_no)）",
              f"round_no={row['round_no']} 同号普通轮数={same}")

        # D) 普通轮那行没被污染
        normal = con.execute(
            "SELECT content, think FROM roundlist WHERE conv_id=? AND subid=? AND round_no=? AND rtype=0",
            (row["convId"], row["subid"], row["round_no"])).fetchone()
        check(normal is not None and SUMMARY not in (normal["content"] or ""),
              "普通轮正文没被摘要污染", (normal["content"] or "")[:100] if normal else "缺行")

        # E) usage JSON 带 compress 统计段
        usage_raw = row["usage"] or ""
        try:
            usage = json.loads(usage_raw)
        except Exception:
            usage = {}
        cp = usage.get("compress") or {}
        check(isinstance(cp, dict) and cp.get("ctx_bytes", 0) > 0,
              "压缩行 usage 带 compress 统计段", usage_raw[:160])
        check(isinstance(cp, dict) and "material_pct" in cp and "summary_pct" in cp,
              "compress 段带两个百分比", json.dumps(cp, ensure_ascii=False)[:160])
        check(isinstance(cp, dict) and cp.get("material_bytes", 0) > 0,
              "被压素材字节数 > 0", json.dumps(cp, ensure_ascii=False)[:160])
    finally:
        con.close()

    # F) 压缩日志文件：logs\<projectid>_<roundid>_compress.log
    log_files = [f for f in os.listdir(logs) if f.endswith("_compress.log")]
    check(len(log_files) >= 1, "logs 下有 <projectid>_<roundid>_compress.log",
          ",".join(log_files))
    if log_files:
        content = open(os.path.join(logs, log_files[0]), encoding="utf-8", errors="replace").read()
        check("发送:system" in content, "压缩日志含「发送:system」段", content[:120].replace("\n", " "))
        check("发送:user" in content, "压缩日志含「发送:user」段", "")
        check("接收:content" in content, "压缩日志含「接收:content」段", "")
        check(SUMMARY in content, "压缩日志含内部 LLM 返回的摘要原文", "")

    shutil.rmtree(base, ignore_errors=True)
    out("")
    out("ALL PASS" if not failures else "HAS FAILURE: " + ", ".join(failures))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())

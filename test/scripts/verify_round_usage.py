# -*- coding: utf-8 -*-
"""verify_round_usage.py —— roundlist.usage（token 用量明细）+ 工具失败原因落库的端到端闸门。

被测需求（用户 2026-10-22 一批）：
  ② 内置工具失败信息要显示出来（并传给 LLM）—— 失败原因早就落 toolcalls.errormsg，
     但**失败日志没进 oplogs** ⇒ 「警告/错误」页签从库里取不到任何东西。
  ⑦ roundlist 增 usage 列（JSON）：模型上下文限制 / 本轮实际占用 / 工具占用 / 缓存信息。

链路：mock LLM（带 usage 段）→ 真 agent_cli.exe → 真工具调用（故意失败）→ 落库 → 直接查库核对。

断言：
  A. roundlist 有 usage 列，且**老库补列**生效（手动 DROP COLUMN 后再跑一次要补回来）
  B. usage JSON 是合法 JSON，字段齐全，实际值 == mock 报的值
  C. limits == 模型库里的 context_window / max_output（推导输入上下文上限）
  D. tool_tokens > 0（工具确实占用了 token）
  E. 失败的工具：toolcalls.status='error' + errormsg 非空；oplogs 里有 error 级行
  F. oplogs 索引 idx_oplog_conv_type 存在（告警页按级别取 + 按时刻排序）

跑法：py -3 test/scripts/verify_round_usage.py
约束：不修改 src/ 下任何代码；全程跑在临时目录（隔离 storage 根），不碰用户真实工作区。
"""
import glob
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

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE = os.path.join(ROOT, "build", "release", "agent_cli.exe")

# mock 报的 usage（用来核对落库的 actual.*）
MOCK_PROMPT_TOKENS = 1234
MOCK_COMPLETION_TOKENS = 56
MOCK_TOTAL_TOKENS = MOCK_PROMPT_TOKENS + MOCK_COMPLETION_TOKENS
MOCK_CACHED_TOKENS = 128
# 模型库里的上下文限制（seed 时写进去）
# 🔴 用真实模型量级（128k）：8192 比 agent 自己的 system 提示 + 工具定义（约 8.2k token）还小
#    ⇒ 上下文压缩机制会（正确地）触发 ⇒ 多轮工具流里多出一次内部 LLM 调用 ⇒ mock 应答序列错位。
MOCK_CONTEXT_WINDOW = 131072
MOCK_MAX_OUTPUT = 2048

# 故意读一个不存在的文件 ⇒ 工具失败（file_read 失败原因 = "open failed: <abs>"）
MISSING_FILE = "definitely_missing_for_round_usage.txt"

# XML 工具调用协议（infra/llm/tool_protocol.h：非 minimax 系模型走 XML；
# 标签里带 U+200B 零宽字符，prompt 里就是这么教的）。
TOOL_CALL_XML = (
    "<\u200btool_call><function=file_read>"
    f"<parameter=path>{MISSING_FILE}</parameter>"
    "</function></\u200btool_call>"
)

FINAL_TEXT = "文件不存在，无法继续读取；本轮到此结束。"

state = {"requests": 0}


def sys_out(text):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    print(text)


class MockHandler(http.server.BaseHTTPRequestHandler):
    """极简 OpenAI 兼容 mock：第 1 次请求发工具调用，第 2 次发收尾正文 + usage 段。"""

    def log_message(self, fmt, *args):
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(length) if length else b"{}"
        try:
            json.loads(raw.decode("utf-8", errors="replace"))
        except Exception:  # noqa: BLE001
            pass
        state["requests"] += 1
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()
        if state["requests"] == 1:
            self._sse_content(TOOL_CALL_XML)
        else:
            self._sse_content(FINAL_TEXT)
        # usage 段**每次请求都带**（真实 provider 就是这样：每条流末尾都有一份 usage）。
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
        """流末尾的 usage 段（choices 是空数组）—— 解析侧必须先摘 usage 再判 choices。"""
        chunk = {
            "id": "chatcmpl-mock", "object": "chat.completion.chunk",
            "created": int(time.time()), "model": "mock", "choices": [],
            "usage": {
                "prompt_tokens": MOCK_PROMPT_TOKENS,
                "completion_tokens": MOCK_COMPLETION_TOKENS,
                "total_tokens": MOCK_TOTAL_TOKENS,
                "prompt_tokens_details": {"cached_tokens": MOCK_CACHED_TOKENS},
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
    """把 mock provider / model 写进 registry.db（is_default=1，带上下文限制）。"""
    import sqlite3
    db = os.path.join(storage_dir, "registry.db")
    conn = sqlite3.connect(db)
    cur = conn.cursor()
    cur.execute(
        "INSERT INTO providers (name, display_name, icon, api_type, base_url, api_key,"
        " api_format, status, sort_order, extra, created_at, updated_at)"
        " VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
        ("mock-usage", "mock-usage", "", "openai", f"http://127.0.0.1:{port}/v1", "mock-key",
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
        (pid, "mock-model", "mock-model", "text", 1, 1, MOCK_CONTEXT_WINDOW, MOCK_MAX_OUTPUT,
         "{}", "{}", 99, 0, 0),
    )
    conn.commit()
    conn.close()


def find_project_db(storage_dir):
    """storage 布局 = <storage>/<工作区 id>/<项目 id>/project.db（见 storage/product/register/paths）。"""
    hits = glob.glob(os.path.join(storage_dir, "*", "*", "project.db"))
    return hits[0] if hits else None


def cols(db_path, table):
    con = sqlite3.connect(db_path, timeout=20)
    try:
        return [r[1] for r in con.execute("PRAGMA table_info(%s)" % table).fetchall()]
    finally:
        con.close()


def index_names(db_path):
    con = sqlite3.connect(db_path, timeout=20)
    try:
        return [r[0] for r in con.execute(
            "SELECT name FROM sqlite_master WHERE type='index'").fetchall()]
    finally:
        con.close()


def run_cli(storage_dir, proj_dir, content="读一下不存在的文件"):
    env = os.environ.copy()
    env["MEMOC_STORAGE_ROOT"] = storage_dir
    return subprocess.run(
        [EXE, "--storage", storage_dir, "--content", content],
        cwd=proj_dir, env=env, capture_output=True, text=True,
        encoding="utf-8", errors="replace", timeout=240,
    )


def main():
    failures = []

    def check(ok, name, detail=""):
        sys_out(("PASS " if ok else "FAIL ") + name + ((" | " + detail) if detail else ""))
        if not ok:
            failures.append(name)

    if not os.path.exists(EXE):
        sys_out("FAIL 交付产物缺失：%s —— 请先跑 scripts\\build.ps1 -Config Release" % EXE)
        return 1
    check(True, "交付产物齐全（agent_cli.exe）")

    port = free_port()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), MockHandler)
    threading.Thread(target=server.serve_forever, daemon=True).start()

    base = tempfile.mkdtemp(prefix="memoc_round_usage_")
    proj = os.path.join(base, "proj")
    storage = os.path.join(base, "storage")
    os.makedirs(proj)
    os.makedirs(storage)
    try:
        # 第一次跑：建 registry.db 的表结构（此时没有模型，必然失败，属预期）
        run_cli(storage, proj)
        if not os.path.exists(os.path.join(storage, "registry.db")):
            server.shutdown()
            check(False, "registry.db 已生成", storage)
            return 1
        seed_registry(storage, port)
        # 第一次跑（无模型）会留下一条**空的**轮次行 ⇒ 记下 id 水位，后面只断言第二次跑的行。
        db0 = find_project_db(storage)
        base_row_id = 0
        if db0:
            con = sqlite3.connect(db0, timeout=20)
            try:
                row = con.execute("SELECT IFNULL(MAX(round_id),0) FROM roundlist").fetchone()
                base_row_id = int(row[0] or 0)
            finally:
                con.close()

        # 第二次跑：真跑一轮（mock LLM → 工具失败 → 收尾）
        state["requests"] = 0
        res = run_cli(storage, proj)
        server.shutdown()
        check(res.returncode == 0, "agent_cli 退出码 0",
              "rc=%s err=%s" % (res.returncode, (res.stderr or "")[:200]))
        check(state["requests"] >= 2, "mock 至少被请求两次（工具调用 + 收尾）",
              "requests=%d" % state["requests"])

        db = find_project_db(storage)
        check(bool(db), "沙箱里找到 project.db", db or storage)
        if not db:
            return 1

        # ---- A. 列与索引 ----
        round_cols = cols(db, "roundlist")
        check("usage" in round_cols, "roundlist 有 usage 列", ",".join(round_cols))
        tool_cols = cols(db, "toolcalls")
        check("errormsg" in tool_cols, "toolcalls 有 errormsg 列", ",".join(tool_cols))
        idxs = index_names(db)
        check("idx_oplog_conv_type" in idxs, "oplogs 有 idx_oplog_conv_type 索引（告警页按级别取）",
              ",".join(idxs))

        # ---- B/C/D. usage JSON（只认第二次跑产生的行）----
        con = sqlite3.connect(db, timeout=20)
        try:
            rows = con.execute(
                "SELECT round_id, round_no, usage FROM roundlist WHERE round_id > ? ORDER BY round_id",
                (base_row_id,)).fetchall()
            tool_rounds = [r[0] for r in con.execute(
                "SELECT DISTINCT roundid FROM toolcalls WHERE msg_id > 0").fetchall()]
        finally:
            con.close()
        check(bool(rows), "第二次跑的 roundlist 有轮次行", "rows=%d" % len(rows))
        usages = [(r[1], r[2]) for r in rows if r[2]]
        check(bool(usages), "roundlist 至少有一行写了 usage", "rows=%d" % len(rows))
        if not usages:
            return 1
        parsed = []
        for round_no, raw in usages:
            try:
                parsed.append((round_no, json.loads(raw)))
            except Exception as ex:  # noqa: BLE001
                check(False, "usage 列是合法 JSON", "%s: %r" % (ex, raw[:200]))
        if not parsed:
            return 1
        check(True, "usage 列是合法 JSON", json.dumps(parsed[0][1], ensure_ascii=False)[:200])

        # 逐轮校验：每一轮都应带上 provider 报的 usage
        for round_no, u in parsed:
            check(u.get("source") == "provider",
                  "round %s 的 usage.source == provider（服务端报了 usage）" % round_no,
                  str(u.get("source")))
            check(u.get("prompt_tokens") == MOCK_PROMPT_TOKENS,
                  "round %s 的 usage.prompt_tokens == mock 报的 %d" % (round_no, MOCK_PROMPT_TOKENS),
                  str(u.get("prompt_tokens")))
            check(u.get("completion_tokens") == MOCK_COMPLETION_TOKENS,
                  "round %s 的 usage.completion_tokens == mock 报的 %d" % (round_no, MOCK_COMPLETION_TOKENS),
                  str(u.get("completion_tokens")))
            check(u.get("cached_tokens") == MOCK_CACHED_TOKENS,
                  "round %s 的 usage.cached_tokens == mock 报的 %d（缓存信息）" % (round_no, MOCK_CACHED_TOKENS),
                  str(u.get("cached_tokens")))
            actual = u.get("actual") or {}
            check(actual.get("context") == MOCK_PROMPT_TOKENS + MOCK_COMPLETION_TOKENS,
                  "round %s 的 actual.context == 输入+输出（上下文总占用）" % round_no,
                  json.dumps(actual, ensure_ascii=False))
            check(actual.get("input") == MOCK_PROMPT_TOKENS,
                  "round %s 的 actual.input == 本轮输入" % round_no,
                  json.dumps(actual, ensure_ascii=False))
            check(actual.get("output") == MOCK_COMPLETION_TOKENS,
                  "round %s 的 actual.output == 本轮输出" % round_no,
                  json.dumps(actual, ensure_ascii=False))
            limits = u.get("limits") or {}
            check(limits.get("context") == MOCK_CONTEXT_WINDOW,
                  "round %s 的 limits.context == 模型库 context_window(%d)" % (round_no, MOCK_CONTEXT_WINDOW),
                  json.dumps(limits, ensure_ascii=False))
            check(limits.get("output") == MOCK_MAX_OUTPUT,
                  "round %s 的 limits.output == 模型库 max_output(%d)" % (round_no, MOCK_MAX_OUTPUT),
                  json.dumps(limits, ensure_ascii=False))
            check(limits.get("input") == MOCK_CONTEXT_WINDOW - MOCK_MAX_OUTPUT,
                  "round %s 的 limits.input == 总上下文−输出上限（输入上下文限制）" % round_no,
                  json.dumps(limits, ensure_ascii=False))

        usage = parsed[0][1]
        for key in ("v", "source", "prompt_tokens", "completion_tokens", "total_tokens",
                    "cached_tokens", "user_tokens", "tool_tokens", "tool_call_tokens",
                    "tool_result_tokens", "limits", "actual", "ttft_ms", "latency_ms",
                    "decode_ms", "est_fields"):
            check(key in usage, "usage JSON 有字段 %s" % key, ",".join(sorted(usage.keys())))

        check(int(usage.get("user_tokens") or 0) > 0,
              "usage.user_tokens > 0（用户发送信息占用量）", str(usage.get("user_tokens")))

        # 工具占用量要在**有工具调用的那一轮**上查（别的轮没有工具 ⇒ 0 是对的）
        tool_rows = [(rn, u) for rn, u in parsed if rn in tool_rounds]
        check(bool(tool_rows), "找到有工具调用的那一轮（round_no=%s）" % tool_rounds,
              "rounds=%s" % [rn for rn, _ in parsed])
        if tool_rows:
            tu = tool_rows[0][1]
            check(int(tu.get("tool_tokens") or 0) > 0,
                  "工具那一轮的 usage.tool_tokens > 0（工具占用量）", str(tu.get("tool_tokens")))
            check(int(tu.get("tool_call_tokens") or 0) > 0,
                  "工具那一轮的 usage.tool_call_tokens > 0（工具入参）", str(tu.get("tool_call_tokens")))
            check(int(tu.get("tool_result_tokens") or 0) > 0,
                  "工具那一轮的 usage.tool_result_tokens > 0（接收工具占用）",
                  str(tu.get("tool_result_tokens")))

        # ---- E. 工具失败：errormsg + oplogs error 行 ----
        con = sqlite3.connect(db, timeout=20)
        try:
            tc_rows = con.execute(
                "SELECT tool_name, status, output, errormsg FROM toolcalls").fetchall()
            op_rows = con.execute(
                "SELECT logtype, content FROM oplogs").fetchall()
        finally:
            con.close()
        failed = [r for r in tc_rows if r[1] == "error"]
        check(bool(failed), "失败的工具行 status='error'", repr(tc_rows))
        if failed:
            check(bool(failed[0][3]), "失败行有 errormsg（失败原因落库）", repr(failed[0]))
        err_logs = [r for r in op_rows if r[0] == "error"]
        check(bool(err_logs), "oplogs 里有 error 级行（失败日志进 oplogs）",
              "oplogs=%d error=%d" % (len(op_rows), len(err_logs)))
        if err_logs:
            # 🔴 判据是「**有**一条 error 行写明了是哪个工具失败」，不是「第一条 error 行就是它」：
            #    本闸门在同一个 storage 目录里跑**两次**（第一次故意没有模型 ⇒ 必然 LLM 调用失败，
            #    它留下的 error 行 id 更小）⇒ 只看 err_logs[0] 必然拿到那条 LLM 失败行 ⇒ 假失败。
            hit_tool = [r[1] for r in err_logs if "file_read" in r[1]]
            check(bool(hit_tool), "oplogs 的 error 行写明了是哪个工具失败",
                  (hit_tool[0][:160] if hit_tool else
                   ("没有提到 file_read 的 error 行：%r" % [r[1][:80] for r in err_logs])))

        # ---- F. 老库补列（迁移）----
        con = sqlite3.connect(db, timeout=20)
        try:
            con.execute("ALTER TABLE roundlist DROP COLUMN usage")
            con.execute("DROP INDEX IF EXISTS idx_oplog_conv_type")
            con.commit()
            after = [r[1] for r in con.execute("PRAGMA table_info(roundlist)").fetchall()]
        finally:
            con.close()
        check("usage" not in after, "模拟老库：usage 列已删（迁移前）", ",".join(after))

        run_cli(storage, proj, "再跑一次")
        after2 = cols(db, "roundlist")
        idx2 = index_names(db)
        check("usage" in after2, "老库补列生效：usage 列被补回来", ",".join(after2))
        check("idx_oplog_conv_type" in idx2, "索引补建生效：idx_oplog_conv_type 回来了",
              ",".join(idx2))
    finally:
        shutil.rmtree(base, ignore_errors=True)

    sys_out("")
    sys_out("ALL PASS" if not failures else "HAS FAILURE: " + ", ".join(failures))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())

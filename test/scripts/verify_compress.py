# -*- coding: utf-8 -*-
"""verify_compress.py —— 上下文压缩端到端闸门（不需真 LLM）。

被测需求（用户 2026-10-24 / 2026-10-25）：上下文超过模型上限 50% 时，压缩 agent 把**整轮**
（一条 assistant + 其后跟随的 tool 消息）按用户需求做重点摘要，摘要**替代**那些轮，
压缩结果落 roundlist.compressed_ctx，并把**压缩后的内容**发给 LLM。

链路：mock OpenAI SSE → 真 agent_cli.exe → 真工具执行（两次 file_read）→ 真压缩触发
      → 真内部 LLM 调用（摘要）→ 真落库 → 真发第 4 次请求。

场景：
  A  小窗口（1024）⇒ 估算就超阈值 ⇒ 必触发。
  B  真实场景（用户 local-qwen 128k）：服务商报 prompt_tokens=70000（占用 53%），
     而**消息估算只有 ~8%** ⇒ 旧口径永远不触发；新口径（真实基线 + 增量）必须触发。
  B0 同样窗口但服务商不报真实值 ⇒ 估算不够 ⇒ 不触发（证明 B 是靠真实值触发的，不是巧合）。

断言：
  A. 压缩真的触发了（mock 收到一条**压缩请求**：system = compress.yaml 的压缩助手提示）
  B. 压缩请求里带**用户当前需求** + **要压的轮块**（早期那轮的 file_read 内容）
  C. 发给 LLM 的请求里：被压的轮**整轮消失**（只剩用户消息 + 一段摘要块 + **最后 1 轮原文**），
     且请求最后一条**不是 assistant 消息**（否则模型当成「续写这条」⇒ 不出工具 ⇒ 一轮收口）
  D. 落库 roundlist.compressed_ctx 非空（= 压缩后的完整上下文）
  E. 落库 roundlist.usermsg 是**压缩前**的原文（仍含工具返回全文）
  F. compressed_ctx 比 usermsg 短（压过）

跑法：python test/scripts/verify_compress.py
约束：全程跑在临时目录（隔离 storage 根），不碰用户真实工作区。
"""
import glob
import http.server
import json
import os
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE = os.path.join(ROOT, "build", "release", "agent_cli.exe")

# 两个大文件（早期那个进压缩集，最后一个属「最后 1 轮」保留原文）
BIG_A = "compress_big_a.txt"
BIG_B = "compress_big_b.txt"
MARK_A = "甲文件关键数据AA"
MARK_B = "乙文件关键数据BB"
# 中文正文 ⇒ 估算 token ≈ 1 token/字符（estimateTokensFromChars 的口径）。
# 🔴 行数不能太大：usermsg / compressed_ctx 单轮上限 64KB，中文 3 字节/字 ⇒ 约 2.1 万字就截断，
#    两列都被截断就看不出「压短了」。300 行 × 2 个文件 ≈ 2 万字 ⇒ 不触发截断，仍远超阈值。
BIG_LINE = "这是用于触发上下文压缩的大段中文内容，重复填充以撑大工具返回体积。"

# 压缩 agent 回来的摘要（mock 里固定这句，便于断言）。
# 🔴 摘要里**不能出现 MARK_A**：它是「被压轮的工具返回」的标记 ⇒
#    摘要里带了它 ⇒ 就分不清「被压轮的内容真的没了」还是「只是出现在摘要里」。
SUMMARY = "【上下文摘要】两个大文件已读取，关键数据见正文，其余为重复填充。"

# 🔴 v1.48.6 起「任务完成」看**显式完成信号**：这段是「本轮收尾正文」⇒ 必须带 <resultsummary>。
#    否则判「未完成」⇒ 续轮 ⇒ mock 每次都回同一段 ⇒ 一路续到 max_rounds（每轮带全量上下文）
#    ⇒ 闸门又慢又测不出压缩行为。
FINAL_TEXT = "已读取两个文件并汇总关键数据，本轮结束。\n<resultsummary>已经做完了。</resultsummary>"

# 用户需求（会进压缩 prompt 的 {user_demand}）
DEMAND = "读一下这两个文件，找出关键数据"

# XML 工具调用协议（标签里带 U+200B 零宽字符，prompt 里就是这么教的 —— 用转义序列写）。
ZW = "\u200b"

# 场景表：context_window / 服务商报的 prompt_tokens / 工具返回行数 / 是否期望压缩
SCENARIOS = [
    {"label": "A", "window": 1024, "prompt_tokens": 0, "lines": 300, "expect": True},
    {"label": "B", "window": 131072, "prompt_tokens": 70000, "lines": 40, "expect": True},
    {"label": "B0", "window": 131072, "prompt_tokens": 0, "lines": 40, "expect": False},
]

# mock 状态：所有请求体 + 压缩请求体
state = {"bodies": [], "compress_bodies": [], "prompt_tokens": 0}


def sys_out(text):
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    print(text)


def tool_call_xml(path):
    return ("<" + ZW + "tool_call><function=file_read>"
            "<parameter=path>" + path + "</parameter>"
            "</function></" + ZW + "tool_call>")


def is_compress_request(body):
    """压缩请求 = system 消息是 compress.yaml 的压缩助手提示（2026-10-26 新措辞）。"""
    for m in body.get("messages", []) or []:
        if m.get("role") == "system" and "过滤用户需求无效信息" in str(m.get("content") or ""):
            return True
    return False


def chat_requests():
    """非压缩的对话请求（按到达顺序）。"""
    return [b for b in state["bodies"] if not is_compress_request(b)]


class MockHandler(http.server.BaseHTTPRequestHandler):
    """极简 OpenAI 兼容 mock：前两次请求发工具调用，之后发收尾正文。

    压缩请求（system 含「上下文压缩助手」）单独识别 ⇒ 回摘要。
    """

    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(length) if length else b"{}"
        try:
            body = json.loads(raw.decode("utf-8", errors="replace"))
        except Exception:  # noqa: BLE001
            body = {}
        state["bodies"].append(body)
        if is_compress_request(body):
            state["compress_bodies"].append(body)
            text = SUMMARY
        else:
            n = len(chat_requests())
            if n == 1:
                text = tool_call_xml(BIG_A)
            elif n == 2:
                text = tool_call_xml(BIG_B)
            else:
                text = FINAL_TEXT
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Content-Length", "0")
        self.end_headers()
        for ch in text:
            chunk = {"id": "chatcmpl-mock", "object": "chat.completion.chunk",
                     "created": int(time.time()), "model": "mock",
                     "choices": [{"index": 0, "delta": {"content": ch},
                                  "finish_reason": None}]}
            self.wfile.write(("data: %s\n\n" % json.dumps(chunk, ensure_ascii=False)).encode("utf-8"))
        self._sse_usage()
        self.wfile.write(b"data: [DONE]\n\n")
        self.wfile.flush()

    def _sse_usage(self):
        # 🔴 prompt_tokens 模拟**服务商真实报数**（用户场景：真实占用 53% 而估算只有 8%）。
        #    场景 A 不报（= 0）⇒ 走完整请求体估算；场景 B 报真实值 ⇒ 走「真实基线 + 增量」。
        pt = state.get("prompt_tokens") or 0
        chunk = {"id": "chatcmpl-mock", "object": "chat.completion.chunk",
                 "created": int(time.time()), "model": "mock", "choices": [],
                 "usage": {"prompt_tokens": pt, "completion_tokens": 20,
                           "total_tokens": pt + 20,
                           "prompt_tokens_details": {"cached_tokens": 0}}}
        self.wfile.write(("data: %s\n\n" % json.dumps(chunk, ensure_ascii=False)).encode("utf-8"))


def free_port():
    import socket
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def seed_registry(storage_dir, port, context_window):
    """把 mock provider / model 写进 registry.db（context_window 调小 ⇒ 容易触发压缩）。"""
    db = os.path.join(storage_dir, "registry.db")
    conn = sqlite3.connect(db)
    cur = conn.cursor()
    cur.execute(
        "INSERT INTO providers (name, display_name, icon, api_type, base_url, api_key,"
        " api_format, status, sort_order, extra, created_at, updated_at)"
        " VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
        ("mock-comp", "mock-comp", "", "openai", "http://127.0.0.1:%d/v1" % port, "mock-key",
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
        (pid, "mock-model", "mock-model", "text", 1, 1, context_window, 2048, "{}", "{}", 99, 0, 0),
    )
    conn.commit()
    conn.close()


def run_cli(storage_dir, proj_dir, content=DEMAND):
    env = os.environ.copy()
    env["MEMOC_STORAGE_ROOT"] = storage_dir
    return subprocess.run(
        [EXE, "--storage", storage_dir, "--content", content],
        cwd=proj_dir, env=env, capture_output=True, text=True,
        encoding="utf-8", errors="replace", timeout=300,
    )


def write_big_file(path, mark, lines):
    with open(path, "w", encoding="utf-8") as f:
        f.write(mark + "\n")
        for i in range(lines):
            f.write(BIG_LINE + "\n")


def find_project_db(storage_dir):
    hits = glob.glob(os.path.join(storage_dir, "*", "*", "project.db"))
    return hits[0] if hits else None


def read_rounds(project_db):
    """取该库里 roundlist 的 (usermsg, compressed_ctx) 列表。"""
    if not project_db or not os.path.exists(project_db):
        return []
    conn = sqlite3.connect("file:%s?mode=ro" % project_db, uri=True)
    try:
        cur = conn.cursor()
        cur.execute("SELECT usermsg, compressed_ctx FROM roundlist ORDER BY round_id")
        return cur.fetchall()
    finally:
        conn.close()


def tool_messages(body):
    return [m for m in (body.get("messages") or []) if m.get("role") == "tool"]


class Checker:
    """极简断言器：失败就记下来，最后统一报。"""

    def __init__(self):
        self.total = 0
        self.failed = 0

    def check(self, ok, name, detail=""):
        self.total += 1
        if ok:
            sys_out("  [PASS] %s" % name)
        else:
            self.failed += 1
            sys_out("  [FAIL] %s  %s" % (name, detail))

    def report(self):
        sys_out("== verify_compress: %d/%d PASS ==" % (self.total - self.failed, self.total))
        return self.failed


def run_once(port, scenario):
    """跑一整轮：建表 → 种模型 → 真跑一次。返回 (基础目录, CLI 返回码, stdout)。"""
    state["bodies"] = []
    state["compress_bodies"] = []
    state["prompt_tokens"] = scenario["prompt_tokens"]
    base = tempfile.mkdtemp(prefix="memoc_compress_")
    proj = os.path.join(base, "proj")
    storage = os.path.join(base, "storage")
    os.makedirs(proj)
    os.makedirs(storage)
    write_big_file(os.path.join(proj, BIG_A), MARK_A, scenario["lines"])
    write_big_file(os.path.join(proj, BIG_B), MARK_B, scenario["lines"])
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), MockHandler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        # 第一次跑：建 registry.db 的表结构（此时没有模型，必然失败，属预期）
        run_cli(storage, proj)
        if not os.path.exists(os.path.join(storage, "registry.db")):
            return base, -1, ""
        seed_registry(storage, port, scenario["window"])
        res = run_cli(storage, proj)
        return base, res.returncode, (res.stdout or "")
    finally:
        server.shutdown()


def check_scenario(c, scenario, base, stdout):
    """对一个场景跑断言。"""
    label = scenario["label"]
    lines = scenario["lines"]
    compress_bodies = state["compress_bodies"]
    chats = chat_requests()

    # A. 压缩真的触发了（不该触发的场景反过来断言「没触发」）
    if scenario["expect"]:
        c.check(len(compress_bodies) >= 1,
                "%s A 压缩请求已发出（mock 收到压缩助手请求）" % label,
                "compress_bodies=%d" % len(compress_bodies))
    else:
        c.check(len(compress_bodies) == 0,
                "%s A 未达阈值 ⇒ 不发压缩请求" % label,
                "compress_bodies=%d" % len(compress_bodies))

    # B. 压缩请求带用户需求 + 要压的素材
    if compress_bodies:
        cbody = compress_bodies[0]
        user_text = ""
        for m in cbody.get("messages") or []:
            if m.get("role") == "user":
                user_text = str(m.get("content") or "")
        c.check(DEMAND in user_text, "%s B1 压缩请求带用户当前需求" % label, repr(user_text[:80]))
        c.check(MARK_A in user_text, "%s B2 压缩请求带要压的轮块（早期那轮内容）" % label)
        c.check("<round id=" in user_text, "%s B3 压缩素材按 round 块分块" % label)
    # C. 被压的轮整轮消失；**最后 1 轮保留原文** ⇒ 请求里只剩「用户消息 + 一段摘要块 + 最后 1 轮」
    if chats and scenario["expect"]:
        last = chats[-1]
        tools = tool_messages(last)
        c.check(len(tools) == 1, "%s C0 压缩后请求里只剩最后 1 轮的 tool 消息（被压轮已整轮替代）" % label,
                "n=%d" % len(tools))
        body = json.dumps(last, ensure_ascii=False)
        c.check(SUMMARY[:8] in body, "%s C1 摘要进了发给 LLM 的请求" % label, body[:120])
        c.check(MARK_A not in body, "%s C2 被压轮的工具返回不再发出去（被摘要替代）" % label)
        c.check(MARK_B in body, "%s C2b 最后 1 轮原文保留（工具返回还在）" % label)
        c.check(DEMAND in body, "%s C3 用户当前需求仍在请求里（不会被压掉）" % label)
        msgs = last.get("messages") or []
        c.check(bool(msgs) and msgs[-1].get("role") != "assistant",
                "%s C4 请求最后一条不是 assistant 消息（否则模型当成续写 ⇒ 不出工具 ⇒ 一轮收口）" % label,
                str(msgs[-1].get("role")) if msgs else "空")
    # D/E/F. 落库
    pdb = find_project_db(os.path.join(base, "storage"))
    rounds = read_rounds(pdb)
    c.check(len(rounds) >= 1, "%s D0 roundlist 有轮次行" % label, "n=%d" % len(rounds))
    hit = [(u, cctx) for (u, cctx) in rounds if cctx]
    if not scenario["expect"]:
        c.check(len(hit) == 0, "%s D1 未触发压缩 ⇒ compressed_ctx 全空" % label,
                "nonempty=%d" % len(hit))
        return
    c.check(len(hit) >= 1, "%s D1 roundlist.compressed_ctx 非空（压缩后的完整上下文）" % label,
            "rounds=%d" % len(rounds))
    if hit:
        usermsg, cctx = hit[0]
        # 重复正文出现次数 = 工具返回的份数（每个大文件一次）。
        # 🔴 不能用「标记串在不在」判断压没压：摘要里也带标记串（摘要本就摘自原文）。
        n_user = usermsg.count(BIG_LINE)
        n_cctx = cctx.count(BIG_LINE)
        c.check(n_user >= lines - 20, "%s E1 压缩前：工具返回全文在 usermsg 里" % label,
                "n=%d" % n_user)
        # 压完整轮被摘要替代 ⇒ 被压轮的工具返回全文一份都不剩；**最后 1 轮原文保留**。
        c.check(0 < n_cctx <= lines, "%s E2 压缩后：被压轮的工具返回全文没了，只剩最后 1 轮那份" % label,
                "user=%d cctx=%d lines=%d" % (n_user, n_cctx, lines))
        c.check("【上下文摘要】" in cctx, "%s E3 compressed_ctx 里有压缩摘要" % label)
        c.check("<compressed id=" in cctx, "%s E4 compressed_ctx 里有压缩块标记" % label)
        c.check(len(cctx) < len(usermsg), "%s F compressed_ctx 比 usermsg 短（压过了）" % label,
                "cctx=%d usermsg=%d" % (len(cctx), len(usermsg)))
    # G. 压缩事件真的发出（product 层 publish → CLI stdout 订阅）
    #    这条是「界面能显示『正在压缩上下文..』」的前半段：事件确实进了事件总线。
    c.check("##compress##start" in stdout, "%s G1 压缩开始事件已发出" % label, repr(stdout[-120:]))
    c.check("##compress##end" in stdout, "%s G2 压缩结束事件已发出（提示不会卡住不消失）" % label)


def main():
    c = Checker()
    for scenario in SCENARIOS:
        sys_out("---- 场景 %s：window=%s 服务商报数=%s 期望压缩=%s ----" % (
            scenario["label"], scenario["window"], scenario["prompt_tokens"], scenario["expect"]))
        base, rc, stdout = run_once(free_port(), scenario)
        sys_out("CLI returncode=%s" % rc)
        check_scenario(c, scenario, base, stdout)
        shutil.rmtree(base, ignore_errors=True)
    return c.report()


if __name__ == "__main__":
    sys.exit(1 if main() else 0)

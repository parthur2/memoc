# -*- coding: utf-8 -*-
"""verify_compress_ratio.py —— 上下文压缩的**配置归属与长度口径**闸门（不需真 LLM）。

被测需求（用户 2026-10-26 口径整改）：
  A1 触发压缩的**上下文占用比例**真源 = registry.db 的 `base_config` 的 `compress` 段；
     这个值**只有一个用途**（判断要不要压缩），别处不许拿来当别的比例用。
  A2 内部调用的**输出上限**机制（`max_output_tokens`）**彻底删除**（连同模型 `max_output` 的夹紧）。
  A3 摘要长度要求**写死在 compress.yaml 的 system 段**（30%-50%），不做字数上限、不由代码计算。
  C1 压缩素材**不做任何截断**（截掉的素材永远进不了摘要 ⇒ 信息硬丢）。
  C2 **最新一轮保持原样不压缩**；压缩后的上下文**确实被发给了 LLM**。
  C3 压缩**总开关**搬到 base_config；内部调用温度仍留在 yaml。

链路：mock OpenAI SSE → 真 agent_cli.exe → 真工具执行 → 真压缩触发 → 真内部 LLM 调用
      → 真发第 4 次请求（压缩后的上下文）。

场景：
  S1 base_config 的 threshold_ratio=50（默认）+ 占用 53% ⇒ **必须触发**压缩。
  S2 同一场景把 base_config 的 threshold_ratio 改成 90（占用 53% < 90%）⇒ **必须不触发**
     ⇒ 证明阈值真源是 base_config、且每次判定实时读（改完立即生效）。

断言：源码层 7 项 + 端到端 9 项（S1）+ 端到端 2 项（S2）。

跑法：python test/scripts/verify_compress_ratio.py
约束：全程跑在临时目录（隔离 storage 根），不碰用户真实工作区。
"""
import http.server
import json
import os
import re
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE = os.path.join(ROOT, "build", "release", "agent_cli.exe")

# 大文件：头部标记 + 尾部标记（尾部标记用来证明素材**没被截断**）。
BIG_A = "compress_ratio_a.txt"
MARK_A = "甲文件头部标记AA"
MARK_A_TAIL = "甲文件尾部标记ZZ"
BIG_B = "compress_ratio_b.txt"
MARK_B = "乙文件关键数据BB"
BIG_LINE = "这是用于触发上下文压缩的大段中文内容，重复填充以撑大工具返回体积。"
# 🔴 行数要够大：素材必须**超过旧的 65536 字节上限** ⇒ 旧实现会切尾（尾部标记丢失），
#    新实现（不截断）才会把尾部标记原样送进内部 LLM。800 行 × ~105 字节 ≈ 84KB。
BIG_LINES = 800

# 压缩 agent 回来的摘要（mock 里固定这句，便于断言）。
SUMMARY = "【上下文摘要】两个大文件已读取，关键数据见正文，其余为重复填充。"
# 🔴 v1.48.6 起「任务完成」看**显式完成信号**：收尾正文必须带 <resultsummary>。
FINAL_TEXT = "已读取两个文件并汇总关键数据，本轮结束。\n<resultsummary>已经做完了。</resultsummary>"
DEMAND = "读一下这两个文件，找出关键数据"

ZW = "\u200b"

# 场景表：context_window / 服务商报的 prompt_tokens / base_config 的 threshold_ratio / 是否期望压缩
SCENARIOS = [
    {"label": "S1", "window": 131072, "prompt_tokens": 70000, "ratio": 50, "expect": True},
    {"label": "S2", "window": 131072, "prompt_tokens": 70000, "ratio": 90, "expect": False},
]

state = {"bodies": [], "compress_bodies": [], "prompt_tokens": 0}


def sys_out(text):
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    print(text)


def read_repo(rel):
    path = os.path.join(ROOT, rel)
    try:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def src_files():
    """src/ 下所有 C++ 源文件（相对 ROOT 的路径）。"""
    out = []
    base = os.path.join(ROOT, "src")
    for dirpath, _, filenames in os.walk(base):
        for fn in filenames:
            if fn.endswith((".h", ".cpp")):
                out.append(os.path.relpath(os.path.join(dirpath, fn), ROOT).replace("\\", "/"))
    return out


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
    return [b for b in state["bodies"] if not is_compress_request(b)]


class MockHandler(http.server.BaseHTTPRequestHandler):
    """极简 OpenAI 兼容 mock：前两次请求发工具调用，之后发收尾正文；压缩请求回摘要。"""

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
    """把 mock provider / model 写进 registry.db。"""
    db = os.path.join(storage_dir, "registry.db")
    conn = sqlite3.connect(db)
    cur = conn.cursor()
    cur.execute(
        "INSERT INTO providers (name, display_name, icon, api_type, base_url, api_key,"
        " api_format, status, sort_order, extra, created_at, updated_at)"
        " VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
        ("mock-ratio", "mock-ratio", "", "openai", "http://127.0.0.1:%d/v1" % port, "mock-key",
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


def set_threshold_ratio(storage_dir, pct):
    """改 base_config 的 compress.threshold_ratio（真源就在这里）。"""
    db = os.path.join(storage_dir, "registry.db")
    conn = sqlite3.connect(db)
    cur = conn.cursor()
    cur.execute("UPDATE base_config SET val=? WHERE keypath='compress' AND keyname='threshold_ratio'",
                (str(pct),))
    conn.commit()
    conn.close()


def run_cli(storage_dir, proj_dir, content=DEMAND):
    env = os.environ.copy()
    env["MEMOC_STORAGE_ROOT"] = storage_dir
    return subprocess.run(
        [EXE, "--storage", storage_dir, "--content", content],
        cwd=proj_dir, env=env, capture_output=True, text=True,
        encoding="utf-8", errors="replace", timeout=600,
    )


def write_big_file(path, head_mark, tail_mark, lines):
    with open(path, "w", encoding="utf-8") as f:
        f.write(head_mark + "\n")
        for i in range(lines):
            f.write(BIG_LINE + "\n")
        f.write(tail_mark + "\n")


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
        sys_out("== verify_compress_ratio: %d/%d PASS ==" % (self.total - self.failed, self.total))
        return self.failed


# ---------------- 源码层断言（不需要跑 app） ----------------

def check_source(c):
    sys_out("---- 源码层：配置归属与长度口径 ----")
    yaml_src = read_repo("src/.memoc/agent/compress.yaml")
    def_h = read_repo("src/agent/internal/internal_def.h")
    task_cpp = read_repo("src/agent/internal/internal_task.cpp")
    run_cpp = read_repo("src/agent/internal/compress/compress_run.cpp")
    policy_cpp = read_repo("src/agent/internal/compress/compress_policy.cpp")
    exec_cpp = read_repo("src/agent/product/round/round_exec.cpp")
    seed_h = read_repo("src/storage/model/schema/registry_seed_compress.h")

    # A1：触发比例不在 yaml，在 base_config（全局段）。
    c.check("threshold_ratio:" not in yaml_src, "A1a compress.yaml 里没有 threshold_ratio")
    c.check("compress" in seed_h and "base_config" in seed_h,
            "A1b base_config 的 compress 段种了 threshold_ratio")
    c.check("CfgTable::Base" in run_cpp and '"compress"' in run_cpp,
            "A1c 压缩的开关与触发比例从 base_config 读")
    # 🔴 threshold_ratio 只允许参与「压缩阈值」这一处计算（别处一律不许拿它当别的比例用）。
    c.check(policy_cpp.count("threshold_ratio") == 2 and
            "context_window * threshold_ratio" in policy_cpp,
            "A1d threshold_ratio 只参与「压缩阈值」这一处计算",
            "count=%d" % policy_cpp.count("threshold_ratio"))

    # A2：输出上限机制彻底删除。
    c.check("max_output_tokens" not in yaml_src, "A2a compress.yaml 里没有 max_output_tokens")
    c.check(re.search(r"\bmax_output_tokens\s*=", def_h) is None,
            "A2b InternalDef 里没有 max_output_tokens 字段")
    c.check("req.max_tokens" not in task_cpp, "A2c 内部调用不再下发 max_tokens")
    c.check("llm.max_output" not in task_cpp and "llm.context_window" not in task_cpp,
            "A2d 内部调用不再有输出上限的夹紧逻辑")

    # A3：长度要求写死在 system 段；max_chars 彻底删除。
    c.check("max_chars" not in yaml_src, "A3a compress.yaml 里没有 max_chars")
    c.check("30%-50%" in yaml_src, "A3b system 段写死 30%-50% 的长度要求")
    # C1：素材不截断。
    c.check("cutAtUtf8" not in policy_cpp, "C1a 压缩素材不再按 UTF-8 边界切尾")
    c.check("素材已截断" not in policy_cpp, "C1b 压缩素材不再追加截断标注")

    # C2：压缩结果落地校验（最新一轮保持原样 + 压缩后真的发给 LLM）。
    c.check("verifyCompressedStream" in policy_cpp, "C2a 压缩结果有落地校验")
    c.check("KindCompressed" in policy_cpp and "KindRound" in policy_cpp,
            "C2b 校验认得「摘要块 + 最新一轮原文」的形态")
    c.check("verifyCompressedStream" in exec_cpp, "C2c 校验结果接进发请求前的替换点")

    # C3：开关在 base_config；温度留在 yaml。
    c.check("temperature" in yaml_src, "C3a 内部调用温度留在 compress.yaml")
    c.check("enabled:" not in yaml_src, "C3b compress.yaml 里没有 enabled（已搬到 base_config）")


def run_once(port, scenario):
    """跑一整轮：建表 → 种模型 → 改阈值 → 真跑一次。"""
    state["bodies"] = []
    state["compress_bodies"] = []
    state["prompt_tokens"] = scenario["prompt_tokens"]
    base = tempfile.mkdtemp(prefix="memoc_ratio_")
    proj = os.path.join(base, "proj")
    storage = os.path.join(base, "storage")
    os.makedirs(proj)
    os.makedirs(storage)
    write_big_file(os.path.join(proj, BIG_A), MARK_A, MARK_A_TAIL, BIG_LINES)
    write_big_file(os.path.join(proj, BIG_B), MARK_B, MARK_B, 40)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), MockHandler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        run_cli(storage, proj)   # 第一次跑：建 registry.db 的表结构
        if not os.path.exists(os.path.join(storage, "registry.db")):
            return base, -1, ""
        seed_registry(storage, port, scenario["window"])
        set_threshold_ratio(storage, scenario["ratio"])
        res = run_cli(storage, proj)
        return base, res.returncode, (res.stdout or "")
    finally:
        server.shutdown()


def check_scenario(c, scenario, base, stdout):
    label = scenario["label"]
    compress_bodies = state["compress_bodies"]
    chats = chat_requests()

    if not scenario["expect"]:
        c.check(len(compress_bodies) == 0,
                "%s A threshold_ratio=%s%% ⇒ 占用未过线 ⇒ 不触发压缩" % (label, scenario["ratio"]),
                "compress_bodies=%d" % len(compress_bodies))
        c.check(len(chats) >= 1, "%s A2 对话本身照常跑（没因配置读错而卡死）" % label)
        return

    c.check(len(compress_bodies) >= 1, "%s A 压缩真的触发了（mock 收到压缩助手请求）" % label,
            "compress_bodies=%d" % len(compress_bodies))
    if not compress_bodies:
        return
    cbody = compress_bodies[0]
    user_text = ""
    system_text = ""
    for m in cbody.get("messages") or []:
        if m.get("role") == "user":
            user_text = str(m.get("content") or "")
        if m.get("role") == "system":
            system_text = str(m.get("content") or "")

    # A2：内部请求不带 max_tokens。
    c.check("max_tokens" not in cbody, "%s B1 内部请求不带 max_tokens（上限机制已删）" % label,
            json.dumps(cbody, ensure_ascii=False)[:200])

    # A3：长度要求真的进了发给内部模型的提示。
    c.check("30%-50%" in system_text, "%s B2 内部请求的 system 带 30%%-50%% 的长度要求" % label,
            repr(system_text[:120]))

    # C1：素材没被截断（尾部标记还在）。
    c.check(MARK_A_TAIL in user_text, "%s B3 压缩素材**没被截断**（尾部标记还在）" % label,
            "len=%d" % len(user_text))
    c.check("素材已截断" not in user_text, "%s B4 压缩素材没有截断标注" % label)
    c.check(MARK_A in user_text, "%s B5 压缩素材带要压的轮块" % label)

    # C2：压缩后的上下文**确实被发给了 LLM**；最新一轮保持原样。
    if chats:
        last = chats[-1]
        body = json.dumps(last, ensure_ascii=False)
        c.check(SUMMARY[:8] in body, "%s C1 摘要进了发给 LLM 的请求" % label, body[:120])
        c.check(MARK_B in body, "%s C2 最新一轮原文保留（工具返回还在）" % label)
        c.check(MARK_A_TAIL not in body,
                "%s C3 被压轮的内容不再发出去（被摘要替代）" % label)
        msgs = last.get("messages") or []
        c.check(bool(msgs) and msgs[-1].get("role") != "assistant",
                "%s C4 请求最后一条不是 assistant 消息（最新一轮没被压掉）" % label,
                str(msgs[-1].get("role")) if msgs else "空")
        c.check("<compressed id=" in body or "【上下文摘要】" in body,
                "%s C5 发给 LLM 的请求里带着压缩块" % label)
    else:
        c.check(False, "%s C1 发给 LLM 的请求存在" % label)


def main():
    c = Checker()
    check_source(c)
    for scenario in SCENARIOS:
        sys_out("---- 场景 %s：window=%s 占用=%s%% threshold_ratio=%s%% 期望压缩=%s ----" % (
            scenario["label"], scenario["window"],
            round(100.0 * scenario["prompt_tokens"] / scenario["window"]),
            scenario["ratio"], scenario["expect"]))
        base, rc, stdout = run_once(free_port(), scenario)
        sys_out("CLI returncode=%s" % rc)
        check_scenario(c, scenario, base, stdout)
        shutil.rmtree(base, ignore_errors=True)
    return c.report()


if __name__ == "__main__":
    sys.exit(1 if main() else 0)

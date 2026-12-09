# -*- coding: utf-8 -*-
"""replay_compress_judge.py —— 用**真实请求日志 + 真实 usage** 回放上下文压缩判据。

用途（用户 2026-10-24 的那次「压了 5 轮都没压」）：
    判断「上下文是否超出 50%」的判据，必须与日志页的上下文占用率**同源**。
    这个脚本把真实数据摊开：每一轮的真实占用（旧判据 / 新判据分别会怎么判），
    一眼就能看出判据该在哪一轮翻转 —— 不用再靠猜。

数据来源（自动发现，不需要参数）：
    build/release/logs/llm_request_*.jsonl   —— 每次 LLM 请求的完整请求体
    build/release/.memoc/workspace/*/*/project.db —— roundlist.usage（服务商真实 token）

口径：
    旧判据 = 只算非 system 消息的 content 字符估算（按字节）—— 历史实现，永远偏低。
    新判据 = 上一轮真实占用(prompt+completion) + 本轮新增消息估算（按字符）。

跑法：python test/scripts/replay_compress_judge.py
输出：ASCII（Windows 控制台是 GBK ⇒ 中文/符号会抛 UnicodeEncodeError ⇒ 只出 ASCII）。
"""
import glob
import io
import json
import os
import sqlite3
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LOG_DIR = os.path.join(ROOT, "build", "release", "logs")
WS_DIR = os.path.join(ROOT, "build", "release", ".memoc", "workspace")

# 上下文压缩机制的默认阈值比例（src/.memoc/agent/compress.yaml 的 threshold_ratio）。
THRESHOLD_RATIO = 0.5


def out(text):
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    print(text)


def est_bytes(s):
    """旧口径：按字节（CJK 3 字节算 3 token）。"""
    t = 0.0
    for c in s.encode("utf-8", "replace"):
        t += 1.0 if c >= 0x80 else 0.25
    return t


def est_chars(s):
    """新口径：按字符（CJK 1 字 1 token、ASCII 4 字符 1 token）。"""
    t = 0.0
    for ch in s:
        t += 1.0 if ord(ch) >= 128 else 0.25
    return t


def newest_request_log():
    hits = sorted(glob.glob(os.path.join(LOG_DIR, "llm_request_*.jsonl")),
                  key=lambda p: os.path.getmtime(p))
    return hits[-1] if hits else None


def load_bodies(path):
    """每轮最后一条请求体（同一轮可能重试多次 ⇒ 取最后一条）。"""
    per_round = {}
    with io.open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            try:
                d = json.loads(line)
            except Exception:
                continue
            rb = d.get("request_body")
            if rb:
                per_round[d.get("round")] = rb
    return per_round


def load_usage():
    """{round_no: usage JSON} —— 取各 project.db 里同轮号最新的那份。"""
    usage = {}
    for db in glob.glob(os.path.join(WS_DIR, "*", "*", "project.db")):
        try:
            conn = sqlite3.connect("file:%s?mode=ro" % db.replace("\\", "/"), uri=True)
            cur = conn.cursor()
            cur.execute("SELECT round_no, usage FROM roundlist WHERE usage IS NOT NULL")
            rows = cur.fetchall()
            conn.close()
        except sqlite3.Error:
            continue
        for rn, raw in rows:
            try:
                obj = json.loads(raw)
            except Exception:
                continue
            if obj.get("source") != "provider":
                continue          # 只信服务商真实报数
            key = int(rn or 0)
            if key not in usage:
                usage[key] = obj
    return usage


def body_parts(body):
    """请求体里真正发给模型的所有文本（system + 消息 + tool_calls 参数 + 工具定义）。"""
    parts = []
    for m in (body.get("messages") or []):
        parts.append(str(m.get("content") or ""))
        for tc in (m.get("tool_calls") or []):
            fn = tc.get("function") or {}
            parts.append(str(fn.get("name") or ""))
            parts.append(str(fn.get("arguments") or ""))
    for t in (body.get("tools") or []):
        fn = t.get("function") if isinstance(t, dict) else None
        if isinstance(fn, dict):
            parts.append(str(fn.get("name") or ""))
            parts.append(str(fn.get("description") or ""))
            parts.append(str(fn.get("parameters") or ""))
    return parts


def old_judge_est(body):
    """旧代码的真实判据：非 system 消息的 content 字符估算（按字节）。"""
    t = 0.0
    for m in (body.get("messages") or []):
        if m.get("role") == "system":
            continue
        t += est_bytes(str(m.get("content") or ""))
    return int(t)


def main():
    log = newest_request_log()
    if not log:
        out("[skip] no llm_request_*.jsonl under %s" % LOG_DIR)
        return 0
    per_round = load_bodies(log)
    usage = load_usage()
    if not per_round:
        out("[skip] request log has no bodies: %s" % log)
        return 0
    out("request log : %s" % os.path.basename(log))
    out("rounds      : %d" % len(per_round))
    out("")
    out("round | real_ctx(prompt+comp)  occ  | OLD_est  OLD_fire | NEW_pred  NEW_fire")
    out("------+-------------------------+---------+----------+-----------+---------")

    prev = None
    rows = []
    for rn in sorted(per_round, key=lambda x: int(x or 0)):
        body = json.loads(per_round[rn])
        u = usage.get(int(rn or 0)) or {}
        real_p = u.get("prompt_tokens")
        if real_p is None:
            continue
        real_c = u.get("completion_tokens") or 0
        limit = ((u.get("limits") or {}).get("context")) or 0
        thr = int(limit * THRESHOLD_RATIO)
        old_est = old_judge_est(body)
        new_msg = int(sum(est_chars(p) for p in body_parts(body)))
        real_ctx = real_p + real_c
        occ = ("%.1f%%" % (100.0 * real_ctx / limit)) if limit else "-"
        old_fire = "YES" if thr and old_est > thr else "no"
        if prev is None:
            new_pred = None
        else:
            delta = new_msg - prev[1]
            new_pred = prev[0] + (delta if delta > 0 else 0)
        new_fire = "-" if new_pred is None else ("YES" if thr and new_pred > thr else "no")
        rows.append((rn, real_ctx, occ, old_est, old_fire, new_pred, new_fire, thr, limit))
        prev = (real_ctx, new_msg)

    for rn, real_ctx, occ, old_est, old_fire, new_pred, new_fire, thr, limit in rows:
        out("%-5s | %-23s %-5s | %-8d %-8s | %-9s %s" %
            (rn, real_ctx, occ, old_est, old_fire,
             "-" if new_pred is None else new_pred, new_fire))
    if rows:
        out("")
        out("threshold   = %s (context_window %s x %.1f)" % (rows[-1][7], rows[-1][8], THRESHOLD_RATIO))
        out("OLD_fire    = 旧判据（只算消息 content、且按字节）会不会压")
        out("NEW_pred    = 新判据预计的上下文占用（真实基线 + 本轮新增）")
    return 0


if __name__ == "__main__":
    sys.exit(main())

import json
import os
import sqlite3
import threading
import time
from http.server import BaseHTTPRequestHandler


# ws_multi_mock_llm.py —— WS 多会话真机闸门的 mock LLM（慢速流式 + 回显最后一条用户消息）+ 沙箱模型种子。
# 独立成模块的原因：verify_ws_multi_session.py 已触 30KB 单文件红线（scan_30kb.py）。

STATE = {"requests": [], "sent": [], "lock": threading.Lock()}


def make_handler(model):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):
            pass

        def do_POST(self):
            length = int(self.headers.get("Content-Length", 0))
            raw = self.rfile.read(length) if length else b"{}"
            try:
                body = json.loads(raw.decode("utf-8", errors="replace"))
            except Exception:
                body = {}
            last_user = ""
            for m in body.get("messages") or []:
                if m.get("role") == "user":
                    last_user = str(m.get("content") or "")
            reply = "回:" + last_user
            # 🔴 v1.48.6 起「任务完成」看**显式完成信号**：收尾正文必须带 <resultsummary>，
            #    否则判「未完成」⇒ 续轮 ⇒ 轮数变多 ⇒ 本闸门按 (sid,round) 分组的断言会多出分组
            #    （且被 F5 刷新打断的那一轮会变成没有标记的半截前缀 ⇒ 判据直接挂）。
            #    标记算进 40 字符预算里 ⇒ 单轮流式还是 ~5s（并发时间窗不变），
            #    且正文开头仍是「回:AAA」这种可辨认的前缀。
            #    填充用 ASCII '-'（不用 '…'）⇒ 顺序错乱时肉眼一眼看得出（'…' 太像省略号）。
            tag = "<resultsummary>ok</resultsummary>"
            if len(reply) < 40 - len(tag):
                reply = reply + "-" * (40 - len(tag) - len(reply))
            reply = reply + tag
            sent = []
            with STATE["lock"]:
                STATE["requests"].append({
                    "at": time.time(),
                    "last_user": last_user,
                    "model": body.get("model"),
                })
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Content-Length", "0")
            self.end_headers()
            for i in range(0, len(reply), 2):
                chunk = {"id": "c", "object": "chat.completion.chunk",
                         "created": int(time.time()), "model": model,
                         "choices": [{"index": 0, "delta": {"content": reply[i:i + 2]},
                                      "finish_reason": None}]}
                sent.append(reply[i:i + 2])
                self.wfile.write(("data: %s\n\n" % json.dumps(chunk, ensure_ascii=False)).encode("utf-8"))
                self.wfile.flush()
                time.sleep(0.25)      # 🔴 慢速 ⇒ 会话在切换时仍在跑
            self.wfile.write(b"data: [DONE]\n\n")
            self.wfile.flush()
            with STATE["lock"]:
                STATE["sent"].append({"last_user": last_user, "chunks": sent})

    return Handler


def seed_models(sbx_root, port, model, provider):
    """沙箱 registry.db 里种一个 mock 供应商 + 模型（指向本地 mock LLM）。"""
    reg = os.path.join(sbx_root, ".memoc", "workspace", "registry.db")
    now = int(time.time() * 1000)
    con = sqlite3.connect(reg)
    try:
        cur = con.cursor()
        cur.execute("DELETE FROM models WHERE model_id=?", (model,))
        cur.execute("DELETE FROM providers WHERE name=?", (provider,))
        # 🔴 ux_models_default 是**部分唯一索引**（全库仅 1 行 is_default=1）⇒
        #    沙箱里已有的默认模型会挡住插入 ⇒ 先全清再种自己的。
        cur.execute("UPDATE models SET is_default=0 WHERE is_default=1")
        cur.execute(
            "INSERT INTO providers (name, display_name, api_type, base_url, api_key, api_format,"
            " status, sort_order, extra, created_at, updated_at)"
            " VALUES (?,?,?,?,?,?,?,?,?,?,?)",
            (provider, provider, "openai", "http://127.0.0.1:%d/v1/" % port, "mock-key",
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
            (pid, model, model, "text", 1, 1, 131072, 2048, "{}", "{}", 999, now, now))
        con.commit()
    finally:
        con.close()



# -*- coding: utf-8 -*-
"""临时诊断：透明代理真 LLM，记录每次请求/返回。"""
import json
import os
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

PORT = 18099
LOG = os.path.join(os.path.dirname(os.path.abspath(__file__)), "_proxy_log.jsonl")
_lock = threading.Lock()
_counter = [0]

REAL = "http://127.0.0.1:8091"


def _dump(obj):
    with _lock:
        _counter[0] += 1
        i = _counter[0]
        with open(LOG, "a", encoding="utf-8") as f:
            f.write(json.dumps({"i": i, **obj}, ensure_ascii=False) + "\n")
    return i


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass

    def do_GET(self):
        # 转发 GET（闸门的可用性探测打的是 /v1/models）。
        import urllib.request
        req = urllib.request.Request(REAL + self.path, method="GET")
        try:
            resp = urllib.request.urlopen(req, timeout=30)
            data = resp.read()
            self.send_response(resp.status)
            self.send_header("Content-Type", resp.headers.get("Content-Type",
                                                            "application/json"))
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        except Exception as e:
            self.send_response(502)
            self.send_header("Content-Length", "0")
            self.end_headers()

    def do_POST(self):
        import urllib.request
        length = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(length) if length else b"{}"
        try:
            body = json.loads(raw.decode("utf-8", errors="replace"))
        except Exception:
            body = {}
        text = json.dumps(body, ensure_ascii=False)
        kind = "SCHED" if "你是调度 Agent" in text else (
            "WORKER" if "你是任务执行 Agent" in text else "?")
        # 🔴 存下**完整**请求体：离线可重放、可精确算 prompt 长度 / 工具数量。
        with _lock:
            _counter[0] += 1
            _seq = _counter[0]
        reqdir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "_proxy_req")
        os.makedirs(reqdir, exist_ok=True)
        with open(os.path.join(reqdir, "%03d_%s.json" % (_seq, kind)), "w",
                  encoding="utf-8") as f:
            f.write(text)
        req = urllib.request.Request(
            REAL + self.path, data=raw, method="POST",
            headers={"Content-Type": "application/json"})
        t0 = time.time()
        try:
            resp = urllib.request.urlopen(req, timeout=300)
            data = resp.read()
        except urllib.error.HTTPError as e:
            # 🔴 HTTP 5xx 时 urllib 抛 HTTPError，body 里才有服务端的真实原因
            #    （例如 "Context size has been exceeded."）—— 不单独捕获就只剩一句
            #    "HTTP Error 500: Internal Server Error"，定位不到根因。
            eb = e.read().decode("utf-8", errors="replace")
            _dump({"kind": kind, "err": "HTTP %s" % e.code, "err_body": eb[:800],
                   "req_max_tokens": body.get("max_tokens"),
                   "req_n_tools": len(body.get("tools") or []),
                   "req_n_messages": len(body.get("messages") or [])})
            self.send_response(e.code)
            self.send_header("Content-Type", "application/json")
            payload = eb.encode("utf-8")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
            self.wfile.flush()
            return
        except Exception as e:
            _dump({"kind": kind, "err": str(e)})
            self.send_response(502)
            self.end_headers()
            return
        dt = int((time.time() - t0) * 1000)
        # 解析 SSE：抽 content / tool_calls
        content, toolcalls, finish = [], [], ""
        usage = {}
        for line in data.decode("utf-8", errors="replace").split("\n"):
            if not line.startswith("data: "):
                continue
            payload = line[6:].strip()
            if payload == "[DONE]":
                continue
            try:
                d = json.loads(payload)
            except Exception:
                continue
            if d.get("usage"):
                usage = d["usage"]
            for ch in (d.get("choices") or []):
                delta = ch.get("delta") or {}
                if delta.get("content"):
                    content.append(delta["content"])
                for tc in (delta.get("tool_calls") or []):
                    fn = tc.get("function") or {}
                    if fn.get("name"):
                        toolcalls.append("[TOOL %s args=%s]" % (fn.get("name"),
                                                              str(fn.get("arguments"))[:200]))
                    elif fn.get("arguments"):
                        toolcalls.append("[ARGS %s]" % str(fn.get("arguments"))[:200])
                if ch.get("finish_reason"):
                    finish = ch.get("finish_reason")
        think = []
        for line in data.decode("utf-8", errors="replace").split("\n"):
            if not line.startswith("data: "):
                continue
            payload = line[6:].strip()
            if payload == "[DONE]":
                continue
            try:
                d = json.loads(payload)
            except Exception:
                continue
            for ch in (d.get("choices") or []):
                dl = ch.get("delta") or {}
                if dl.get("reasoning_content"):
                    think.append(dl["reasoning_content"])
        _dump({"kind": kind, "ms": dt, "finish": finish,
               "content": "".join(content)[:600],
               "think": "".join(think)[:400],
               "raw_head": data[:600].decode("utf-8", errors="replace"),
               "toolcalls": "".join(toolcalls)[:600],
               "n_messages": len(body.get("messages") or []),
               "usage": usage,
               "req_max_tokens": body.get("max_tokens"),
               "req_n_tools": len(body.get("tools") or []),
               "req_sys_chars": len(json.dumps(
                   (body.get("messages") or [{}])[0].get("content") or "",
                   ensure_ascii=False)),
               "req_tail": text[-400:]})
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)
        self.wfile.flush()


if __name__ == "__main__":
    if os.path.exists(LOG):
        os.remove(LOG)
    srv = ThreadingHTTPServer(("127.0.0.1", PORT), H)
    print("proxy on %d" % PORT, flush=True)
    srv.serve_forever()

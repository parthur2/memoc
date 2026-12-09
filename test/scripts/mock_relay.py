# -*- coding: utf-8 -*-
"""mock_relay.py —— 本地转发器：把 memoc 的请求**原样**转发到真实远端，同时落盘请求/响应。

🔴 **为什么需要它**（2026-10-28，MiMo 真 LLM 排查）：
   agent_cli **不装配 log_paths** ⇒ 拿不到 memoc 发出的请求体/响应体
   （llm_request / llm_response 日志在 CLI 路径上是空的 ⇒ 只能看到
   「服务端返回错误」这句结论，看不到**发了什么**）。
   于是本脚本在本地起一个 OpenAI 兼容端点：
     memoc ──► 本地 relay（记录请求体 + 响应体）──► 真实远端（MiMo）
   记录下来就能逐字对比「memoc 发的」与「我手工发的」，差在哪一目了然。

用法：
    python mock_relay.py --listen 127.0.0.1:8099 --upstream https://…/v1 --key …
    然后把闸门指向 http://127.0.0.1:8099/v1
"""
import argparse
import json
import os
import sys
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

OUT_DIR = os.environ.get("RELAY_OUT", os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                                     "_relay_logs"))
STATE = {"upstream": "", "key": "", "n": 0}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *a):
        pass   # 静音默认 stderr 日志

    def _record(self, kind, obj):
        os.makedirs(OUT_DIR, exist_ok=True)
        STATE["n"] += 1
        path = os.path.join(OUT_DIR, "%03d_%s.json" % (STATE["n"], kind))
        with open(path, "w", encoding="utf-8") as f:
            json.dump(obj, f, ensure_ascii=False, indent=2)
        print("[relay] %s -> %s" % (kind, path), flush=True)

    def _proxy(self, method):
        length = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(length) if length else b""
        self._record("request", {
            "method": method,
            "path": self.path,
            "headers": {k: v for k, v in self.headers.items()},
            "body": body.decode("utf-8", "replace"),
        })
        # 🔴 **版本段去重**：上游 base 已含 /v1，而转发过来的 path 也含 /v1
        #    ⇒ 直接拼会变成 /v1/v1/chat/completions ⇒ 上游 404。
        up = STATE["upstream"].rstrip("/")
        p = self.path
        if up.endswith("/v1") and p.startswith("/v1/"):
            p = p[3:]        # 去掉重复的 /v1
        url = up + p
        h = {"Content-Type": "application/json"}
        if STATE["key"]:
            h["Authorization"] = "Bearer " + STATE["key"]
        req = urllib.request.Request(url, data=body if body else None, headers=h, method=method)
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        try:
            with opener.open(req, timeout=300) as r:
                data = r.read()
                status = r.status
                ctype = r.headers.get("Content-Type", "application/json")
        except urllib.error.HTTPError as e:
            data = e.read()
            status = e.code
            ctype = e.headers.get("Content-Type", "application/json")
        except Exception as e:
            data = json.dumps({"error": {"message": "relay upstream failed: %s" % e}}).encode()
            status = 502
            ctype = "application/json"
        self._record("response", {"status": status, "body": data.decode("utf-8", "replace")})
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_POST(self):
        self._proxy("POST")

    def do_GET(self):
        self._proxy("GET")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--listen", default="127.0.0.1:8099")
    ap.add_argument("--upstream", required=True)
    ap.add_argument("--key", default="")
    args = ap.parse_args()
    STATE["upstream"] = args.upstream
    STATE["key"] = args.key
    host, port = args.listen.split(":")
    srv = ThreadingHTTPServer((host, int(port)), Handler)
    print("[relay] 监听 http://%s  →  %s" % (args.listen, args.upstream), flush=True)
    print("[relay] 记录目录: %s" % OUT_DIR, flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    main()

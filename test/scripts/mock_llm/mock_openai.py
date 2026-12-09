#!/usr/bin/env python3
# mock_openai.py —— 极简 OpenAI 兼容 mock server,模拟 /chat/completions SSE 流式响应
import json
import time
from http.server import BaseHTTPRequestHandler, HTTPServer


def make_sse_chunk(content, finish_reason=None):
    chunk = {
        "id": "chatcmpl-mock",
        "object": "chat.completion.chunk",
        "created": int(time.time()),
        "model": "mock",
        "choices": [{
            "index": 0,
            "delta": {},
            "finish_reason": finish_reason,
        }],
    }
    if content is not None:
        chunk["choices"][0]["delta"]["content"] = content
    return f"data: {json.dumps(chunk, ensure_ascii=False)}\n\n"


def make_tool_call_chunk(name, args_json):
    chunk = {
        "id": "chatcmpl-mock",
        "object": "chat.completion.chunk",
        "created": int(time.time()),
        "model": "mock",
        "choices": [{
            "index": 0,
            "delta": {
                "tool_calls": [{
                    "index": 0,
                    "id": "call_001",
                    "type": "function",
                    "function": {
                        "name": name,
                        "arguments": args_json,
                    },
                }],
            },
            "finish_reason": None,
        }],
    }
    return f"data: {json.dumps(chunk, ensure_ascii=False)}\n\n"


class MockHandler(BaseHTTPRequestHandler):
    def log_message(self, format, *args): pass  # 静默

    def do_POST(self):
        if "/chat/completions" not in self.path:
            self.send_error(404)
            return

        length = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(length) if length else b"{}"
        # 中文 body 含 UTF-8 字节,某些 Windows Python 默认 GBK
        for enc in ("utf-8", "gbk", "latin-1"):
            try:
                body = raw.decode(enc)
                break
            except UnicodeDecodeError:
                continue
        else:
            body = "{}"
        try:
            req = json.loads(body)
        except Exception:
            req = {}

        messages = req.get("messages", [])
        last_user = ""
        for m in reversed(messages):
            if m.get("role") == "user":
                last_user = m.get("content", "")
                break

        # 模拟响应
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()

        # Step 1: 文本 + tool_call
        text_response = f"你好,我看到你说:{last_user}\n让我读一下文件。"
        for ch in text_response:
            self.wfile.write(make_sse_chunk(ch).encode("utf-8"))
            self.wfile.flush()
            time.sleep(0.02)

        # tool_call
        args_json = json.dumps({"path": "/tmp/test.txt"})
        self.wfile.write(make_tool_call_chunk("file_read", args_json).encode("utf-8"))
        self.wfile.flush()

        # 结束
        self.wfile.write(make_sse_chunk(None, "tool_calls").encode("utf-8"))
        self.wfile.write(b"data: [DONE]\n\n")
        self.wfile.flush()


if __name__ == "__main__":
    server = HTTPServer(("127.0.0.1", 8765), MockHandler)
    print("[mock_openai] listening on http://127.0.0.1:8765")
    server.serve_forever()
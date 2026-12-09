# -*- coding: utf-8 -*-
"""mock_llm_lib.py —— 桌面端 E2E 的 mock LLM 底座（OpenAI 兼容 /v1/chat/completions）。

为什么抽出来：沙箱 E2E 都要「真点输入框 → 真发请求 → 后端真落库」，
而 mock LLM 服务与「把 mock 模型种进沙箱 registry.db」这两段在多个脚本里各抄了一份
⇒ 改一处协议（回包形态 / 模型表字段）要改 N 个脚本。

两件东西：
  1) MockLlm —— 起一个本地 HTTP 服务，任何 POST 都按 SSE 逐字回一段固定正文；
     收到的请求体留在 .requests 里（断言「后端真发过请求」用）。
  2) seed_models() —— 把 provider / endpoint / model 三行种进沙箱 registry.db
     （app 启动时读得到 ⇒ 之后 app 自己走真实链路调这个 mock）。

🔴 Windows 控制台是 GBK(936) ⇒ 打印特殊符号会抛 UnicodeEncodeError
   （崩在 print 而不在断言 ⇒ 表现为「莫名其妙的红」）。这里统一降级错误处理。
"""
import json
import os
import socket
import sqlite3
import sys
import threading

# mock 模型的上下文窗口（真实模型量级）。
# 🔴 不能再给 8192：agent **自己的** system 提示 + 11 个工具定义就约 8.2k token
#    ⇒ 超过 8192 的一半 ⇒ 上下文压缩机制会（正确地）触发 ⇒ 多轮工具流里
#    凭空多出一次内部 LLM 调用 ⇒ mock 的应答序列被打乱 ⇒ 无关闸门假红。
MOCK_CONTEXT_WINDOW = 131072
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(errors="replace")
    except Exception:
        pass


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class MockLlm:
    """最小 mock LLM：回 SSE（逐字），并记录收到的请求体。

    reply：字符串 ⇒ 每次请求都回同一段；
           **列表** ⇒ 第 n 次请求回第 n 段（用完停在最后一段）——
           多轮工具任务必须用它，否则每次都回带工具调用的那段 ⇒ 工具循环不收敛、
           轮次无限增长（实测：8 轮 16 条工具行，而不是预期的 3 轮 2 条）。
           **字典** ⇒ 特殊形态，按 key 分流：
             {"tool_calls":[{"name":"X","arguments":{...}}]} ⇒ 发**原生 OpenAI tool_calls**
             （SSE 的 delta.tool_calls；llama.cpp 这类原生 function-calling 的真实形态）；
             {"text":"..."} ⇒ 等价于字符串（发正文）。
    usage：可选。给定时在正文之后补一段 **choices 为空数组** 的 usage 段
    （OpenAI `stream_options.include_usage` 的真实形态）⇒ 后端能算出本轮 token
    ⇒ roundlist.usage / usage_tokens 落库 ⇒ 日志页的「上下文占用百分比」是真值。
    不给时（默认）行为与从前一致（只有正文 chunk）。
    fail_at：可选。**这些请求序号（0 起）** 返回 HTTP 错误而不是 SSE —— 用来复现
    「服务端 500 ⇒ 本轮零输出」这条路径（fail_status / fail_body 决定错误形态）。
    序号按收到的请求顺序累计；测试里可在场景之间改写它来切换行为。
    """

    def __init__(self, reply, model="mock-model", usage=None,
                 fail_at=(), fail_status=500,
                 fail_body='{"error":{"code":500,"message":"mock injected failure"}}',
                 reply_fn=None, reasoning=None, delay_per_chunk=0.0, finish_reason=None,
                 delay_fn=None, stream_error=None):
        self.reply = reply
        self.model = model
        self.usage = usage
        self.fail_at = set(fail_at)
        self.fail_status = fail_status
        self.fail_body = fail_body
        # 🔴 可选：按**收到的请求**决定回哪一段（reply_fn(index, requests) -> str）。
        #    reply 是列表时只能按序号取；遇到「模型要先收到提示才改口」这类场景就得看请求内容。
        self.reply_fn = reply_fn
        # 可选：思考内容（走 delta.reasoning_content）。
        # 🔴 重复率检测看的就是**思考** ⇒ 测「模型空转」必须能产出 reasoning。
        self.reasoning = reasoning
        # 可选：每个 chunk 之间的间隔（秒）—— 测「单轮总时长上限」用（慢速吐数据 ⇒
        # recv 空闲超时不会触发，只有总时长上限能掐断）。
        self.delay_per_chunk = delay_per_chunk
        # 可选：按**收到的请求**决定这次响应前先睡多久（秒）—— delay_fn(index, requests) -> float。
        # 🔴 用途：让某条请求「慢到触发超时/看门狗」⇒ 才测得到**中断**路径。
        #    delay_per_chunk 是全局的、且只作用于正文 chunk（原生 tool_calls 那条路不生效），
        #    没法按请求区分 ⇒ 单测「子 Agent 被看门狗打断」时必须用这个。
        self.delay_fn = delay_fn
        # 可选：结束原因（"stop" / "length" / …）—— 在正文之后补一段**独立**的 choices 段
        # （delta 为空 + finish_reason 有值），这才是 OpenAI 兼容的**真实形态**。
        # 🔴 以前 mock 从不发这一段 ⇒ 后端拿不到 finish_reason ⇒
        #    「输出被 max_tokens 截断」这条判据在测试里根本测不出来。
        self.finish_reason = finish_reason
        # 可选：**流内错误段**（HTTP 200，但 SSE 第一段是 {"error":{...}}）。
        # 🔴 为什么必须有这条：真实服务端（llama.cpp 的上下文超限、vLLM 的调度失败）
        #    在**流式请求**里报错时，HTTP 状态码**仍是 200**，错误写在 SSE 段里。
        #    只测 HTTP 5xx 那条路的话，「服务端在流里报错 ⇒ 本轮零输出且看不出原因」
        #    这个坑根本测不出来。取值可以是：
        #      · str  ⇒ {"error":{"message": <str>}}
        #      · dict ⇒ {"error": <dict>}（原样塞进去，自己写完整形态）
        #      · list ⇒ 按请求序号取（同 reply 的列表语义）
        self.stream_error = stream_error
        self.port = free_port()
        self.requests = []
        self._httpd = None
        self._thread = None

    def reset_requests(self):
        """清掉已收请求记录（场景切换时用；fail_at 的序号也随之从 0 重算）。"""
        self.requests = []

    def _reply_for(self, index):
        """第 index 次请求该回哪一段（reply 是列表时按序取，用完停最后一段）。"""
        if self.reply_fn is not None:
            return self.reply_fn(index, self.requests)
        if isinstance(self.reply, (list, tuple)):
            if not self.reply:
                return ""
            return self.reply[min(index, len(self.reply) - 1)]
        return self.reply

    @staticmethod
    def _sse(wfile, obj):
        """写一段 SSE（data: + JSON + 空行）。"""
        wfile.write(("data: %s\n\n" % json.dumps(obj, ensure_ascii=False)).encode("utf-8"))

    def _emit_tool_calls(self, wfile, calls):
        """发原生 OpenAI tool_calls（SSE 的 delta.tool_calls）。

        🔴 为什么要有这条路径：真实世界里走**原生 function-calling** 的服务端
        （llama.cpp --jinja / vLLM / OpenAI 官方）就是这么发的，
        而正文协议(XML)那条路的参数值**一律是字符串** ⇒ 数组参数(如 agent_spawn.tasks)
        在两条路上的形态完全不同 ⇒ 两条都要能测。
        """
        for i, call in enumerate(calls):
            name = call.get("name") or ""
            args = call.get("arguments")
            args_json = args if isinstance(args, str) else json.dumps(args or {}, ensure_ascii=False)
            self._sse(wfile, {"id": "c", "object": "chat.completion.chunk",
                              "created": int(time.time()), "model": self.model,
                              "choices": [{"index": 0, "delta": {"tool_calls": [
                                  {"index": i, "id": call.get("id") or ("call_%d" % (i + 1)),
                                   "type": "function",
                                   "function": {"name": name, "arguments": args_json}}]},
                                  "finish_reason": None}]})
        # 结束原因段（OpenAI 真实形态：choices 非空、delta 为空、finish_reason=tool_calls）。
        self._sse(wfile, {"id": "c", "object": "chat.completion.chunk",
                          "created": int(time.time()), "model": self.model,
                          "choices": [{"index": 0, "delta": {},
                                       "finish_reason": "tool_calls"}]})

    @property
    def base_url(self):
        return "http://127.0.0.1:%d/v1/" % self.port

    def start(self):
        outer = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, fmt, *args):
                pass

            def do_POST(self):
                length = int(self.headers.get("Content-Length", 0))
                raw = self.rfile.read(length) if length else b"{}"
                try:
                    outer.requests.append(json.loads(raw.decode("utf-8", errors="replace")))
                except Exception:
                    outer.requests.append({})
                idx = len(outer.requests) - 1
                # 🔴 按请求决定的延迟（在**发响应头之前**睡）⇒ 客户端整段等待 ⇒
                #    「这一轮很慢」的效果（不是 chunk 之间的间隔）。
                if outer.delay_fn:
                    d = outer.delay_fn(idx, outer.requests)
                    if d:
                        time.sleep(d)
                if idx in outer.fail_at:
                    # 注入错误：回 HTTP 错误码（不是 SSE）⇒ 客户端拿到零输出。
                    body = outer.fail_body.encode("utf-8")
                    self.send_response(outer.fail_status)
                    self.send_header("Content-Type", "application/json")
                    self.send_header("Content-Length", str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)
                    self.wfile.flush()
                    return
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.send_header("Cache-Control", "no-cache")
                self.send_header("Content-Length", "0")
                self.end_headers()
                # 🔴 流内错误段（HTTP 200 + SSE 里第一段就是 {"error":{...}}）——
                #    真实服务端（llama.cpp 上下文超限 / vLLM 调度失败）就是这个形态。
                #    不走这条路的话「服务端在流里报错」根本测不出来。
                se = outer.stream_error
                if isinstance(se, (list, tuple)):
                    se = se[min(idx, len(se) - 1)] if se else None
                if se:
                    if isinstance(se, str):
                        payload = {"error": {"code": 500, "message": se}}
                    elif isinstance(se, dict):
                        payload = se
                    else:
                        payload = {"error": {"code": 500, "message": str(se)}}
                    self.wfile.write(
                        ("data: %s\n\n" % json.dumps(payload, ensure_ascii=False)).encode("utf-8"))
                # 思考段（可选）：先吐 reasoning_content，再吐正文。
                if outer.reasoning:
                    for ch in outer.reasoning:
                        chunk = {"id": "c", "object": "chat.completion.chunk",
                                 "created": int(time.time()), "model": outer.model,
                                 "choices": [{"index": 0, "delta": {"reasoning_content": ch},
                                              "finish_reason": None}]}
                        self.wfile.write(
                            ("data: %s\n\n" % json.dumps(chunk, ensure_ascii=False)).encode("utf-8"))
                        if outer.delay_per_chunk:
                            time.sleep(outer.delay_per_chunk)
                reply = outer._reply_for(idx)
                if isinstance(reply, dict):
                    # 字典形态：{"tool_calls":[...]} ⇒ 原生 tool_calls；{"text":...} ⇒ 正文。
                    if reply.get("tool_calls"):
                        outer._emit_tool_calls(self.wfile, reply["tool_calls"])
                    else:
                        for ch in (reply.get("text") or ""):
                            chunk = {"id": "c", "object": "chat.completion.chunk",
                                     "created": int(time.time()), "model": outer.model,
                                     "choices": [{"index": 0, "delta": {"content": ch},
                                                  "finish_reason": None}]}
                            self.wfile.write(
                                ("data: %s\n\n" % json.dumps(chunk, ensure_ascii=False)).encode("utf-8"))
                            if outer.delay_per_chunk:
                                time.sleep(outer.delay_per_chunk)
                else:
                    for ch in reply:
                        chunk = {"id": "c", "object": "chat.completion.chunk",
                                 "created": int(time.time()), "model": outer.model,
                                 "choices": [{"index": 0, "delta": {"content": ch},
                                              "finish_reason": None}]}
                        self.wfile.write(
                            ("data: %s\n\n" % json.dumps(chunk, ensure_ascii=False)).encode("utf-8"))
                        if outer.delay_per_chunk:
                            time.sleep(outer.delay_per_chunk)
                if outer.usage:
                    # usage 段：choices 是**空数组**（OpenAI 的真实形态）。
                    chunk = {"id": "c", "object": "chat.completion.chunk",
                             "created": int(time.time()), "model": outer.model,
                             "choices": [], "usage": outer.usage}
                    self.wfile.write(
                        ("data: %s\n\n" % json.dumps(chunk, ensure_ascii=False)).encode("utf-8"))
                if outer.finish_reason:
                    # 结束原因段：choices 非空、delta 为空、finish_reason 有值（真实形态）。
                    # 🔴 允许按请求序号给不同值（列表）—— 同一轮里要切「正常 / 被截断」两种行为。
                    fr = outer.finish_reason
                    if isinstance(fr, (list, tuple)):
                        fr = fr[min(idx, len(fr) - 1)] if fr else None
                    if fr:
                        chunk = {"id": "c", "object": "chat.completion.chunk",
                                 "created": int(time.time()), "model": outer.model,
                                 "choices": [{"index": 0, "delta": {},
                                              "finish_reason": fr}]}
                        self.wfile.write(
                            ("data: %s\n\n" % json.dumps(chunk, ensure_ascii=False)).encode("utf-8"))
                self.wfile.write(b"data: [DONE]\n\n")
                self.wfile.flush()

        self._httpd = ThreadingHTTPServer(("127.0.0.1", self.port), Handler)
        self._thread = threading.Thread(target=self._httpd.serve_forever, daemon=True)
        self._thread.start()
        return self

    def stop(self):
        if self._httpd is not None:
            try:
                self._httpd.shutdown()
                self._httpd.server_close()
            except Exception:
                pass
            self._httpd = None


def seed_models(reg_path, provider, model, port):
    """把 mock provider/endpoint/model 种进沙箱 registry.db（app 起来之前写好）。"""
    con = sqlite3.connect(reg_path)
    try:
        cur = con.cursor()
        now = int(time.time() * 1000)
        cur.execute("UPDATE models SET is_default=0")
        cur.execute(
            "INSERT INTO providers (name, display_name, icon, api_type, base_url, api_key,"
            " api_format, status, sort_order, extra, created_at, updated_at)"
            " VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
            (provider, provider, "", "openai",
             "http://127.0.0.1:%d/v1/" % port, "mock-key", "chat_completions", 1, 999, "{}", now, now))
        pid = cur.lastrowid
        cur.execute(
            "INSERT INTO api_endpoints (provider_id, path, label, api_type, is_default,"
            " status, sort_order) VALUES (?,?,?,?,?,?,?)",
            (pid, "/chat/completions", "Chat Completions", "openai", 1, 1, 0))
        cur.execute(
            "INSERT INTO models (provider_id, model_id, display_name, model_type, is_default,"
            " status, context_window, max_output, pricing, extra, sort_order, created_at,"
            " updated_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)",
            (pid, model, model, "text", 1, 1, MOCK_CONTEXT_WINDOW, 2048, "{}", "{}", 999, now, now))
        con.commit()
    finally:
        con.close()

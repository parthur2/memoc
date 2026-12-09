# -*- coding: utf-8 -*-
"""verify_chat_template_kwargs.py —— 「模型级思考控制」链路的**端到端**闸门。

🔴 **为什么必须有这个闸门**：
   2026-10-28 真 LLM 验收发现：`chat_template_kwargs`（memoc 侧唯一能控制
   reasoning 模型思考强度的开关）**在 CLI / Bootstrap 这条装配路径上根本没生效** ——
   `registry_bootstrap.cpp` 的 `ModelPick` 没这个字段、`applyModel_` 没灌 `ctx.llm`。
   后果：Qwen3 这类模板默认 `reasoning_effort=xhigh` 的模型
   ⇒ 一次请求烧几千 token 思考（实测 39.4 秒，内部上下文压缩更是 253 秒）
   ⇒ 在 16384 ctx 的服务端上直接顶爆上下文 ⇒ 表现为「模型什么都没干」。

   这个缺口**光看代码看不出来**（解析链 6 处都写对了，断点在最后一公里），
   必须**抓真实请求体**才能证伪。

🔴 **闸门怎么判**：
   起一个旁路代理（把请求体落盘）⇒ 让 memoc 真发一条请求 ⇒ 断言请求体里
   ① 有 `chat_template_kwargs`
   ② 值里 `enable_thinking` = false
   ③ 响应里 `reasoning_content` 为空（服务端真的跳过了思考）
   ④ 端到端耗时在合理范围（没在烧思考）

跑法：python test/scripts/verify_chat_template_kwargs.py
🔴 **上游端点跟随真 LLM 配置**（默认 MiMo 远端，见 llm_endpoint.py）：
   本地 llama.cpp 时设 MEMOC_TEST_LLM_BASE=http://127.0.0.1:8091/v1 即可切回去。

🔴 **2026-10-28 修掉的两处问题**（本闸门此前只对本地 llama.cpp 成立）：
   ① 上游**硬编码** 127.0.0.1:8091 ⇒ 本地 llama-server 停用后必然 K1 红灯，
      而 K5 却**假绿**（一个响应都没拿到时 `not any([])` 为真 ⇒ 照样 PASS）。
   ② 判据缺「确实拿到了响应」这一层 ⇒ 空响应与真·跳过思考无法区分。
   现在上游可配，并显式区分「拿到响应」/「响应里有非空正文」。
"""
import json
import re
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import http.server
import socketserver

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sub_agent_e2e_lib import EXE, Checker, sys_out  # noqa: E402
import verify_sub_agent_real_llm as R  # noqa: E402

PROBE_PORT = 18077
# 🔴 上游 = 真 LLM 端点（模块导入时 R 已按 llm_endpoint.py 解析好）。
#    MiMo 远端 = https://token-plan-cn.xiaomimimo.com/v1；本地 llama.cpp = http://127.0.0.1:8091/v1。
UPSTREAM_BASE = R.REAL_LLM_BASE


def upstream_url(path):
    """把转发路径拼到真 LLM 上游上。

    🔴 **版本段去重**：上游 base 已含 `/v1`，而 memoc 发过来的 path 也含 `/v1`
       ⇒ 直接拼会变成 `/v1/v1/chat/completions` ⇒ 上游 404。
    """
    up = UPSTREAM_BASE.rstrip("/")
    p = path
    if up.endswith("/v1") and p.startswith("/v1/"):
        p = p[3:]
    return up + p


def free_port(port):
    s = socket.socket()
    s.bind(("127.0.0.1", port))
    s.close()


class BodyProbe(http.server.BaseHTTPRequestHandler):
    """把 memoc 发来的请求体记下来，再转发给真 llama.cpp（响应体也记下来）。"""

    protocol_version = "HTTP/1.1"
    bodies = []
    responses = []
    statuses = []
    lock = threading.Lock()

    def log_message(self, *a):
        pass

    def _proxy(self, method):
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n) if n else b""
        try:
            body = json.loads(raw.decode("utf-8")) if raw else {}
        except Exception:
            body = {}
        with BodyProbe.lock:
            BodyProbe.bodies.append(body)
        url = upstream_url(self.path)
        req = urllib_request(url, raw, method, self.headers)
        try:
            code, data, ctype = req
        except Exception as e:
            # 🔴 上游连不上时**明确回 502**，不要让 handler 抛栈：
            #    抛栈会让 memoc 收到一个被截断的响应 ⇒ 错误语义变得不可判。
            code, data, ctype = 502, json.dumps(
                {"error": {"message": "relay cannot reach upstream: %s" % e}}).encode(), "application/json"
        with BodyProbe.lock:
            BodyProbe.responses.append(data)
            BodyProbe.statuses.append(code)
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_POST(self):
        self._proxy("POST")

    def do_GET(self):
        self._proxy("GET")


def urllib_request(url, raw, method, headers):
    import urllib.request
    req = urllib.request.Request(url, data=raw or None, method=method)
    for k in ("Content-Type", "Accept", "Authorization"):
        v = headers.get(k)
        if v:
            req.add_header(k, v)
    # 🔴 memoc 应当自带 Authorization（registry 里种了 api_key）；
    #    万一没带，用配置里的 key 兜底（否则远端会 401，而 401 是**永久**错误
    #    ⇒ 不重试 ⇒ 表现为「模型什么都没干」）。
    if not headers.get("Authorization") and R.REAL_LLM_KEY:
        req.add_header("Authorization", "Bearer " + R.REAL_LLM_KEY)
    # 🔴 直连（与 memoc 的自研 socket 层同口径：不走 CONNECT 代理）。
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    with opener.open(req, timeout=600) as r:
        return r.getcode(), r.read(), r.headers.get("Content-Type", "application/json")


def start_probe():
    socketserver.ThreadingTCPServer.allow_reuse_address = True
    srv = socketserver.ThreadingTCPServer(("127.0.0.1", PROBE_PORT), BodyProbe)
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    return srv


def main():
    c = Checker()
    sys_out("== 探测真 LLM ==")
    model = R.probe_llm()
    if not model:
        sys_out("  真 LLM 不可用（%s）⇒ 跳过本闸门" % R.REAL_LLM_BASE)
        return 0
    sys_out("  真 LLM 可用: %s" % model)
    sys_out("  上游（旁路代理转发目标）: %s" % UPSTREAM_BASE)

    free_port(PROBE_PORT)
    srv = start_probe()
    base = tempfile.mkdtemp(prefix="memoc_kw_")
    try:
        proj = os.path.join(base, "proj")
        storage = os.path.join(base, "storage")
        os.makedirs(proj)
        os.makedirs(storage)
        env = os.environ.copy()
        env["MEMOC_STORAGE_ROOT"] = storage
        subprocess.run([EXE, "--storage", storage, "--cfg-list"], cwd=storage, env=env,
                       capture_output=True, text=True, encoding="utf-8",
                       errors="replace", timeout=120)
        reg = os.path.join(storage, "registry.db")
        # 指向旁路代理 ⇒ 请求体被抓得到。
        # 🔴 模型用**配置指定的**那个（probe_llm 已保证不取 /models 列表第一个）；
        #    ctx 同理跟着配置走（MiMo = 131072，本地 llama = 16384）。
        ctx = int(os.environ.get("MEMOC_TEST_LLM_CTX", "0") or 0) or 16384
        R.seed_real_registry(reg, "http://127.0.0.1:%d/v1" % PROBE_PORT,
                             R.REAL_LLM_MODEL, ctx)
        env["MEMOC_LOGS_ROOT"] = os.path.join(storage, "logs")

        sys_out("== 发一条真实请求（抓请求体）==")
        t0 = time.time()
        res = subprocess.run([EXE, "--storage", storage, "--content", "请只回答：你好"],
                             cwd=proj, env=env, capture_output=True, text=True,
                             encoding="utf-8", errors="replace", timeout=300)
        elapsed = time.time() - t0
        sys_out("  耗时 %.1fs rc=%s" % (elapsed, res.returncode))

        c.check(res.returncode == 0, "K1 CLI 正常退出",
                "rc=%s err=%s" % (res.returncode, (res.stderr or "")[-300:]))

        bodies = list(BodyProbe.bodies)
        c.check(len(bodies) >= 1, "K2 代理抓到了请求体", "n=%d" % len(bodies))
        if not bodies:
            return c.report()

        body = bodies[0]
        c.check("chat_template_kwargs" in body,
                "K3 请求体带 chat_template_kwargs（Bootstrap 装配链没断）",
                "body keys=%s" % sorted(body.keys()))
        kw = body.get("chat_template_kwargs") or {}
        c.check(kw.get("enable_thinking") is False,
                "K4 chat_template_kwargs.enable_thinking=false（关掉思考）",
                "chat_template_kwargs=%s" % json.dumps(kw, ensure_ascii=False))

        resp_all = b"".join(BodyProbe.responses)
        statuses = list(BodyProbe.statuses)

        # 🔴 **前置层：确实拿到了响应**。
        #    原来的 K5 是 `not any(非空 reasoning_content)` ⇒ **一个响应都没拿到时
        #    也是真**（空列表 ⇒ not any([]) == True）⇒ 假绿。
        #    所以先判「拿到过 200 且响应体非空」，后面的推理判据才有意义。
        c.check(bool(statuses) and any(s == 200 for s in statuses) and bool(resp_all),
                "K0 上游确实回了一个成功响应（避免后续判据假绿）",
                "statuses=%s resp_bytes=%d" % (statuses, len(resp_all)))

        # 🔴 **直接判据**：服务端真的跳过了思考 ⇒ 响应流里**没有非空的 reasoning_content**。
        #    （原来用「耗时 < 30 秒」当判据是**间接且脆弱**的：耗时受服务端负载 /
        #      prompt 预填充 / 槽位竞争影响 ⇒ 实测同一份代码 4.1 秒 ~ 64.3 秒都出现过
        #      ⇒ 假红。而「响应里有没有 reasoning_content」是服务端行为的直接证据。）
        reasoning = re.findall(rb'"reasoning_content"\s*:\s*"([^"]*)"', resp_all)
        c.check(not any(x.strip() for x in reasoning),
                "K5 服务端真的跳过了思考（响应流里没有非空的 reasoning_content）",
                "reasoning_content 片段: %s" % [x[:40] for x in reasoning[:3]])
        # 辅助判据：没卡死（不再用 30 秒这种脆弱阈值）。
        c.check(elapsed < 180.0,
                "K5b 端到端耗时没卡死（辅助判据；真判据是 K5 的 reasoning_content）",
                "elapsed=%.1fs" % elapsed)

        # 🔴 **区分力补充**：响应里必须有**非空正文**。
        #    否则「压根没拿到响应」和「拿到了但正文为空」在 K5 面前长得一样。
        contents = [x for x in re.findall(rb'"content"\s*:\s*"([^"]*)"', resp_all) if x.strip()]
        c.check(bool(contents),
                "K5c 响应里有非空正文（证明真的答了，而不是空响应）",
                "content 片段数=%d 样例=%s" % (len(contents),
                                            [x[:30].decode("utf-8", "replace") for x in contents[:3]]))

        # 落库的轮次里 think 应当为空（内部机制 / 主会话都不该再有思考）。
        pdb = R.find_project_db(storage)
        if pdb:
            rows = R.q(pdb, "SELECT think FROM roundlist")
            thinks = [(r["think"] or "") for r in rows]
            c.check(all(not t.strip() for t in thinks),
                    "K6 落库轮次的 think 为空（服务端确实没吐 reasoning_content）",
                    str([len(t) for t in thinks]))
        return c.report()
    finally:
        try:
            srv.shutdown()
        except Exception:
            pass
        shutil.rmtree(base, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(1 if main() else 0)

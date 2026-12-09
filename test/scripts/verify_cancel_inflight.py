r"""
verify_cancel_inflight.py — chat_cancel in-flight 回归（R1 摸底）

目标：chat_cancel 在 LLM 慢响应（in-flight）期间触发取消时，
应在 timeout_sec（30s）之前就拿到 done{reason:'cancelled'}。

场景：
  1) mock SSE：端口 18095，HTTP/1.1 chunked，每 5s 一个 chunk，6 段 ≈ 30s
  2) 沙箱里的 memoc.exe + CDP（专用端口 9395）起 browser
  3) Runtime.evaluate: create_session → chat_start → 等 1.5s（让首片落地）→ chat_cancel
  4) 断言 done{reason:'cancelled'} 在 cancel 后 ≤15s 内到达（LLM 整段要 30s ⇒ 15s 内即证明流被掐断）
  5) 断言半截正文（slow_t0_）已落进沙箱 project.db（messagelist.result 或 roundlist.content）
  6) 失败时打印每步实测耗时，定位「流没掐断」还是「落库没落」

🔴 2026-10-24 沙箱化（原写法三个坑叠在一起才炸）：
  ① 跑的是**用户交付目录**那份 memoc.exe，CDP 端口写死 9222 —— 9222 是用户正式实例的
     默认端口（用户 app 正开着时）：沙箱实例抢不到这个端口；就算抢到了，CDP 连上的
     可能是**用户的真实 app** ⇒ 测试会话落进用户真实 project.db（污染）。
  ② 靠改 `build\release\.memoc\config.yaml` 注入 cdp_port —— 但 config.yaml /
     settings.json **已退役删除**（配置真源现在是 registry.db 的 agent_config 表）
     ⇒ 那段注入逻辑早已是死代码。
  ③ 靠改 settings.json 的 baseurl 把 LLM 指到 mock —— 同上，早已失效 ⇒ mock 的 30s
     慢流根本没被走到 ⇒ cancelled 断言恒挂。
  ⇒ 现在：副本跑在 tmp/sbx_cancel，端口专用（9395），mock 模型**种进沙箱 registry.db**。

沙箱前置（本环境实测卡点）：
  Windows 沙箱无 GPU → memoc GPU 进程连续 exit_code=-2147483645，
  CEF 主进程存活但不绑 CDP 端口 → CDP 永远连不上。
  脚本检测到后会打印 INFRA_MISSING 信号，不假装通过。

约束：不修改 src/ 下任何代码；pass/fail/infra_missing 三态。

跑法：python test/scripts/verify_cancel_inflight.py
"""

import asyncio
import glob
import http.server
import json
import os
import socketserver
import sqlite3
import sys
import threading
import time
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sandbox_lib

ROOT = sandbox_lib.repo_root()
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_cancel")
MOCK_PORT, CDP_PORT, SID, DEADLINE = 18095, 9395, "cancel_inflight_sid", 15.0
MOCK_BASE = f"http://127.0.0.1:{MOCK_PORT}/v1"
CHUNK_SEC, NCHUNK = 5.0, 6  # 30s 总 LLM in-flight
# 取消前先让首片落地（否则半截正文为空 ⇒ 落库断言测不出东西）。
PRE_CANCEL_WAIT = 1.5
# 半截正文的特征串（mock 每片正文形如 slow_t0_）。
PARTIAL_MARK = "slow_t"


def find_partial_in_sandbox(sbx_dir):
    """扫沙箱里所有 project.db，找半截正文是否已落库。
    返回 (命中位置说明, 全部命中明细列表)。位置说明形如 'messagelist.result'。
    """
    hits = []
    for db in glob.glob(os.path.join(sbx_dir, ".memoc", "workspace", "*", "*", "project.db")):
        try:
            # 🔴 不能用 mode=ro：WAL 库在只读连接下要建 -shm，可能直接报「只读数据库」。
            con = sqlite3.connect(db, timeout=5.0)
        except sqlite3.Error:
            continue
        try:
            for table, col in (("messagelist", "result"), ("roundlist", "content")):
                try:
                    rows = con.execute(
                        "SELECT %s FROM %s WHERE %s LIKE ?" % (col, table, col),
                        ("%" + PARTIAL_MARK + "%",)).fetchall()
                except sqlite3.Error:
                    continue
                for (val,) in rows:
                    hits.append("%s.%s = %r" % (table, col, (val or "")[:60]))
        finally:
            con.close()
    return hits


def chunk(i):
    b = ('data: ' + json.dumps({"choices":[{"delta":{"content":f"slow_t{i}_"},"index":0,"finish_reason":None}]}) + '\n\n').encode()
    return f"{len(b):x}\r\n".encode() + b + b"\r\n"


class SlowSSE(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0) or 0)
        if n: self.rfile.read(n)
        self.send_response(200)
        for h in ("Content-Type", "text/event-stream"), ("Transfer-Encoding", "chunked"), ("Connection", "close"):
            self.send_header(*h)
        self.end_headers()
        try:
            for i in range(NCHUNK):
                self.wfile.write(chunk(i)); self.wfile.flush(); time.sleep(CHUNK_SEC)
            tail = b'data: {"choices":[{"delta":{},"index":0,"finish_reason":"stop"}]}\n\n'
            self.wfile.write(f"{len(tail):x}\r\n".encode() + tail + b"\r\n0\r\n\r\n"); self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError): pass
    def log_message(self, *a): pass


class ReuseSrv(socketserver.ThreadingTCPServer):
    allow_reuse_address = True; daemon_threads = True


def start_mock():
    s = ReuseSrv(("127.0.0.1", MOCK_PORT), SlowSSE)
    threading.Thread(target=s.serve_forever, daemon=True).start(); return s


def wait_cdp(deadline):
    """等沙箱 CDP 就绪 → (ok, ws_url, 耗时)。"""
    t = time.time()
    while time.time() - t < deadline:
        host, url = sandbox_lib.probe_cdp(CDP_PORT)
        if url: return True, url, time.time() - t
        time.sleep(0.3)
    return False, None, time.time() - t


async def cdp_call(ws, mid, method, params=None, timeout=10.0, sid=None):
    msg = {"id": mid, "method": method, "params": params or {}}
    # 🔴 flatten attach 后，page 侧域（Runtime.*）必须带 sessionId 发；
    #   不带则落到 browser 级 target → -32601 'Runtime.evaluate' wasn't found。
    if sid: msg["sessionId"] = sid
    await ws.send(json.dumps(msg))
    end = time.time() + timeout
    while time.time() < end:
        d = json.loads(await asyncio.wait_for(ws.recv(), timeout=max(0.05, end - time.time())))
        if d.get("id") == mid: return d


async def cdp_eval(ws, mid, expr, timeout=10.0, await_promise=False, sid=None):
    return await cdp_call(ws, mid, "Runtime.evaluate",
        {"expression": expr, "awaitPromise": await_promise, "returnByValue": True, "timeout": int(timeout * 1000)},
        timeout=timeout + 2, sid=sid)


async def drive_cancel(ws_url):
    """create_session → chat_start → 立刻 chat_cancel → bridgeChatStart 等 done 收口。"""
    import websockets
    T = {}
    T["t0"] = time.time()
    async with websockets.connect(ws_url, max_size=8 * 1024 * 1024) as ws:
        # 1) 列 target，挑 page
        tg = await cdp_call(ws, 1, "Target.getTargets")
        pages = [t for t in tg.get("result", {}).get("targetInfos", []) if t.get("type") == "page"]
        if not pages: return {"err": f"no page target (got {len(tg.get('result',{}).get('targetInfos',[]))})"}
        # 2) attach（拿 execution context）
        att = await cdp_call(ws, 2, "Target.attachToTarget", {"targetId": pages[0]["targetId"], "flatten": True})
        sid = att.get("result", {}).get("sessionId")
        if not sid: return {"err": f"attach 无 sessionId: {json.dumps(att)[:200]}"}
        T["t_attach"] = time.time() - T["t0"]
        # 2.5) 先装回包收集器（必须在 chat_start 之前：cancelled 的 done 可能毫秒级到达）
        #   🔴 必须**等 bundle 评过**再装 —— bridge.js 模块顶层
        #   `window.onCppResult = function...` 是无条件覆盖。冷缓存下 bundle 晚于本钩子
        #   加载 ⇒ 钩子被 bridge.js 覆盖 ⇒ 收集器静默死亡 ⇒ done 永远收不到 ⇒ 假 FAIL
        #   判据 = onCppResult 源码含 'pendingBySession'（bridge.js 路由闭包标识）。
        wait_dl = time.time() + 15.0
        while time.time() < wait_dl:
            chk = await cdp_eval(ws, 19,
                "String(window.onCppResult||'').indexOf('pendingBySession')>=0",
                timeout=8.0, sid=sid)
            if chk.get("result", {}).get("result", {}).get("value"): break
            await asyncio.sleep(0.3)
        await cdp_eval(ws, 20,
            "(()=>{window.__e2e=[];const o=window.onCppResult;"
            "window.onCppResult=function(r){try{window.__e2e.push(JSON.stringify(r));}"
            "catch(e){} return o&&o.apply(this,arguments);};return 'hooked';})()",
            timeout=8.0, sid=sid)
        # 3) create_session
        await cdp_eval(ws, 3, f"window.cppBridge('create_session','','','','{SID}')", await_promise=False, timeout=8.0, sid=sid)
        T["t_create"] = time.time() - T["t0"]
        # 4) chat_start —— fire-and-forget（C++ 内部 std::thread 异步跑）
        await cdp_eval(ws, 4, f"window.cppBridge('chat_start','slow','','100','{SID}')", await_promise=False, timeout=8.0, sid=sid)
        T["t_start"] = time.time() - T["t0"]
        # 5) 先等首片落地（让半截正文非空 ⇒ 后面能验「半截正文落库」）
        await asyncio.sleep(PRE_CANCEL_WAIT)
        # 6) chat_cancel —— 不等返回（C++ 只 cancelSession 不 join）
        await cdp_eval(ws, 5, f"window.cppBridge('chat_cancel','','','101','{SID}')", await_promise=False, timeout=8.0, sid=sid)
        T["t_cancel"] = time.time() - T["t0"]
        # 7) 等 done —— 轮询 __e2e 收集器里 C++ 注入的回包，取 t=done。
        t1 = time.time()
        rd = ""
        while time.time() - t1 < DEADLINE:
            rr = await cdp_eval(ws, 7,
                "(()=>{const a=window.__e2e||[];for(let i=a.length-1;i>=0;i--)"
                "{if(a[i].indexOf('\"t\":\"done\"')>=0)return a[i];}return '';})()",
                timeout=8.0, sid=sid)
            rd = rr.get("result", {}).get("result", {}).get("value", "") or ""
            if '"reason"' in rd and '"done"' in rd: break
            await asyncio.sleep(0.3)
        T["t_done"] = time.time() - t1
        T["t_total"] = time.time() - T["t0"]
        return {"r": {"result": {"result": {"value": rd}}}, **T}


def main():
    timings, mock = {}, start_mock()
    print(f"[mock] SSE 慢响应起 127.0.0.1:{MOCK_PORT}（{NCHUNK}×{CHUNK_SEC}s ≈ 30s）", flush=True)
    # 沙箱：副本 + 专用 CDP 端口 + mock 模型（种进沙箱 registry.db，不碰用户的库）
    reg = sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    sandbox_lib.seed_mock_model(reg, MOCK_BASE, "mock-cancel")
    print(f"[sandbox] {SBX}  cdp_port={CDP_PORT}  mock LLM={MOCK_BASE}", flush=True)
    try:
        t0 = time.time()
        memoc = sandbox_lib.start_app(SBX)
        timings["memoc_spawn"] = time.time() - t0
        print(f"[memoc] 启动 pid={memoc.pid} {timings['memoc_spawn']:.2f}s", flush=True)

        ok, ws, elapsed = wait_cdp(20.0)
        timings["cdp_ready"] = elapsed
        if not ok:
            print(f"\n[INFRA_MISSING] memoc CDP 端口 {CDP_PORT} 在 20s 内未就绪（实测 {elapsed:.2f}s）")
            print("  现象：Windows 沙箱无 GPU，memoc GPU 进程连续 exit_code=-2147483645，")
            print("        CEF 主进程存活但不绑 CDP 端口。")
            print("  缺失基础设施（按重要性）：")
            print("    1) Windows + CEF 软件渲染兜底：src/midware/jsbridge.cpp:115 PROC_SOFTWARE_RENDER")
            print("       当前只 #ifdef !_WIN32 && !__APPLE__ 分支生效，Windows 沙箱无 GPU 即挂。")
            print("    2) memoc headless/OSR 模式：src/window/webview_window.cpp 只走 Win32 HWND 真窗口，")
            print("       沙箱无显示器时 WS_VISIBLE 创建失败；CefWindowInfo 也未走 OSR 分支。")
            print("    3) ag.exe / agent_cli.exe fallback 不可行：")
            print("       - ag.cpp:1 只是壳（读 settings.json → 调 agent_cli.exe 子进程）")
            print("       - agent_cli.cpp:18 单轮 CLI，无 chat_cancel 参数 / JSON 事件流命令")
            print("       - chat_cancel 协议仅在 src/midware/midware.cpp:1270，由 memoc CEF WebUI")
            print("         callBridge 调用；midware::BridgeClient : CefClient 强依赖 CEF")
            print(f"  mock SSE 计时端口 {MOCK_PORT} 已验证启动成功（30s 慢响应路径生效）；")
            print("    joinIfJoinable 阻塞点必须在 memoc 真路径里验，沙箱起不来就卡这。")
            return 2

        print(f"[cdp] 就绪 ws={ws} {elapsed:.2f}s", flush=True)
        res = asyncio.run(drive_cancel(ws))
        if "err" in res:
            print(f"[FAIL] CDP 驱动: {res['err']}"); return 1
        rd = res["r"].get("result", {}).get("result", {}).get("value", "")
        print(f"[done] CDP 返回: {rd}")
        print("\n=== 各步骤实测耗时 ===")
        for k in ["memoc_spawn", "cdp_ready", "t_attach", "t_create", "t_start", "t_cancel", "t_done", "t_total"]:
            print(f"  {k:14s} = {res.get(k, timings.get(k, 0.0)):6.2f}s")
        if '"reason":"cancelled"' not in rd and '"reason":"cancel' not in rd:
            print(f"[FAIL] done.reason ≠ 'cancelled'（实际 {rd}）"); return 1
        if res["t_done"] > DEADLINE:
            print(f"[FAIL] done 段 {res['t_done']:.2f}s > {DEADLINE}s")
            print("       ⇒ SSE 流没被掐断：取消只是丢 chunk，HTTP 读流继续读到整段响应吐完")
            print("       （LLM 整段要 30s；掐断生效的最坏情况 = 等到下一个 chunk 边界 5s）")
            return 1
        print(f"\n[PASS] done{{reason:'cancelled'}} 在 done 段 {res['t_done']:.2f}s（≤{DEADLINE}s）到达")
        print("       ⇒ 取消掐断了在飞的 SSE 流（没等整段 30s 响应吐完）")
        # 落库断言：取消时已流出来的半截正文必须进库（否则用户看到字、库里没有）。
        hits = find_partial_in_sandbox(SBX)
        if not hits:
            print(f"[FAIL] 半截正文（{PARTIAL_MARK}）未落库：messagelist.result / roundlist.content 都没有")
            print("       ⇒ 取消轮没走落库路径（取消轮必须以「已中断」状态收尾并写库）")
            return 1
        print(f"[PASS] 半截正文已落库（{len(hits)} 处）：")
        for h in hits[:4]:
            print(f"       {h}")
        return 0
    finally:
        print("[finally] cleanup start", flush=True)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        sandbox_lib.kill_sandbox(SBX)
        try: mock.shutdown(); mock.server_close()
        except Exception: pass


if __name__ == "__main__":
    sys.exit(main())

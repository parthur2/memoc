"""
verify_history_persist.py — F1 历史落盘回归（SQLite 落盘版本）

现在断言什么（全部从库/日志读，不猜）：
  A. 一轮真实对话后，project.db 的 messagelist 出现一行且 **message(用户原文) 与 result(助手正文) 都非空**
     （当前 schema：**一行 = 一轮**，读取时拆成 user+assistant 两条 ⇒ 同一轮天然成立）；
  B. conversationlist 行存在且 config JSON 里的 state / cwd / agent_name 已写；
     destroy_session 后 config.state 变 'closed'。
  C. destroy 之后再 create_session 同一个 sid：messagelist **仍在**（destroy 只标 closed，
     「硬删除」是 delete_session 的语义，两者不得混淆）；且 conversationId 不变。
  D. 退役证明：沙箱 workspace 下**没有**被新建 history*.jsonl（写路径已退役，只保留读/导入）。
  E. `cef_app.log` 有 `create_session 接库`（证明 createSession 真的走了 session_store::attach）。

🔴 2026-10-24 沙箱化 + 换 schema（原写法四个坑叠在一起才炸）：
  ① 跑的是**用户交付目录**那份 memoc.exe，CDP 端口写死 9222 —— 9222 是用户正式实例的默认
     端口（用户 app 正开着时）：沙箱抢不到这个端口；就算抢到了，CDP 连上的可能是**用户的
     真实 app** ⇒ 测试会话落进用户真实 project.db（污染）。
  ② 靠改 `build\release\.memoc\config.yaml` 注入 cdp_port —— config.yaml / settings.json
     **已退役删除**（配置真源现在是 registry.db 的 agent_config 表）⇒ 注入早是死代码。
  ③ 靠改 settings.json 的 baseurl 把 LLM 指到 mock —— 同上，早已失效 ⇒ mock 根本没被走到。
  ④ 查的表是**旧 storage** 的 `sessions` / `messages` —— 旧 storage 2026-10-19 已删
     （现表是 conversationlist / messagelist，state 等字段进了 conversationlist.config JSON）
     ⇒ 断言全部恒不成立。
⇒ 现在：副本跑在 tmp/sbx_histpersist，端口专用（9394），mock 模型**种进沙箱 registry.db**，
  查询改当前 schema。

三态：PASS(0) / FAIL(1) / INFRA_MISSING(2)。
  INFRA_MISSING 的成因：Windows 沙箱无 GPU 时 memoc 的 GPU 进程连续 exit_code=-2147483645，
  CEF 主进程存活但不绑 CDP 端口。脚本检测到会打印 INFRA_MISSING，不假装通过。

约束：不修改 src/ 下任何代码。
跑法：python test/scripts/verify_history_persist.py
"""
import asyncio
import glob
import json
import os
import sqlite3
import sys
import time
import http.server
import socketserver
import threading   # D63：本地快速 mock LLM（见 start_mock）

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sandbox_lib

ROOT = sandbox_lib.repo_root()
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_histpersist")
CDP_PORT = 9394          # 专用端口：避开 9222（用户正式实例）与其它沙箱闸门
# 🔴 每次运行用唯一 sid：固定 sid 会让「messagelist 已有 user+assistant」在重跑时立即成立 ⇒ 假 PASS。
SID = "hist_persist_" + time.strftime("%H%M%S")
# ⚠️ 任务必须**轻**：过重的任务会走多轮 agentic 工具循环 ⇒ 脚本在超时后继续往下断言、
#    吐出误导性 FAIL（真实原因是「这一轮根本没跑完」，不是那些断言写的毛病）。当前用一句话任务。
USER_TEXT = "1+1等于几？只回答一个数字。"
# 🔴 当前 schema 的 project.db 位置：<exeDir>\.memoc\workspace\<wsId>\<pid>\project.db
STORAGE_ROOT = os.path.join(SBX, ".memoc", "workspace")
# 退役的 jsonl 写路径：现在只保留「读/一次性导入」，不应再被新建。
RETIRED_GLOB = os.path.join(SBX, "workspace", "**", "history*.jsonl")
CEF_LOG = os.path.join(SBX, "cef_app.log")
DEADLINE_DONE = 420.0

# ---- D63：本地快速 mock LLM ----
# 本机默认 LLM 端点离线时，一轮 420s 都收不了口 ⇒ 脚本误报方向是「落库」。测试改为把
# 默认模型指到本进程起的 mock：单 chunk + finish_reason=stop ⇒ 一轮 <1s 完成，落库断言照常有效
# （本测试断言的是 SQLite 落库/destroy/历史保留，不依赖真实 LLM 内容）。
MOCK_PORT = 18096
MOCK_BASE = f"http://127.0.0.1:{MOCK_PORT}/v1"
_mock_srv = None


class _FastSSE(http.server.BaseHTTPRequestHandler):
    """OpenAI 兼容 chat/completions：立即回一个完整 SSE 流（单轮即 stop）。"""

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0) or 0)
        if n:
            self.rfile.read(n)
        self.send_response(200)
        for h, v in (("Content-Type", "text/event-stream"), ("Transfer-Encoding", "chunked"), ("Connection", "close")):
            self.send_header(h, v)
        self.end_headers()
        try:
            chunk = ('data: ' + json.dumps({"choices": [{"delta": {"content": "2"},
                                                         "index": 0, "finish_reason": None}]}) + '\n\n').encode()
            self.wfile.write(f"{len(chunk):x}\r\n".encode() + chunk + b"\r\n")
            tail = b'data: {"choices":[{"delta":{},"index":0,"finish_reason":"stop"}]}\n\n'
            self.wfile.write(f"{len(tail):x}\r\n".encode() + tail + b"\r\n0\r\n\r\n")
            self.wfile.flush()
        except Exception:
            pass

    def log_message(self, *a):
        pass


class _ReuseSrv(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


def start_mock():
    global _mock_srv
    _mock_srv = _ReuseSrv(("127.0.0.1", MOCK_PORT), _FastSSE)
    threading.Thread(target=_mock_srv.serve_forever, daemon=True).start()
    log(f"[mock] 快速 LLM 起 127.0.0.1:{MOCK_PORT}（单轮即 stop）")


def stop_mock():
    global _mock_srv
    if _mock_srv:
        try:
            _mock_srv.shutdown(); _mock_srv.server_close()
        except Exception:
            pass
        _mock_srv = None


def log(*a):
    print(*a, flush=True)


def wait_cdp(deadline):
    t0 = time.time()
    while time.time() - t0 < deadline:
        host, url = sandbox_lib.probe_cdp(CDP_PORT)
        if url:
            return True, url, time.time() - t0
        time.sleep(0.3)
    return False, None, time.time() - t0


def find_conv(sid):
    """遍历沙箱 project.db，找含该会话 uuid 的库 → (库路径, conversationlist.id)。"""
    for db in glob.glob(os.path.join(STORAGE_ROOT, "*", "*", "project.db")):
        try:
            con = sqlite3.connect(db)
            r = con.execute("SELECT conv_id FROM conversationlist WHERE conversationId=?",
                            (sid,)).fetchall()
            con.close()
            if r:
                return db, r[0][0]
        except Exception:
            continue
    return None, None


def conv_config(db, cid):
    """读 conversationlist.config JSON（state / cwd / agent_name / mcp_status / window_id 都在里面）。"""
    try:
        con = sqlite3.connect(db)
        row = con.execute("SELECT config FROM conversationlist WHERE conv_id=?", (cid,)).fetchone()
        con.close()
        if not row:
            return {}
        try:
            return json.loads(row[0] or "{}")
        except Exception:
            return {}
    except Exception:
        return {}


def dump_db_state(db, cid, tag):
    """读会话行 + 该会话的消息行 → (会话行, 消息行列表)。"""
    con = sqlite3.connect(db)
    s = con.execute("SELECT conv_id, project_id, conversationId, title, config FROM conversationlist "
                    "WHERE conv_id=?", (cid,)).fetchone()
    # 🔴 当前 schema：**一行 = 一轮**（message 列 = 用户原文，result 列 = 助手正文）。
    m = con.execute("SELECT msg_id, message, result, runstatus FROM messagelist "
                    "WHERE conv_id=? ORDER BY msg_id", (cid,)).fetchall()
    con.close()
    log(f"[{tag}] conversationlist={s}")
    log(f"[{tag}] messagelist({len(m)})=  {m}")
    return s, m


async def _recv_until(ws, mid, timeout=15.0):
    """读到 id == mid 的响应为止；中间的**事件**（无 id，如 flatten 模式下的
    Target.attachedToTarget）与别的响应一律跳过。

    🔴 这是本脚本踩过的最贵的坑：早先的实现直接 `att = json.loads(await ws.recv())`，
    而 flatten 模式下 recv 先返回的是 **Target.attachedToTarget 事件** ⇒
    `att["result"]["sessionId"]` 取到 None ⇒ 之后的 `Runtime.evaluate` 打到了**浏览器层**
    而不是页面上下文 ⇒ JS 静默没执行。因为又不读回结果，脚本还以为成功，
    于是断言在「destroy_session 从没到达 C++」的前提下继续跑，吐出一条
    「destroy 后 state 仍是 active」的**假 FAIL**（cef_app.log 里连一条 js_bridge cmd=destroy_session 都没有）。
    """
    end = time.time() + timeout
    while time.time() < end:
        try:
            d = json.loads(await asyncio.wait_for(ws.recv(),
                                                 timeout=max(0.05, end - time.time())))
        except Exception:
            return None
        if d.get("id") == mid:
            return d
    return None


async def _ev(ws, mid, expr, sid=None, timeout=15.0):
    """发一条 Runtime.evaluate 并按 id 收响应；返回响应 dict（含可能的 exceptionDetails）。"""
    m = {"id": mid, "method": "Runtime.evaluate",
         "params": {"expression": expr, "returnByValue": True}}
    if sid:
        m["sessionId"] = sid
    await ws.send(json.dumps(m))
    return await _recv_until(ws, mid, timeout)


async def _attach_page(ws):
    """连到页面 target 并返回 flatten 用的 sessionId（None = 没有 page target）。"""
    await ws.send(json.dumps({"id": 1, "method": "Target.getTargets", "params": {}}))
    tg = await _recv_until(ws, 1)
    pages = [t for t in (tg or {}).get("result", {}).get("targetInfos", [])
             if t.get("type") == "page"]
    if not pages:
        return None
    await ws.send(json.dumps({"id": 2, "method": "Target.attachToTarget",
                              "params": {"targetId": pages[0]["targetId"], "flatten": True}}))
    att = await _recv_until(ws, 2)
    return (att or {}).get("result", {}).get("sessionId")


def _check_eval(r, what):
    """校验一条 evaluate 真的执行了（而不是「发出去了就算」）。返回 True/False。"""
    if not r:
        log(f"[cdp] {what}: 没有收到 evaluate 响应")
        return False
    res = r.get("result") or {}
    if res.get("exceptionDetails"):
        log(f"[cdp] {what}: JS 抛异常 -> {res['exceptionDetails'].get('text')}")
        return False
    log(f"[cdp] {what}: ok (value={res.get('result', {}).get('value')!r})")
    return True


async def drive(ws_url):
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        s = await _attach_page(ws)
        if not s:
            log("[cdp] 没有 page target，无法驱动")
            return False
        # 前置：确认注入的桥真在（不然 evaluate 会抛 "cppBridge is not a function"）
        if not _check_eval(await _ev(ws, 3, "typeof window.cppBridge", sid=s), "typeof cppBridge"):
            return False
        if not _check_eval(await _ev(ws, 4, f"window.cppBridge('create_session','','','','{SID}')",
                                     sid=s), "create_session"):
            return False
        if not _check_eval(await _ev(ws, 5,
                                     f"window.cppBridge('chat_start',{json.dumps(USER_TEXT)},'','200','{SID}')",
                                     sid=s), "chat_start"):
            return False
        return True
    finally:
        await ws.close()


def eval_once(ws_url, expr, what="eval_once"):
    """连一次 CDP 发一条表达式，**并校验它真的执行了**。用于落库断言之后的 destroy / create 单发。"""

    async def go(url):
        import websockets
        ws = await websockets.connect(url, max_size=16 * 1024 * 1024, ping_interval=None)
        try:
            s = await _attach_page(ws)
            if not s:
                log(f"[cdp] {what}: 没有 page target")
                return False
            return _check_eval(await _ev(ws, 3, expr, sid=s), what)
        finally:
            await ws.close()

    return asyncio.run(go(ws_url))


def state_of(db, cid):
    """读会话生命周期态（config JSON 里的 state）；库不存在/行不存在 → None。"""
    return conv_config(db, cid).get("state")


def wait_state(db, cid, want, deadline):
    """轮询等会话生命周期态变成 want。返回 (是否达成, 实际值, 等了多久)。

    🔴 为什么必须轮询：destroy_session 的落库是**异步**的 ——
       `destroy_session` → `SessionRegistry::destroySession` → `TeardownEntry` →
       `BackgroundTeardown::enqueue` → **workerLoop 线程**里才 `session_store::markClosed`。
       固定 sleep(1.5) 之后立刻断言是个纯赛跑，会随机器负载时红时绿。
    """
    t0 = time.time()
    last = None
    while time.time() - t0 < deadline:
        last = state_of(db, cid)
        if last == want:
            return True, last, time.time() - t0
        time.sleep(0.5)
    return False, last, time.time() - t0


def main():
    fails = []
    warns = []
    log("=== verify_history_persist（当前 schema：conversationlist / messagelist）===")
    log(f"sandbox   = {SBX}")
    log(f"storage   = {STORAGE_ROOT}")
    log(f"cdp_port  = {CDP_PORT}")

    start_mock()
    reg = sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    sandbox_lib.seed_mock_model(reg, MOCK_BASE, "mock-histpersist")
    log(f"[sandbox] mock LLM={MOCK_BASE} 已种进沙箱 registry.db")
    # 前置不变量：本 sid 不得已在库里（唯一 sid 之后理论上不会命中；显式写出来防止将来被改回固定值）
    pre_db, _ = find_conv(SID)
    if pre_db:
        log(f"[FAIL] sid={SID} 已在 {pre_db} 里 —— 判据会假 PASS，拒绝运行")
        return 3
    memoc = sandbox_lib.start_app(SBX)
    log(f"[memoc] 启动 pid={memoc.pid}")
    ws_url = None
    try:
        ok, ws_url, elapsed = wait_cdp(25.0)
        if not ok:
            log(f"\n[INFRA_MISSING] memoc CDP 端口 {CDP_PORT} 在 25s 内未就绪（实测 {elapsed:.2f}s）")
            log("  成因：Windows 沙箱无 GPU ⇒ memoc 的 GPU 进程连续 exit=-2147483645，CEF 主进程存活但不绑 CDP 端口。")
            if memoc.poll() is not None:
                log(f"  memoc 已退出 code={memoc.returncode} (0x{memoc.returncode & 0xFFFFFFFF:08X})")
            return 2
        log(f"[cdp] 就绪 {elapsed:.2f}s")

        if not asyncio.run(drive(ws_url)):
            log("[FAIL] 没有 page target，无法驱动"); return 1

        # ---- 等一轮落库 ----
        t0 = time.time()
        db = None
        cid = None
        rows = []
        while time.time() - t0 < DEADLINE_DONE:
            db, cid = find_conv(SID)
            if db and cid:
                try:
                    con = sqlite3.connect(db)
                    rows = con.execute("SELECT msg_id, message, result, runstatus FROM messagelist "
                                       "WHERE conv_id=? ORDER BY msg_id", (cid,)).fetchall()
                    con.close()
                except Exception:
                    rows = []
                if any(r[2] and r[3] == 2 for r in rows):
                    break
            if memoc.poll() is not None:
                code = memoc.returncode
                log(f"[memoc] 已退出 code={code} (0x{code & 0xFFFFFFFF:08X})")
                if (code & 0xFFFFFFFF) == 0xC0000409:
                    log("[FAIL] 命中 0xC0000409 —— P0 崩溃复发")
                break
            time.sleep(3)

        if not db:
            log(f"[FAIL] 超时未找到含 conversationId={SID} 的 project.db")
            if memoc.poll() is None:
                log("  memoc 仍存活（未崩）—— 可能是 LLM 慢或落库没触发")
            return 1

        log(f"[db] {db}")
        sess, msgs = dump_db_state(db, cid, "assert-A")

        # 🔴 前提闸：一轮没跑完就**不许**往下断言。
        #    若超时后仍继续跑 destroy/C 段，会吐出 3 条把矛头指向
        #    destroy 与 schema 的 FAIL，而真实原因只是「这一轮根本没跑完」。
        #    **误导性失败比没失败更贵。**
        if not any(r[2] and r[3] == 2 for r in msgs):
            log(f"[FAIL] 一轮在 {DEADLINE_DONE:.0f}s 内没跑完（messagelist={msgs}）")
            log("  —— 先确认 LLM 端点在线 / 任务是否过重 / DEADLINE 是否够；这不是落库缺陷的行文。")
            log("  —— 断言 B/C（destroy→closed、历史保留）**未执行**，前提不成立。")
            return 1

        # ---- A. 一行 = 一轮：用户原文(message) 与 助手正文(result) 都非空，且已收口 ----
        if not any(r[1] for r in msgs):
            fails.append(f"messagelist 有行但用户原文为空：{msgs}")
        if not any(r[2] for r in msgs):
            fails.append(f"messagelist 有行但助手正文为空：{msgs}")
        if any(r[3] != 2 for r in msgs):
            fails.append(f"messagelist.runstatus 有非 2(完成) 的行：{msgs}")

        # ---- B. conversationlist 行 ----
        if not sess:
            fails.append("conversationlist 行不存在")
        else:
            row_id, pid_int, cid_text, title, cfg_json = sess
            cfg = conv_config(db, cid)
            if not cfg.get("cwd"):
                fails.append("conversationlist.config.cwd 为空")
            if cfg.get("agent_name") in (None, ""):
                warns.append("conversationlist.config.agent_name 为空（attach 未写入生效 agent yaml 名）")
            # 🔴 新 schema 的 state 口径：state 只由 setSessionState 写（config JSON），
            #    而 createSession（新建分支）**不写** state 键 ⇒ 新建的活会话 state 缺失。
            #    前端 sessionStatusMeta（webui/src/lib/projects/tables.js）只把 'closed' 单独
            #    判成「已关闭」，'active' 与缺失都落 idle ⇒ 两者表现等价。
            #    所以这里只硬断言「不得是 closed」，缺失/active 都算通过（缺失记 WARN）。
            if cfg.get("state") == "closed":
                fails.append(f"一轮结束后 config.state='closed'（新建的活会话不该是已关闭态）")
            elif cfg.get("state") not in (None, "", "active"):
                fails.append(f"一轮结束后 config.state={cfg.get('state')!r}（期望 'active' 或未设置）")
            else:
                warns.append(f"一轮结束后 config.state={cfg.get('state')!r}"
                             f"（新建会话不落 state 键；与 'active' 同义，前端均显示空闲）")
            log(f"[assert-B] id={row_id} project_id={pid_int} conversationId={cid_text!r} "
                f"state={cfg.get('state')!r} cwd={cfg.get('cwd')!r} "
                f"agent_name={cfg.get('agent_name')!r} mcp_status={cfg.get('mcp_status')!r}")

            # ---- C. destroy → closed；再 create → 历史仍在、conversationId 不变 ----
            #
            # 🔴 顺序纪律：destroy 与「再 create」之间**必须**等 state 真变成 'closed' 之后才继续。
            #    原因：`create_session` 走 attach 的「已存在」分支时会 `setSessionState(...,"active")`
            #    （session_store.cpp 的重开场景把 state 拨回 active）。若 destroy 后不等，
            #    再 create 又把 state 拨回 active，就会得到「destroy 后 state=active」这种
            #    **纯赛跑**的假 FAIL。
            #    另外 destroy 的落库本身是异步的（BackgroundTeardown 的 workerLoop 线程
            #    才调 markClosed），所以即使不 create，固定 sleep 之后断言也是赛跑。
            if not eval_once(ws_url, f"window.cppBridge('destroy_session','','','301','{SID}')",
                             "destroy_session"):
                fails.append("destroy_session 驱动失败")
            else:
                ok2, got, waited = wait_state(db, cid, "closed", 30.0)
                log(f"[assert-C1] destroy → state={got!r}（等了 {waited:.1f}s，期望 'closed'）")
                if not ok2:
                    fails.append(f"destroy 后 30s 内 state 仍是 {got!r}（期望 'closed'）"
                                 f" —— destroy_session → BackgroundTeardown 的异步落库链路没生效")
                msgs_after = dump_db_state(db, cid, "assert-C2")[1]
                if len(msgs_after) < len(msgs):
                    fails.append(f"destroy 后历史少了：{len(msgs_after)} 行（destroy 不得清历史）")

                # 再 create 同一个 sid：应复用同一行（conversationId 不变），且 state 回到 active
                if not eval_once(ws_url, f"window.cppBridge('create_session','','','','{SID}')",
                                 "create_session(rebuild)"):
                    fails.append("重建 create_session 驱动失败")
                else:
                    ok3, got3, waited3 = wait_state(db, cid, "active", 20.0)
                    log(f"[assert-C3] 重建后 state={got3!r}（等了 {waited3:.1f}s，期望 'active'）")
                    if not ok3:
                        fails.append(f"重建后 20s 内 state 仍是 {got3!r}（期望 'active'）")
                    sess3, msgs3 = dump_db_state(db, cid, "assert-C4")
                    if not sess3:
                        fails.append("重建后 conversationlist 行消失")
                    elif sess3[2] != cid_text:
                        fails.append(f"重建后 conversationId 变了：{cid_text} → {sess3[2]}（应复用同一行）")
                    if len(msgs3) < len(msgs):
                        fails.append(f"重建后历史少了：{len(msgs3)} 行（历史必须保留）")

        # ---- D. jsonl 退役证明（写路径已退役；只保留读/一次性导入）----
        jl = glob.glob(RETIRED_GLOB, recursive=True)
        if jl:
            fails.append(f"已退役的 history*.jsonl 竟然被新建了：{jl[:3]} —— 写路径没退役干净")
        else:
            log("[assert-D] 沙箱内未被新建 history*.jsonl ✓")

        # ---- E. createSession 真的走了 session_store::attach ----
        if os.path.exists(CEF_LOG):
            txt = open(CEF_LOG, "rb").read().decode("utf-8", "replace")
            if "create_session 接库" in txt:
                log("[assert-E] cef_app.log 含 'create_session 接库' ✓")
            else:
                fails.append("cef_app.log 无 'create_session 接库' marker（attach 可能没走）")
        else:
            fails.append("cef_app.log 不存在 —— 无法验证 attach")

    finally:
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        sandbox_lib.kill_sandbox(SBX)
        stop_mock()

    log("")
    if warns:
        log(f"[WARN] {len(warns)} 项（已知缺口，不计失败）：")
        for w in warns:
            log("   ! " + w)
    if fails:
        log(f"[FAIL] {len(fails)} 项：")
        for f in fails:
            log("   - " + f)
        return 1
    log("[PASS] messagelist 一行=user+assistant 同轮且已收口；conversationlist 行完整；"
        "destroy → closed 且历史保留；退役 jsonl 未新建；attach marker 命中")
    return 0


if __name__ == "__main__":
    sys.exit(main())

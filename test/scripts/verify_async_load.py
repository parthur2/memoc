#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_async_load.py —— 重读命令（切会话 / 切日志消息）不得阻塞主程序。

被测需求（用户 2026-11-13）：「切换对话记录、日志里面切换消息时后台 load 数据，
如果数据过多会卡住。后台 load 数据不能阻塞运行。可以延迟，但是不能卡主程序。」

根因：`BridgeClient::OnProcessMessageReceived` 跑在 **CEF UI 线程**上，
重读命令（load_session_tree / load_session_logs / load_session_msgdetail …）
在 UI 线程里同步做「DB 读 + JSON 拼装 + 回包投递」
⇒ 数据一多（实测真实库 roundlist.usermsg 共 5.6MB、单行最大 315KB），
   整个 UI 线程被占住 ⇒ 窗口无响应（用户口里的「卡住」）。

修法：重读命令走**后台读线程池**（src/midware/project/project_bridge_async.cpp），
DB 读与 JSON 拼装在后台线程做完，回包再 `CefPostTask(TID_UI, …)` 投回 UI 线程。

本闸门验三件事：
  A) 静态契约：重读命令确实走后台通道 + worker 受防崩护栏保护 + 回包投回 UI 线程；
  B) 真机绿：重读在途时，**轻命令的回包必须先于重读回包到达**
     （后到 = 它被排在重读后面 = UI 线程被堵 = 老实现的症状）；
  C) 真机红：把后台读通道关掉（环境变量 MEMOC_ASYNC_READ=0），
     **必须复现老症状** ⇒ 证明 B 段的判据真的抓得住「卡」，不是恒绿。

B 段的前置：build/release 已构建。没构建 ⇒ 退出码 2（跳过，不算失败）。

用法：python test/scripts/verify_async_load.py
"""
import asyncio
import glob
import json
import os
import sqlite3
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gui_long_cdp  # noqa: E402
import sandbox_lib  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "src")
WEBUI = os.path.join(ROOT, "webui", "src")
SBX = os.path.join(ROOT, "tmp", "sbx_async")
RELEASE = os.path.join(ROOT, "build", "release")
CDP_PORT = 9387          # 专用端口：避开 9222 与其它闸门
CID = "async-load-probe-conv"
BIG_ROUNDS = 40          # 造的轮数
BIG_USERSIZE = 250 * 1024    # 每轮 usermsg 字节（真实库单行最大 315KB）
LIGHT_CMD = "list_workspaces"   # 探针：不在重读白名单里 ⇒ 老实现下会排在重读后面
HEAVY_CMD = "load_session_tree"
LIGHT_BUDGET_MS = 400.0   # 重读在途时轻命令的延迟上限（绝对）
HEAVY_MIN_MS = 150.0      # 重读本身至少要这么久 ⇒ 否则样本不足以卡线程（判失败，不放水）
REQ_BASE = 900001         # reqId 起点（远离应用自己那条计数链，避免误 settle 它的 pending）
RED_ENV = {"MEMOC_ASYNC_READ": "0"}   # 关掉后台读通道 ⇒ 复现老同步行为

FAILS = []
CHECKS = [0]

# 重读命令白名单（后端 project_bridge_async.cpp 的 IsAsyncReadCmd 必须与这里一致）。
ASYNC_CMDS = [
    "list_projects", "list_sessions_db",
    "load_session_history", "load_session_logs", "load_session_tree",
    "load_session_subagents", "load_session_msgdetail", "load_session_tasksteps",
]


def log(*a):
    print(" ".join(str(x) for x in a), flush=True)


def check(name, ok, detail=""):
    CHECKS[0] += 1
    log("%s  %s%s" % ("PASS" if ok else "FAIL", name, ("  [" + detail + "]") if detail else ""))
    if not ok:
        FAILS.append(name)
    return ok


def read(path):
    try:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


# ==================== A 段：静态契约 ====================

def check_static():
    h = read(os.path.join(SRC, "midware", "project", "project_bridge_async.h"))
    cpp = read(os.path.join(SRC, "midware", "project", "project_bridge_async.cpp"))
    disp = read(os.path.join(SRC, "midware", "chat", "bridge_dispatch.cpp"))
    check("A1 后台读通道文件存在", bool(h) and bool(cpp),
          "project_bridge_async.h=%s cpp=%s" % (bool(h), bool(cpp)))
    missing = [c for c in ASYNC_CMDS if ('"%s"' % c) not in cpp]
    check("A2 重读命令白名单齐全", not missing, "缺 " + ",".join(missing) if missing else "8 条齐")
    check("A3 主分发器把重读命令交给后台通道",
          "DispatchAsyncRead" in disp and "IsAsyncReadCmd" in disp)
    check("A4 后台线程受防崩护栏保护（thread_guard::run）",
          "thread_guard::run" in cpp)
    check("A5 回包投回 UI 线程（CefPostTask TID_UI）",
          "CefPostTask(TID_UI" in cpp and "ExecResultTask" in cpp)
    js = read(os.path.join(WEBUI, "lib", "projects", "commands.js"))
    used = js.count("HEAVY_LOAD_TIMEOUT_MS")
    check("A6 前端给重读命令放宽超时", "HEAVY_LOAD_TIMEOUT_MS" in js and used >= 9,
          "出现 %d 次（1 处定义 + 8 条命令）" % used)
    check("A7 后台读通道留了自检开关（红/绿对照用）",
          "MEMOC_ASYNC_READ" in cpp, "MEMOC_ASYNC_READ=0 ⇒ 退回同步行为")


# ==================== B 段：真机 ====================

# 页面侧钩子：按 reqId 记「发送时刻」与「回包到达时刻」，**都用渲染进程自己的 performance.now()**。
# 🔴 为什么不用外部计时：CDP 往返有噪声，且**重读的大回包会把渲染进程堵住**
#    ⇒ 外部计时会把「探针自己被拖后」误当成「后端不卡」。
_JS_PREP = """(() => {
  window.__sent = {};
  window.__arr = {};
  if (!window.__origOnCppResult) window.__origOnCppResult = window.onCppResult;
  const orig = window.__origOnCppResult;
  window.onCppResult = function(res) {
    try {
      if (res && res.reqId != null) {
        window.__arr[res.reqId] = { t: performance.now(), ok: res.ok !== false,
                                    msg: String(res.msg || '').slice(0, 160) };
      }
    } catch (e) {}
    return orig && orig.apply(this, arguments);
  };
  window.__send = function(cmd, args, req) {
    window.__sent[req] = performance.now();
    window.cppBridge(cmd, JSON.stringify(args), '', String(req), '__global__');
  };
  return 'prepped';
})()"""

# 单发一条命令（建会话 / 取基线用）。
_JS_SEND_ONE = """(() => {
  window.__send(%(cmd)s, %(args)s, %(req)s);
  return 'sent';
})()"""

# 重读 + 轻命令**在同一次 evaluate 里发**：两条消息一起进浏览器进程的 IPC 队列（顺序固定）。
# 🔴 分两次 evaluate 会翻车：重读的大回包会把渲染进程堵住 ⇒ 第二次 evaluate 迟迟排不上
#    ⇒ 轻命令变成「重读之后才发出去」⇒ 量不到「它被排在重读后面」这个症状。
_JS_SEND_BOTH = """(() => {
  window.__send(%(heavy)s, %(hargs)s, %(hreq)s);
  window.__send(%(light)s, {}, %(lreq)s);
  return 'sent';
})()"""

_JS_READ = "(() => JSON.stringify({ sent: window.__sent || {}, arr: window.__arr || {} }))()"


async def read_timeline(cdp):
    """读回页面记下的时间线 → (sent: {reqId: 发送时刻}, arr: {reqId: {t, ok, msg}})。"""
    raw = await cdp.ev(_JS_READ)
    try:
        d = json.loads(raw)
    except (TypeError, ValueError):
        return {}, {}
    return d.get("sent") or {}, d.get("arr") or {}


async def bridge_call(cdp, cmd, payload, req_id, timeout=30.0):
    """发一条桥命令并等它的回包。返回 (ok, 回包摘要)。"""
    await cdp.ev(_JS_PREP)
    await cdp.ev(_JS_SEND_ONE % {"cmd": json.dumps(cmd),
                                 "args": json.dumps(payload, ensure_ascii=False),
                                 "req": req_id})
    deadline = time.time() + timeout
    while time.time() < deadline:
        _, arr = await read_timeline(cdp)
        if str(req_id) in arr:
            return True, arr[str(req_id)]
        await asyncio.sleep(0.3)
    return False, None


async def connect_page(port):
    """连上沙箱 app 的 page target → (ws, Cdp)；连不上返回 (None, None)。"""
    import urllib.request
    import websockets
    ok, _, why = sandbox_lib.wait_cdp(port, deadline=60.0)
    if not ok:
        log("[cdp] 没起来: %s" % why)
        return None, None
    data = json.loads(urllib.request.urlopen("http://127.0.0.1:%d/json/list" % port, timeout=5).read())
    pages = [t for t in data if t.get("type") == "page" and "devtools" not in (t.get("url") or "")]
    if not pages:
        log("[cdp] 没有 page target")
        return None, None
    ws = await websockets.connect(pages[0]["webSocketDebuggerUrl"],
                                  max_size=256 * 1024 * 1024, ping_interval=None)
    cdp = gui_long_cdp.Cdp(ws)
    await cdp.call("Runtime.enable")
    return ws, cdp


def seed_big_conversation(db_path):
    """往未指定项目库写一条「大」会话（roundlist.usermsg 撑大）→ conv_id。"""
    now = int(time.time() * 1000)
    blob = "上下文" * (BIG_USERSIZE // 3)
    con = sqlite3.connect(db_path, timeout=30)
    try:
        con.execute("PRAGMA busy_timeout=30000")
        row = con.execute("SELECT conv_id FROM conversationlist WHERE conversationId=?", (CID,)).fetchone()
        if not row:
            raise RuntimeError("conversationlist 里没有 %s（建会话那步没成功？）" % CID)
        conv_id = row[0]
        for i in range(BIG_ROUNDS):
            cur = con.execute(
                "INSERT INTO messagelist(project_id, model_id, agent_id, conv_id, message, summary,"
                " tasksteps, result_summary, result, createtime, lastupdate, runstatus,"
                " file_changes, usage_tokens, performtk)"
                " VALUES(0,'test-model',0,?,?,'','','',?,?,?,2,'[]',0,0)",
                (conv_id, "第 %d 条消息" % i, "结果 %d" % i, now, now))
            msg_id = cur.lastrowid
            con.execute(
                "INSERT INTO roundlist(project_id, conv_id, subid, msg_id, model_id,"
                " systemmsg, usermsg, think, content, toolcalls, section, createtime,"
                " lastupdate, usage_tokens, performtk)"
                " VALUES(0,?,0,?,'test-model','',?,?,?,'','',?,?,0,0)",
                (conv_id, msg_id, blob, "思考 %d" % i, "正文 %d" % i, now, now))
        con.commit()
        return conv_id
    finally:
        con.close()


def find_inbox_db():
    """沙箱里未指定项目库 <sbx>/.memoc/workspace/<ws>/0/project.db。"""
    hits = glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "0", "project.db"))
    return hits[0] if hits else None


async def phase_create_session():
    """第一段：起 app → 用桥建一条会话（让 app 造出 project.db 与表）→ 退出。"""
    proc = sandbox_lib.start_app(SBX)
    ws = cdp = None
    try:
        ws, cdp = await connect_page(CDP_PORT)
        if not cdp:
            return False
        ok, res = await bridge_call(cdp, "create_session_in_project",
                                    {"project_id": 0, "conversation_id": CID,
                                     "title": "异步读压测会话"},
                                    REQ_BASE + 1, timeout=40.0)
        detail = "reqId=%d %s" % (REQ_BASE + 1, (res or {}).get("msg", "")[:80])
        check("B0 建会话（app 自己造出 project.db）", ok, detail)
        return ok
    finally:
        if ws:
            await ws.close()
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)


async def measure_baseline(cdp):
    """单独发一条轻命令量基线往返（毫秒）；测不到返回 None。"""
    req = REQ_BASE + 30
    ok, _ = await bridge_call(cdp, LIGHT_CMD, {}, req, timeout=40.0)
    if not ok:
        return None
    sent, arr = await read_timeline(cdp)
    if str(req) not in sent or str(req) not in arr:
        return None
    return float(arr[str(req)]["t"]) - float(sent[str(req)])


async def probe_once(env_extra=None):
    """跑一轮探针：重读 + 轻命令同批发 ⇒ 量两者往返与到达顺序。返回测量字典。"""
    proc = sandbox_lib.start_app(SBX, extra_env=env_extra)
    ws = cdp = None
    try:
        ws, cdp = await connect_page(CDP_PORT)
        if not cdp:
            return {"ok": False, "why": "cdp 没起来"}
        base_ms = await measure_baseline(cdp)
        if base_ms is None:
            return {"ok": False, "why": "轻命令基线没回包"}
        heavy_req = REQ_BASE + 31
        light_req = REQ_BASE + 32
        await cdp.ev(_JS_PREP)
        await cdp.ev(_JS_SEND_BOTH % {
            "heavy": json.dumps(HEAVY_CMD),
            "hargs": json.dumps({"project_id": 0, "conversation_id": CID}),
            "hreq": heavy_req,
            "light": json.dumps(LIGHT_CMD),
            "lreq": light_req,
        })
        sent, arr = {}, {}
        deadline = time.time() + 40.0
        while time.time() < deadline:
            sent, arr = await read_timeline(cdp)
            if str(heavy_req) in arr and str(light_req) in arr:
                break
            await asyncio.sleep(0.3)
        if str(heavy_req) not in arr:
            return {"ok": False, "why": "重读命令没回包", "base_ms": base_ms}
        if str(light_req) not in arr:
            return {"ok": False, "why": "轻命令没回包", "base_ms": base_ms}
        heavy_t = float(arr[str(heavy_req)]["t"])
        light_t = float(arr[str(light_req)]["t"])
        return {
            "ok": True,
            "base_ms": base_ms,
            "heavy_ms": heavy_t - float(sent[str(heavy_req)]),
            "light_ms": light_t - float(sent[str(light_req)]),
            "light_first": light_t < heavy_t,
            "heavy_msg": str(arr[str(heavy_req)].get("msg", ""))[:80],
        }
    finally:
        if ws:
            await ws.close()
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)


async def phase_probe_green():
    """绿：后台读通道开着 ⇒ 轻命令不能被重读堵在后面。"""
    r = await probe_once()
    if not r.get("ok"):
        check("B1 轻命令基线可测", False, r.get("why", ""))
        return False
    check("B1 轻命令基线可测", True, "%.1f ms" % r["base_ms"])
    check("B2 重读命令有回包", True, r.get("heavy_msg", ""))
    check("B3 轻命令探针有回包", True, "与重读同批发出")
    log("  绿：重读 %.0f ms / 轻命令 %.0f ms（基线 %.0f ms）"
        % (r["heavy_ms"], r["light_ms"], r["base_ms"]))
    check("B4 重读确实够重（≥ %.0f ms 才谈得上堵线程）" % HEAVY_MIN_MS,
          r["heavy_ms"] >= HEAVY_MIN_MS, "实测 %.0f ms" % r["heavy_ms"])
    # 核心判据：轻命令的回包**必须先于**重读回包到达。
    # 后到 ⇒ 轻命令被排在重读后面 ⇒ UI 线程在处理重读时被占住（老实现的症状）。
    check("B5 轻命令先于重读回包到达（没被重读堵在后面）", r["light_first"],
          "轻 %.0f ms vs 重 %.0f ms" % (r["light_ms"], r["heavy_ms"]))
    budget = max(LIGHT_BUDGET_MS, r["base_ms"] * 3 + 100.0)
    check("B6 重读在途时轻命令延迟不爆（主程序没被堵）", r["light_ms"] <= budget,
          "%.0f ms ≤ 上限 %.0f ms" % (r["light_ms"], budget))
    return True


async def phase_probe_red():
    """红：关掉后台读通道 ⇒ 必须复现老症状（轻命令被排在重读后面）。"""
    r = await probe_once(RED_ENV)
    if not r.get("ok"):
        check("B7 红模式（关掉后台读）探针可测", False, r.get("why", ""))
        return False
    check("B7 红模式（关掉后台读）探针可测", True, "基线 %.1f ms" % r["base_ms"])
    log("  红：重读 %.0f ms / 轻命令 %.0f ms（基线 %.0f ms）"
        % (r["heavy_ms"], r["light_ms"], r["base_ms"]))
    check("B8 红模式复现老症状：轻命令被排在重读后面（探针抓得住『卡』）",
          not r["light_first"], "轻 %.0f ms vs 重 %.0f ms" % (r["light_ms"], r["heavy_ms"]))
    check("B9 红模式复现老症状：轻命令延迟明显大于基线",
          r["light_ms"] > r["base_ms"] * 3 + 100.0,
          "%.0f ms vs 基线 %.0f ms" % (r["light_ms"], r["base_ms"]))
    return True


def main():
    check_static()
    if not os.path.exists(os.path.join(RELEASE, "memoc.exe")):
        log("SKIP  真机段跳过：build/release/memoc.exe 不存在（先跑 scripts\\build.ps1 -Config Release）")
        print("===========")
        print("Total: %d/%d (静态段)" % (CHECKS[0] - len(FAILS), CHECKS[0]))
        return 1 if FAILS else 2
    sandbox_lib.kill_sandbox(SBX)
    sandbox_lib.make_sandbox(RELEASE, SBX, CDP_PORT)
    ok = asyncio.run(phase_create_session())
    if ok:
        db = find_inbox_db()
        if db:
            conv = seed_big_conversation(db)
            log("  已种大会话 conv_id=%s（%d 轮 × %d KB）" % (conv, BIG_ROUNDS, BIG_USERSIZE // 1024))
        else:
            log("  找不到未指定项目库 ⇒ 跳过播种")
            ok = False
    if ok:
        asyncio.run(phase_probe_green())
        asyncio.run(phase_probe_red())
    print("===========")
    print("Total: %d/%d (%d%%)" % (CHECKS[0] - len(FAILS), CHECKS[0],
                                  (CHECKS[0] * 100 // CHECKS[0]) if CHECKS[0] else 0))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())

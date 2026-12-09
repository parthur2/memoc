# -*- coding: utf-8 -*-
"""verify_cancel_latency.py —— 「点取消」到收口的**延迟**闸门（真 app + mock LLM）。

被测行为（用户现场 2026-11-03）：
  「点击取消后，等半天才处理中断提示。最��调用的子agent看起来还在激活状态。」

根因（取证：src/utils/support/http_client.cpp::readStreamLoop）：
  中断检查排在**阻塞 recv 之后** ⇒ 读流线程卡在 recv 里 ⇒ 取消要等到服务端**再发一行数据**
  才生效（模型在思考时可能几十秒不出 token ⇒ 点了取消半天没反应）。
  本轮把读流改成「短轮询等可读 + 每 200ms 查一次取消」⇒ 中断延迟 ≤ 200ms。

判定口径：
  A. 「模型长时间不出 token」时点取消 ⇒ **≤ CANCEL_BUDGET_SEC 秒**内会话回到 idle
     （修复前：要等 mock 的 SLOW_SEC 秒 ⇒ 必红）。
  B. 取消之后**还能正常再发一轮**（abort 没把流/会话搞坏）。
  C. 取消那一轮**不算失败**：落库的是**取消标记**（roundlist.error = 「用户中断本轮（本轮已取消）」
     + oplogs 的 [round.cancelled]），而不是失败信息（[round.failed]）。
     🔴 注意：**不是**「error 必须为空」—— 后端 emitCancelledRound 故意写了取消标记
        （round.cpp:220「取消轮收口：用户中断了这一轮 ⇒ 本轮不是失败，但已产生的内容必须落库」）
        ⇒ 判据是「标记是取消、不是失败」。

跑法：py -3 test/scripts/verify_cancel_latency.py
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 全程跑在 tmp/sbx_cancel_latency
      隔离沙箱里（build/release 的副本 + 专用 CDP 端口 9399 + 只杀沙箱实例）。
"""
import asyncio
import json
import os
import sqlite3
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mock_llm_lib  # noqa: E402
import sandbox_lib  # noqa: E402
from tasksteps_lib import _attach, _eval, bad, infra, log, ok  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_cancel_latency")
# 🔴 绝不能用 9222（用户正式实例的默认 CDP 端口）⇒ 沙箱一律用专用端口。
#    9403 = 本闸门独占（9399 已被 verify_llm_fail_queue / verify_orphan_cards_ui 占，
#    9400/9401/9402 分给 round_error / completion_signal / round_guard）⇒ 别撞车。
CDP_PORT = 9403

CID = "cancel-latency-test-1"
# mock 的慢响应：第一次请求睡这么久且**不出任何 token**（= 模型在思考）。
SLOW_SEC = 30.0
# 取消后允许的收口延迟上限（秒）。读流改成 200ms 轮询 ⇒ 实际应 < 2s；
# 留 8s 余量给沙箱启动抖动与事件投递。
CANCEL_BUDGET_SEC = 8.0
REPLY = "这一轮的助手正文。\n<resultsummary>已经做完了。</resultsummary>"

_SEND_JS = """(() => {
    window.__probe = null;
    if (!window.__origOnCppResult) window.__origOnCppResult = window.onCppResult;
    const orig = window.__origOnCppResult;
    window.onCppResult = function(res) {
      if (res && String(res.reqId) === '%(req)d') { window.__probe = res; }
      return orig.apply(this, arguments);
    };
    const payload = JSON.stringify(%(args)s);
    window.cppBridge('%(cmd)s', payload, '', '%(req)d', '%(sid)s');
    return 'sent';
})()"""
_POLL_JS = "(() => { const p = window.__probe; return p ? JSON.stringify(p) : null; })()"
_RESTORE_JS = "window.onCppResult = window.__origOnCppResult; 'restored'"

_req_seq = [300]


def next_req():
    _req_seq[0] += 1
    return _req_seq[0]


async def bridge_call(ws, sid, cmd, args=None, req=None, timeout=15.0, global_=False):
    """经 CDP 调一个桥命令 → 回包 dict（失败返回 None）。args 传 dict（本函数负责序列化）。

    🔴 **通道**：项目桥命令（create_session_in_project）走第 5 参 `'__global__'` 哨兵；
      session 通道的命令（chat_status / chat_cancel）走第 5 参 = 会话 sid
      —— 后端按 sid 查 SessionEntry ⇒ 传错就 "session not found"，状态永远读不到。
    🔴 **args 必须序列化成 JSON 串再进原生桥**：原生 `cppBridge(cmd, args, …)` 第 2 参
      取的是 string 类型；塞对象进去 C++ 侧 GetString(2) 拿到空串 ⇒ 参数全丢。
    """
    req = next_req() if req is None else req
    payload_args = json.dumps(args if args is not None else {}, ensure_ascii=False)
    target = "__global__" if global_ else CID
    js = _SEND_JS % {"req": req, "cmd": cmd, "args": payload_args, "sid": target}
    v, e = await _eval(ws, sid, js, req)
    if v is None:
        log("[cdp] %s 发送失败: %s" % (cmd, e))
        return None
    deadline = time.time() + timeout
    while time.time() < deadline:
        await asyncio.sleep(0.2)
        raw, e2 = await _eval(ws, sid, _POLL_JS, req + 100000)
        if e2 is None and raw:
            await _eval(ws, sid, _RESTORE_JS, req + 200000)
            try:
                return json.loads(raw)
            except Exception as ex:  # noqa: BLE001
                log("[cdp] 回包 JSON 解析失败: %s raw=%r" % (ex, raw[:200]))
                return None
    await _eval(ws, sid, _RESTORE_JS, req + 200000)
    log("[cdp] %s 超时（%.0fs 无回包）" % (cmd, timeout))
    return None


def find_project_db():
    """沙箱里未指定项目库 <sbx>/.memoc/workspace/<ws>/0/project.db（glob 取第一个）。"""
    import glob
    hits = glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "0", "project.db"))
    return hits[0] if hits else None


def conv_id_of(db_path, cid):
    """会话 TEXT id → 库里的会话行号（找不到返回 -1）。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        row = con.execute("SELECT conv_id FROM conversationlist WHERE conversationId=?", (cid,)).fetchone()
        return row[0] if row else -1
    finally:
        con.close()


def round_errors(db_path, conv):
    """本会话各轮的 error 列（空串 = 没写错误）。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return con.execute("SELECT round_id, error FROM roundlist WHERE conv_id=? ORDER BY round_id",
                           (conv,)).fetchall()
    finally:
        con.close()


def oplog_errors(db_path, conv):
    """本会话 oplogs 里的 error 行正文（[模块] 原因=… 中断=… :: 原文）。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return [r[0] for r in con.execute(
            "SELECT content FROM oplogs WHERE conv_id=? AND logtype='error' ORDER BY oplog_id",
            (conv,)).fetchall()]
    finally:
        con.close()


async def wait_until(fn, timeout=90.0, step=0.5):
    """轮询直到 fn() 返回真值（或超时返回 None）—— 不靠固定 sleep。"""
    deadline = time.time() + timeout
    while time.time() < deadline:
        v = fn()
        if v:
            return v
        await asyncio.sleep(step)
    return None


async def wait_idle(ws, sid, timeout=60.0):
    """等会话回到 idle（返回 True/False）。"""
    deadline = time.time() + timeout
    while time.time() < deadline:
        res = await bridge_call(ws, sid, "chat_status", timeout=5.0)
        if res and res.get("status") == "idle":
            return True
        await asyncio.sleep(0.5)
    return False


async def setup_session(ws, sid):
    """建会话：库行（create_session_in_project）+ 运行时会话（create_session）。"""
    res = await bridge_call(ws, sid, "create_session_in_project",
                            {"project_id": 0, "conversation_id": CID, "title": "中断延迟测试"},
                            req=101, global_=True)
    if not res or res.get("ok") is False:
        log("[setup] create_session_in_project 回包: %r" % (res,))
        return None, None
    await _eval(ws, sid, "window.cppBridge('create_session','','','102','%s')" % CID, 103)
    await asyncio.sleep(2)
    db = find_project_db()
    if not db:
        return None, None
    return db, conv_id_of(db, CID)


async def send_round(ws, sid, text, req):
    """chat_start 跑一轮（extra = 空 JSON 对象）。"""
    await _eval(ws, sid, "window.cppBridge('chat_start','%s','{}','%d','%s')"
                % (text, req, CID), req + 1)


async def run(ws_url, mock):
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            infra("cdp_attach", "没有 page target")
            return
        db, conv = await setup_session(ws, sid)
        if not db or conv <= 0:
            infra("create_session", "建会话失败（库行或运行时会话没建起来）")
            return
        ok("create_session", "建出会话 %s（convId=%d）" % (CID, conv))

        # ---- ① 模型不出 token 时点取消 ⇒ 收口延迟要小 ----
        await send_round(ws, sid, "慢轮：模型在思考", req=130)
        # 等 mock 真的收到请求（否则取消时还没发出去，测的不是读流路径）。
        got = await wait_until(lambda: len(mock.requests) >= 1, timeout=30.0)
        if not got:
            infra("llm_request", "mock 没收到 LLM 请求（30s 内）")
            return
        ok("llm_request", "mock 已收到请求（此刻它正睡 %.0fs 不出 token）" % SLOW_SEC)
        await asyncio.sleep(1.0)
        t0 = time.time()
        cres = await bridge_call(ws, sid, "chat_cancel", timeout=10.0)
        if not cres or cres.get("ok") is False:
            infra("chat_cancel", "chat_cancel 回包失败: %r" % (cres,))
            return
        ok("chat_cancel", "已发出 chat_cancel（后端回了 ok）")
        idle = await wait_idle(ws, sid, timeout=SLOW_SEC + 10.0)
        cost = time.time() - t0
        if not idle:
            bad("cancel_latency", "取消后 %.1fs 会话仍未回到 idle（上限 %.1fs）" % (cost, CANCEL_BUDGET_SEC))
            return
        if cost <= CANCEL_BUDGET_SEC:
            ok("cancel_latency", "取消后 %.2fs 收口（上限 %.1fs）⇒ 不再等模型吐下一个 token"
               % (cost, CANCEL_BUDGET_SEC))
        else:
            bad("cancel_latency", "取消后 %.1fs 才收口（上限 %.1fs）⇒ 仍在等下一行数据"
                % (cost, CANCEL_BUDGET_SEC))
            return

        # ---- ② 取消那一轮**不算失败**（落的是取消标记，不是失败信息）----
        marks = [e for _, e in round_errors(db, conv) if (e or "").strip()]
        if len(marks) == 1 and "中断" in marks[0] and "失败" not in marks[0]:
            ok("cancel_not_failed", "被取消那轮落的是取消标记（roundlist.error=%r）⇒ 不是失败"
               % marks[0])
        else:
            bad("cancel_not_failed", "被取消那轮的落库标记不对（期望唯一一个取消标记）: %r" % (marks,))
        opl = oplog_errors(db, conv)
        if any("[round.cancelled]" in c for c in opl) and not any("[round.failed]" in c for c in opl):
            ok("cancel_not_failed_oplog", "oplogs 里是 round.cancelled（没有 round.failed）⇒ 收口不是失败")
        else:
            bad("cancel_not_failed_oplog", "oplogs 的错误标记不对: %r" % (opl,))

        # ---- ③ 取消之后还能正常再发一轮（abort 没把流/会话搞坏）----
        mock.delay_fn = None
        mock.reset_requests()
        await send_round(ws, sid, "取消之后的正常轮", req=150)
        got2 = await wait_until(lambda: len(mock.requests) >= 1, timeout=30.0)
        if not got2:
            infra("after_cancel_request", "取消后 mock 没收到新请求")
            return
        idle2 = await wait_idle(ws, sid, timeout=60.0)
        if idle2:
            ok("after_cancel", "取消之后还能正常跑完一轮（会话没坏）")
        else:
            bad("after_cancel", "取消之后再发一轮跑不完（会话坏了）")
    finally:
        await ws.close()


def main():
    log("=== verify_cancel_latency（点取消 → 收口的延迟：模型不出 token 时也要快）===")
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        log("[FAIL] build/release/memoc.exe 不存在 —— 先跑 scripts/build.ps1 -Config Release")
        return 1
    # 第一次请求睡 SLOW_SEC 且不出 token ⇒ 复现「模型在思考，取消不生效」。
    mock = mock_llm_lib.MockLlm(REPLY, delay_fn=lambda idx, reqs: SLOW_SEC if idx == 0 else 0.0)
    mock.start()
    try:
        reg = sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
        sandbox_lib.seed_mock_model(reg, mock.base_url, "mock-model")
        proc = sandbox_lib.start_app(SBX)
        ok_app, ws_url, why = sandbox_lib.wait_cdp(CDP_PORT, 60, proc)
        if not ok_app:
            infra("cdp_ready", why)
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
            return 2
        log("[sandbox] app 就绪：%s" % why)
        try:
            asyncio.run(run(ws_url, mock))
        except Exception as ex:  # noqa: BLE001
            infra("run", "异常: %s" % ex)
        finally:
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
    finally:
        mock.stop()
    from tasksteps_lib import FAIL, INFRA, PASS
    log("===========")
    log("Total: %d/%d" % (PASS, PASS + FAIL))
    if INFRA:
        log("INFRA_MISSING: %d" % INFRA)
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())

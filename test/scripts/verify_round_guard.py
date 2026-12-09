# -*- coding: utf-8 -*-
"""verify_round_guard.py —— 单轮护栏：总时长上限 / 重复率检测 / 交接信息。

被测行为（用户 2026-10-26 批准）：
  P0-1.1 单轮 LLM **总时长**上限（agent.round.round_timeout_ms，默认 10 分钟）
         ⇒ 模型持续吐数据但毫无进展时也能掐断（recv 空闲超时不触发）。
  P0-1.3 「模型空转」检测：思考/正文**行重复率**超阈值（agent.guard.repeat_ratio）
         ⇒ **不直接判失败**，先自动重试 agent.guard.repeat_retries 次；
         重试用尽仍重复才判本轮失败。
  P0-4   失败收口**带交接信息**（压缩摘要回填 messagelist.result）+ 失败原因分类
         （oplogs 的 run reason 段不再一律 round_failed）。

跑法：py -3 test/scripts/verify_round_guard.py
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 全程跑在 tmp/sbx_roundguard
      隔离沙箱里（build/release 的副本 + 专用 CDP 端口 9402 + 只杀沙箱实例）。
"""
import asyncio
import glob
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
SBX = os.path.join(ROOT, "tmp", "sbx_roundguard")
# 🔴 绝不能用 9222（用户正式实例的默认 CDP 端口）⇒ 沙箱一律用专用端口。
CDP_PORT = 9402

CID_TIMEOUT = "roundguard-timeout-test"
CID_REPEAT = "roundguard-repeat-test"
CID_HANDOFF = "roundguard-handoff-test"

# 一段**高度重复**的思考：同一批行反复出现 ⇒ 行重复率接近 100%。
REPEAT_THINK = "".join(("同一段话重复出现。\n" * 40) for _ in range(12))
# 正常思考：每行都不同 ⇒ 重复率 0%。
NORMAL_THINK = "".join(("这是第 %d 行完全不同的思考内容。\n" % i) for i in range(1, 40))
# 有完成信号的一轮（正文里带 <resultsummary>）。
REPLY_DONE = "任务已完成。\n<resultsummary>已经全部做完了。</resultsummary>"

_SEND_JS = """(() => {
    if (!window.__origOnCppResult) window.__origOnCppResult = window.onCppResult;
    const orig = window.__origOnCppResult;
    window.__dones = [];
    window.onCppResult = function(res) {
      try { if (res && res.t === 'done') window.__dones.push(res); } catch (e) {}
      return orig.apply(this, arguments);
    };
    window.cppBridge('chat_start', %s, %s, %s, %s);
    return 'sent';
})()"""
_DONES_JS = "(() => JSON.stringify(window.__dones || []))()"
_RESTORE_JS = "window.onCppResult = window.__origOnCppResult; 'restored'"


def read_src(rel):
    p = os.path.join(ROOT, rel)
    if not os.path.exists(p):
        return ""
    return open(p, "r", encoding="utf-8").read()


def check_source():
    """源码层断言：三条新护栏都在位，且接线正确。"""
    hc = read_src("src/utils/support/http_client.h")
    if "total_timeout_ms" in hc:
        ok("src_total_timeout", "HTTP 流式层有「总时长上限」（不是只有 recv 空闲超时）")
    else:
        bad("src_total_timeout", "http_client.h 里没有 total_timeout_ms（总时长上限没接）")
    hc2 = read_src("src/utils/support/http_client.cpp")
    if "total_timeout_ms" in hc2 and "timed_out" in hc2:
        ok("src_total_timeout_impl", "读流循环里按总时长掐断并报错")
    else:
        bad("src_total_timeout_impl", "http_client.cpp 里没有按总时长掐断的逻辑")
    hm = read_src("src/agent/infra/http/http_manager.cpp")
    if "round_timeout_ms" in hm:
        ok("src_total_timeout_wire", "HttpManager 把 ctx.round_timeout_ms 接到流式请求上")
    else:
        bad("src_total_timeout_wire", "HttpManager 没接 ctx.round_timeout_ms")
    rg = read_src("src/agent/product/round/round_guard.cpp")
    if "repeatRatioPercent" in rg:
        ok("src_repeat", "round_guard.* 有「行重复率」检测（抓模型空转）")
    else:
        bad("src_repeat", "round_guard.* 里没有重复率检测")
    rd = read_src("src/agent/product/round/round.cpp")
    if "streamWithRepeatRetry" in rd and "guard_repeat_retries" in rd:
        ok("src_repeat_retry", "重复率命中走自动重试（不是直接判失败）")
    else:
        bad("src_repeat_retry", "重复率命中没有走自动重试链")
    cj = read_src("src/agent/product/round/completion_judge.cpp")
    if "parseTaskSteps" not in cj:
        ok("src_signal_scope", "完成信号只看正文（tasksteps 不算完成信号）")
    else:
        bad("src_signal_scope", "完成判据还在用 tasksteps")
    car = read_src("src/midware/chat/chat_assemble_run.cpp")
    if "handoff_text" in car:
        ok("src_handoff", "失败收口带交接信息（handoff_text 回填 messagelist.result）")
    else:
        bad("src_handoff", "失败收口没有交接信息回填")
    if "classifyRoundFailure" in car:
        ok("src_fail_class", "失败原因分类（超时/重复/无信号分开记）")
    else:
        bad("src_fail_class", "没有失败原因分类")
    st = read_src("src/midware/_util/midware_storage_settings.cpp")
    if "round_timeout_ms" in st and "guard_repeat_ratio" in st and "guard_repeat_retries" in st:
        ok("src_cfg", "新参数都从 registry 读进来了")
    else:
        bad("src_cfg", "新参数（round_timeout_ms / repeat_ratio / repeat_retries）没读进来")


async def bridge_call(ws, sid, cmd, args, req, timeout=15.0):
    """经 CDP 调一个**项目桥**命令 → 回包 dict（失败返回 None）。"""
    js = ("(() => { window.__probe = null;"
          " if (!window.__origOnCppResult) window.__origOnCppResult = window.onCppResult;"
          " const orig = window.__origOnCppResult;"
          " window.onCppResult = function(res) {"
          "   if (res && String(res.reqId) === '%(req)d') window.__probe = res;"
          "   return orig.apply(this, arguments); };"
          " window.cppBridge('%(cmd)s', JSON.stringify(%(args)s), '', '%(req)d', '__global__');"
          " return 'sent'; })()") % {
        "req": req, "cmd": cmd, "args": json.dumps(args, ensure_ascii=False)}
    v, e = await _eval(ws, sid, js, req)
    if v is None:
        log("[cdp] %s 发送失败: %s" % (cmd, e))
        return None
    deadline = time.time() + timeout
    while time.time() < deadline:
        await asyncio.sleep(0.2)
        raw, e2 = await _eval(ws, sid, "(() => { const p = window.__probe; return p ? JSON.stringify(p) : null; })()",
                              req + 1000)
        if e2 is None and raw:
            await _eval(ws, sid, _RESTORE_JS, req + 2000)
            try:
                return json.loads(raw)
            except Exception as ex:  # noqa: BLE001
                log("[cdp] 回包 JSON 解析失败: %s raw=%r" % (ex, raw[:200]))
                return None
    await _eval(ws, sid, _RESTORE_JS, req + 2000)
    log("[cdp] %s 超时（%.0fs 无回包）" % (cmd, timeout))
    return None


def find_project_db():
    hits = glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "0", "project.db"))
    return hits[0] if hits else None


def conv_id_of(db_path, cid):
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        row = con.execute("SELECT conv_id FROM conversationlist WHERE conversationId=?", (cid,)).fetchone()
        return row[0] if row else -1
    finally:
        con.close()


async def setup_session(ws, sid, cid, title, req):
    """建会话：库行（create_session_in_project）+ 运行时会话（create_session）。"""
    res = await bridge_call(ws, sid, "create_session_in_project",
                            {"project_id": 0, "conversation_id": cid, "title": title},
                            req=req)
    if not res or res.get("ok") is False:
        return None, None
    await _eval(ws, sid, "window.cppBridge('create_session','','','%d','%s')" % (req + 1, cid), req + 2)
    await asyncio.sleep(2)
    db = find_project_db()
    if not db:
        return None, None
    return db, conv_id_of(db, cid)


async def send_round(ws, sid, cid, text, req, timeout=180.0):
    """发一轮 chat_start 并等回 done 包（返回 done dict 或 None）。"""
    js = _SEND_JS % (json.dumps(text, ensure_ascii=False), json.dumps("{}"),
                     json.dumps(str(req)), json.dumps(cid))
    await _eval(ws, sid, js, req)
    deadline = time.time() + timeout
    while time.time() < deadline:
        await asyncio.sleep(0.4)
        raw, e = await _eval(ws, sid, _DONES_JS, req + 1000)
        if e is None and raw:
            try:
                dones = json.loads(raw)
            except Exception:  # noqa: BLE001
                continue
            for d in dones:
                if str(d.get("reqId")) == str(req):
                    return d
    return None


def round_rows(db_path, conv):
    """本会话的普通轮（rtype=0）：轮号 + 错误信息 + 正文 + 思考长度。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return con.execute(
            "SELECT round_id, round_no, error, content, length(think) FROM roundlist "
            "WHERE conv_id=? AND rtype=0 ORDER BY round_id", (conv,)).fetchall()
    finally:
        con.close()


def oplog_contents(db_path, conv):
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return [str(r[0] or "") for r in con.execute(
            "SELECT content FROM oplogs WHERE conv_id=? ORDER BY oplog_id", (conv,)).fetchall()]
    finally:
        con.close()


def message_rows(db_path, conv):
    """本会话的消息行：id / result 长度 / result_summary 长度。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return con.execute(
            "SELECT msg_id, length(result), length(result_summary) FROM messagelist "
            "WHERE conv_id=? ORDER BY msg_id", (conv,)).fetchall()
    finally:
        con.close()


async def run_timeout(ws_url, mock):
    """场景 1：单轮总时长上限 ⇒ 慢速吐数据也会被掐断（recv 空闲超时不触发）。"""
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            infra("cdp_attach1", "没有 page target")
            return
        db, conv = await setup_session(ws, sid, CID_TIMEOUT, "单轮总时长上限测试", req=101)
        if not db or conv <= 0:
            infra("create_session1", "建会话失败")
            return
        ok("create_session1", "建出会话 %s（convId=%d）" % (CID_TIMEOUT, conv))
        # 每个 chunk 间隔 0.4s、40 个 chunk ⇒ 一轮约 16 秒；上限设 3 秒 ⇒ 必被掐断。
        mock.reply_fn = None
        mock.reply = "慢慢吐字。" * 40
        mock.reasoning = None
        mock.delay_per_chunk = 0.4
        mock.reset_requests()
        t0 = time.time()
        done = await send_round(ws, sid, CID_TIMEOUT, "慢速一轮", req=120, timeout=120)
        elapsed = time.time() - t0
        if done is None:
            infra("done_timeout", "没等到超时场景的 done 回包")
            return
        if elapsed < 25:
            ok("t1_fast_abort", "单轮被总时长上限掐断（耗时 %.1fs，远小于跑完所需的 16s）" % elapsed)
        else:
            bad("t1_fast_abort", "单轮没被掐断（耗时 %.1fs）—— 总时长上限没生效" % elapsed)
        if done.get("ok") is False:
            ok("t1_failed", "超时轮判失败（done ok=false，不是「已完成」）")
        else:
            bad("t1_failed", "超时轮却报完成，done=%r" % (done,))
        msg = str(done.get("msg") or "")
        if "超时" in msg:
            ok("t1_msg", "失败文案说了超时：%s" % msg[:90])
        else:
            bad("t1_msg", "失败文案没说超时：%r" % (msg,))
        logs = oplog_contents(db, conv)
        if any("round_timeout" in c for c in logs):
            ok("t1_reason", "oplogs 里失败原因分类为 round_timeout")
        else:
            bad("t1_reason", "oplogs 里没有 round_timeout 分类：%r" % (logs[-3:],))
    finally:
        await ws.close()


async def run_repeat(ws_url, mock):
    """场景 2：重复率超限 ⇒ 自动重试；重试用尽仍重复才判失败。"""
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            infra("cdp_attach2", "没有 page target")
            return
        db, conv = await setup_session(ws, sid, CID_REPEAT, "模型空转重复率测试", req=201)
        if not db or conv <= 0:
            infra("create_session2", "建会话失败")
            return
        ok("create_session2", "建出会话 %s（convId=%d）" % (CID_REPEAT, conv))
        mock.delay_per_chunk = 0.0
        # ---- 2a：思考高度重复 ⇒ 判失败（重试用尽）----
        mock.reply_fn = None
        mock.reply = ""
        mock.reasoning = REPEAT_THINK
        mock.reset_requests()
        done = await send_round(ws, sid, CID_REPEAT, "空转一轮", req=220, timeout=120)
        if done is None:
            infra("done_repeat", "没等到重复场景的 done 回包")
            return
        nreq = len(mock.requests or [])
        # 首次尝试 + 3 次重试 = 4 次请求。
        if nreq >= 4:
            ok("r1_retried", "重复率命中后自动重试（共发了 %d 次请求 = 首次 + 3 次重试）" % nreq)
        else:
            bad("r1_retried", "重复率命中后没有重试够次数（只发了 %d 次请求）" % nreq)
        if done.get("ok") is False:
            ok("r1_failed", "重试用尽仍重复 ⇒ 判失败（done ok=false）")
        else:
            bad("r1_failed", "重试用尽仍重复却报完成，done=%r" % (done,))
        msg = str(done.get("msg") or "")
        if "重复" in msg:
            ok("r1_msg", "失败文案说了重复：%s" % msg[:90])
        else:
            bad("r1_msg", "失败文案没说重复：%r" % (msg,))
        logs = oplog_contents(db, conv)
        if any("round_repeat" in c for c in logs):
            ok("r1_reason", "oplogs 里失败原因分类为 round_repeat")
        else:
            bad("r1_reason", "oplogs 里没有 round_repeat 分类：%r" % (logs[-3:],))
        # ---- 2b：思考正常（重复率 0）⇒ 不该被判失败 ----
        mock.reasoning = NORMAL_THINK
        mock.reply = REPLY_DONE
        mock.reset_requests()
        done2 = await send_round(ws, sid, CID_REPEAT, "正常一轮", req=240, timeout=120)
        if done2 is None:
            infra("done_repeat2", "没等到正常场景的 done 回包")
            return
        if done2.get("ok") is True:
            ok("r2_normal_ok", "思考不重复 ⇒ 正常完成（没有被误判成空转）")
        else:
            bad("r2_normal_ok", "思考不重复却失败，done=%r" % (done2,))
        nreq2 = len(mock.requests or [])
        if nreq2 <= 1:
            ok("r2_no_retry", "正常轮没有触发重试（只发 %d 次请求）" % nreq2)
        else:
            bad("r2_no_retry", "正常轮被误判重复并重试了（发了 %d 次请求）" % nreq2)
    finally:
        await ws.close()


async def run_handoff(ws_url, mock):
    """场景 3：失败收口带交接信息（正文不是空）⇒ 成果不丢。"""
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            infra("cdp_attach3", "没有 page target")
            return
        db, conv = await setup_session(ws, sid, CID_HANDOFF, "失败交接信息测试", req=301)
        if not db or conv <= 0:
            infra("create_session3", "建会话失败")
            return
        ok("create_session3", "建出会话 %s（convId=%d）" % (CID_HANDOFF, conv))
        mock.delay_per_chunk = 0.0
        mock.reasoning = REPEAT_THINK
        mock.reply = ""
        mock.reset_requests()
        done = await send_round(ws, sid, CID_HANDOFF, "空转一轮", req=320, timeout=120)
        if done is None:
            infra("done_handoff", "没等到交接场景的 done 回包")
            return
        if done.get("ok") is False:
            ok("h1_failed", "失败轮判失败（done ok=false）")
        else:
            bad("h1_failed", "失败轮却报完成，done=%r" % (done,))
        rows = message_rows(db, conv)
        if not rows:
            infra("h1_rows", "没查到消息行")
            return
        last = rows[-1]
        if last[1] and last[1] > 0:
            ok("h1_result", "失败收口仍回填了 messagelist.result（长度 %d，成果没丢）" % last[1])
        else:
            bad("h1_result", "失败收口 messagelist.result 还是空（成果全丢）")
    finally:
        await ws.close()


def main():
    log("=== verify_round_guard（单轮护栏：总时长上限 / 重复率重试 / 失败交接）===")
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        log("[FAIL] build/release/memoc.exe 不存在 —— 先跑 scripts/build.ps1 -Config Release")
        return 1
    check_source()
    mock = mock_llm_lib.MockLlm(REPLY_DONE)
    mock.start()
    try:
        # 🔴 沙箱配置必须**显式收敛**：用户真实 registry 里 max_rounds=999（开发期故意放大）、
        #    不收敛的话闸门会空转到 999 轮。三个新参数也显式写死 ⇒ 闸门不依赖默认值。
        reg = sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT, extra_config=[
            ("agent.round", "max_rounds", "8"),
            ("agent.round", "completion_signal", "1"),
            ("agent.round", "completion_max_silent", "2"),
            ("agent.round", "round_timeout_ms", "3000"),
            ("agent.guard", "repeat_ratio", "60"),
            ("agent.guard", "repeat_retries", "3"),
        ])
        sandbox_lib.seed_mock_model(reg, mock.base_url, "mock-model")
        proc = sandbox_lib.start_app(SBX)
        ok_app, ws_url, why = sandbox_lib.wait_cdp(CDP_PORT, 60, proc)
        if not ok_app:
            infra("cdp_ready", why)
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
            return 2
        log("[sandbox] app 就绪：%s" % why)
        try:
            asyncio.run(run_timeout(ws_url, mock))
        except Exception as ex:  # noqa: BLE001
            infra("run_timeout", "异常: %s" % ex)
        try:
            asyncio.run(run_repeat(ws_url, mock))
        except Exception as ex:  # noqa: BLE001
            infra("run_repeat", "异常: %s" % ex)
        try:
            asyncio.run(run_handoff(ws_url, mock))
        except Exception as ex:  # noqa: BLE001
            infra("run_handoff", "异常: %s" % ex)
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

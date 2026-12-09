# -*- coding: utf-8 -*-
"""verify_llm_fail_queue.py —— LLM 调用失败时的收口口径（真 app + mock LLM 注入 500）。

被测行为（用户原话：「474上下文摘要后 按正常产品设计应该是继续之前的对话，而不是消费新的队列」）：
  A. 本轮 LLM 调用失败（服务端 500）⇒ **不是**「模型自然收尾」：
     ① 这一轮按**失败**收口（done 回包 ok=false + 错误文案），不是「已完成」；
     ② **排队消息不被消费**（队列行还在）—— 任务没做完，排队消息不许抢占；
     ③ queue_list 回包带 last_failed=true（前端据此把用户新发的消息直接发送，不入队）；
     ④ oplogs 里有 error 级记录（能查「哪一轮、什么原因失败」）。
  B. 失败轮按 agent.round.llm_max_retries 重试：第一次 500、第二次成功 ⇒ 这一轮正常完成，
     队列照常被消费（重试不是「放弃」，而是把这一轮做完）。

跑法：py -3 test/scripts/verify_llm_fail_queue.py
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 全程跑在 tmp/sbx_llmfail
      隔离沙箱里（build/release 的副本 + 专用 CDP 端口 9399 + 只杀沙箱实例）。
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
SBX = os.path.join(ROOT, "tmp", "sbx_llmfail")
# 🔴 绝不能用 9222（用户正式实例的默认 CDP 端口）⇒ 沙箱一律用专用端口。
CDP_PORT = 9399

CID = "llm-fail-queue-test-1"
MSG_HEAD = "队列里排队的那条消息"
# 🔴 v1.48.6 起「任务完成」看**显式完成信号**（<resultsummary> / 步骤清单全部 done）：
#    零工具调用但没信号 ⇒ 判「未完成」⇒ 续轮 ⇒ 连续超限判失败。
#    本闸门的「重试成功」场景要的是「这一轮正常做完」⇒ mock 的正文必须带完成标记。
REPLY = "这一轮的助手正文。\n<resultsummary>已经做完了。</resultsummary>"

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
    """沙箱里未指定项目库 <sbx>/.memoc/workspace/<ws>/0/project.db（glob 取第一个）。"""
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


def queue_rows(db_path, conv):
    """队列表当前行（按 sort 升序）。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return con.execute(
            "SELECT msgqueue_id, msgflag, message FROM messagequeuelist WHERE conv_id=? ORDER BY sort",
            (conv,)).fetchall()
    finally:
        con.close()


def user_rows(db_path, conv):
    """本会话的 messagelist user 行（message 原文）。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return con.execute(
            "SELECT msg_id, message FROM messagelist WHERE conv_id=? ORDER BY msg_id", (conv,)).fetchall()
    finally:
        con.close()


def error_logs(db_path, conv):
    """本会话 oplogs 里的 error 级记录。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return con.execute(
            "SELECT logtype, content FROM oplogs WHERE conv_id=? AND logtype='error' ORDER BY oplog_id",
            (conv,)).fetchall()
    finally:
        con.close()


async def wait_until(fn, timeout=90.0, step=1.0):
    """轮询直到 fn() 返回真值（或超时返回 None）—— 不靠固定 sleep。"""
    deadline = time.time() + timeout
    while time.time() < deadline:
        v = fn()
        if v:
            return v
        await asyncio.sleep(step)
    return None


async def setup_session(ws, sid):
    """建会话：库行（create_session_in_project）+ 运行时会话（create_session）。"""
    res = await bridge_call(ws, sid, "create_session_in_project",
                            {"project_id": 0, "conversation_id": CID, "title": "LLM 失败收口测试"},
                            req=101)
    if not res or res.get("ok") is False:
        return None, None
    await _eval(ws, sid, "window.cppBridge('create_session','','','102','%s')" % CID, 103)
    await asyncio.sleep(2)
    db = find_project_db()
    if not db:
        return None, None
    return db, conv_id_of(db, CID)


async def enqueue(ws, sid, text, req):
    """入队一条（普通待发）。返回行 id 或 None。"""
    r = await bridge_call(ws, sid, "queue_add",
                          {"project_id": 0, "conversation_id": CID, "mid": 0,
                           "msgtype": 1, "message": text}, req=req)
    if not r or not r.get("ok"):
        return None
    return r.get("id")


async def send_round(ws, sid, text, req, timeout=180.0):
    """发一轮 chat_start 并等回 done 包（返回 done dict 或 None）。"""
    js = _SEND_JS % (json.dumps(text, ensure_ascii=False), json.dumps("{}"),
                     json.dumps(str(req)), json.dumps(CID))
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


def check_retry_recovered(done, mock, tag):
    """场景 A：第一次 500、重试成功 ⇒ 这一轮正常完成。"""
    if done is None:
        infra("%s_done" % tag, "没等到 done 回包")
        return
    if done.get("ok") is True:
        ok("%s_ok" % tag, "第一次 500 后重试成功 ⇒ 这一轮按正常完成收口")
    else:
        bad("%s_ok" % tag, "重试后仍失败，done=%r" % (done,))
    if len(mock.requests or []) >= 2:
        ok("%s_retried" % tag, "同一轮重发了同一个请求（mock 收到 %d 次请求）" % len(mock.requests))
    else:
        bad("%s_retried" % tag, "mock 只收到 %d 次请求 ⇒ 没重试" % len(mock.requests or []))


def check_failed_not_consumed(done, db, conv, tag, head_rows_before):
    """场景 B：重试后仍失败 ⇒ 失败收口 + 排队消息不许被消费。"""
    if done is None:
        infra("%s_done" % tag, "没等到 done 回包")
        return
    if done.get("ok") is False:
        ok("%s_failed" % tag, "LLM 调用失败 ⇒ done 回包 ok=false（不是「已完成」）")
    else:
        bad("%s_failed" % tag, "失败却报完成，done=%r" % (done,))
    msg = str(done.get("msg") or "")
    if "LLM 调用失败" in msg:
        ok("%s_msg" % tag, "done 回包带失败原因：%s" % msg[:80])
    else:
        bad("%s_msg" % tag, "done 回包没有失败原因：%r" % (done,))
    rows = queue_rows(db, conv)
    texts = [r[2] for r in rows]
    if MSG_HEAD in texts:
        ok("%s_queue_kept" % tag, "任务没做完 ⇒ 排队消息没被消费（队列仍有 %d 行）" % len(rows))
    else:
        bad("%s_queue_kept" % tag, "排队消息被消费了（队列剩 %r）" % (rows,))
    # 这一轮**没有**把排队消息起成新一轮 ⇒ messagelist 里排队消息的行数不增加。
    head_rows_after = len([1 for _, m in user_rows(db, conv) if m == MSG_HEAD])
    if head_rows_after == head_rows_before:
        ok("%s_no_user_row" % tag, "排队消息没被起成新一轮（messagelist 里它的行数没增加）")
    else:
        bad("%s_no_user_row" % tag, "排队消息被起成了新一轮（行数 %d → %d）"
            % (head_rows_before, head_rows_after))
    errs = error_logs(db, conv)
    if any("LLM 调用失败" in c for _, c in errs):
        ok("%s_oplog" % tag, "oplogs 里有 error 级记录（能查哪一轮失败）")
    else:
        bad("%s_oplog" % tag, "oplogs 没有失败记录：%r" % (errs,))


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

        # ---- 场景 A：第一次 500、重试成功 ⇒ 正常完成，队列照常被消费 ----
        mock.reset_requests()
        mock.fail_at = {0}
        id_head = await enqueue(ws, sid, MSG_HEAD, req=110)
        if not id_head:
            infra("queue_add", "入队失败")
            return
        done = await send_round(ws, sid, "起头消息（第一轮）", req=120)
        check_retry_recovered(done, mock, "retry")
        drained = await wait_until(lambda: len(queue_rows(db, conv)) == 0, timeout=90.0)
        if drained is not None:
            ok("retry_queue_drained", "重试成功后队列被正常消费（任务做完 ⇒ 队列才轮得到）")
        else:
            bad("retry_queue_drained", "重试成功后队列没被消费，剩 %r" % (queue_rows(db, conv),))

        # ---- 场景 B：两次都 500 ⇒ 失败收口，排队消息不许被消费 ----
        mock.reset_requests()
        mock.fail_at = {0, 1}
        id_head2 = await enqueue(ws, sid, MSG_HEAD, req=130)
        if not id_head2:
            infra("queue_add2", "第二次入队失败")
            return
        head_rows_before = len([1 for _, m in user_rows(db, conv) if m == MSG_HEAD])
        done2 = await send_round(ws, sid, "起头消息（第二轮）", req=140)
        check_failed_not_consumed(done2, db, conv, "fail", head_rows_before)
        lst = await bridge_call(ws, sid, "queue_list",
                                {"project_id": 0, "conversation_id": CID}, req=150)
        if lst and lst.get("last_failed") is True:
            ok("fail_last_failed", "queue_list 回包 last_failed=true（前端据此把新消息直接发送）")
        else:
            bad("fail_last_failed", "queue_list 回包没有 last_failed：%r" % (lst,))
    finally:
        await ws.close()


def main():
    log("=== verify_llm_fail_queue（LLM 调用失败：重试自愈 / 失败不消费队列）===")
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        log("[FAIL] build/release/memoc.exe 不存在 —— 先跑 scripts/build.ps1 -Config Release")
        return 1
    mock = mock_llm_lib.MockLlm(REPLY)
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

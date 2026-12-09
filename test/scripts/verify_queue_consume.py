# -*- coding: utf-8 -*-
"""verify_queue_consume.py —— 会话消息队列的**消费闭环**闸门（真 app + mock LLM）。

被测行为（用户原话：「队列哪有放到前端来做的？」⇒ **队列的消费调度归后端**）：
  A. 入队 → 队首普通项 + 插入项（msgflag=1）混排时，queue_take 只窥探不删行；
  B. chat_start 跑一轮（**不带 queue_ids**）⇒ 该轮收口后**后端自动起下一轮**：
     ① 队首普通项被消费（落 messagelist 的 user 行，原文 = 队首文本）；
     ② 插入项并进那一轮（落 roundlist.insert_msg，不混进 user 行）；
     ③ **被消费的队列行已删**（已发生/正在发生的不在队列列表里）；
     ④ 队列里剩下的普通项继续被消费（一条 = 一轮，直到队列空）；
  C. insert_msg 真的并进了发给 LLM 的上下文（标记「【用户插入的补充信息】」）——
     落库只是结果，真正要守的是「补充信息进了这一轮的上下文」；
  D. queue_pump 命令：前端兜底请后端看一眼队列 ⇒ 起轮 / 不起轮的回包口径。

跑法：py -3 test/scripts/verify_queue_consume.py
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 全程跑在 tmp/sbx_qconsume
      隔离沙箱里（build/release 的副本 + 专用 CDP 端口 9398 + 只杀沙箱实例）。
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
SBX = os.path.join(ROOT, "tmp", "sbx_qconsume")
# 🔴 绝不能用 9222（用户正式实例的默认 CDP 端口）⇒ 沙箱一律用专用端口。
CDP_PORT = 9398

CID = "queue-consume-test-1"
MSG_FIRST = "起头消息（这一轮不带 queue_ids）"
MSG_HEAD = "队列首条待发消息"
MSG_INSERT = "队列插入的补充信息"
MSG_KEEP = "队列里第二条待发消息"
MSG_PUMP = "队列兜底命令消费的那条"
MSG_PRIORITY = "点名要跑的那条插入项"
# 🔴 v1.48.6 起「任务完成」看**显式完成信号**（<resultsummary> / 步骤清单全部 done）：
#    零工具调用但没信号 ⇒ 判「未完成」⇒ 续轮 ⇒ 连续超限判失败。
#    本闸门要的是「跑完一轮 ⇒ 队列被消费」⇒ mock 的正文必须带完成标记。
REPLY = "这一轮的助手正文。\n<resultsummary>已经做完了。</resultsummary>"
INSERT_MARK = "【用户插入的补充信息】"

_SEND_JS = """(() => {
    window.__probe = null;
    if (!window.__origOnCppResult) window.__origOnCppResult = window.onCppResult;
    const orig = window.__origOnCppResult;
    window.onCppResult = function(res) {
      if (res && String(res.reqId) === '%(req)d') { window.__probe = res; }
      return orig.apply(this, arguments);
    };
    const payload = JSON.stringify(%(args)s);
    window.cppBridge('%(cmd)s', payload, '', '%(req)d', '%(target)s');
    return 'sent';
})()"""
_POLL_JS = "(() => { const p = window.__probe; return p ? JSON.stringify(p) : null; })()"
_RESTORE_JS = "window.onCppResult = window.__origOnCppResult; 'restored'"


async def bridge_call(ws, sid, cmd, args, req, timeout=15.0, global_=True):
    """经 CDP 调一个桥命令 → 回包 dict（失败返回 None）。

    🔴 **通道**：项目桥命令（queue_add / queue_take / queue_pump / queue_set_flag）走
      第 5 参 `'__global__'` 哨兵；**会话级**命令（chat_status）必须走第 5 参 = 会话 sid
      —— 后端按 sid 查 SessionEntry ⇒ 传 `__global__` 就 "session not found"，
      状态永远读不到（wait_idle 会一直等 ⇒ 假超时）。
    """
    target = "__global__" if global_ else CID
    js = _SEND_JS % {"req": req, "cmd": cmd, "args": json.dumps(args, ensure_ascii=False),
                     "target": target}
    v, e = await _eval(ws, sid, js, req)
    if v is None:
        log("[cdp] %s 发送失败: %s" % (cmd, e))
        return None
    deadline = time.time() + timeout
    while time.time() < deadline:
        await asyncio.sleep(0.2)
        raw, e2 = await _eval(ws, sid, _POLL_JS, req + 1000)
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
            "SELECT msgqueue_id, msgflag, message, sort FROM messagequeuelist WHERE conv_id=? ORDER BY sort",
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


def insert_msgs(db_path, conv):
    """本会话各轮的 insert_msg（messageId → 值）。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return con.execute(
            "SELECT msg_id, insert_msg FROM roundlist WHERE conv_id=? ORDER BY round_id", (conv,)).fetchall()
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


async def wait_idle(ws, sid, timeout=60.0):
    """等会话回到 idle（后端三态：idle / running / cancelling）。"""
    deadline = time.time() + timeout
    while time.time() < deadline:
        res = await bridge_call(ws, sid, "chat_status", {},
                                req=900 + int(time.time() * 1000) % 9000, global_=False)
        if res and res.get("status") == "idle":
            return True
        await asyncio.sleep(1.0)
    return False


async def setup_session(ws, sid):
    """建会话：库行（create_session_in_project）+ 运行时会话（create_session）。"""
    res = await bridge_call(ws, sid, "create_session_in_project",
                            {"project_id": 0, "conversation_id": CID, "title": "队列消费测试"},
                            req=101)
    if not res or res.get("ok") is False:
        return None, None
    await _eval(ws, sid, "window.cppBridge('create_session','','','102','%s')" % CID, 103)
    await asyncio.sleep(2)
    db = find_project_db()
    if not db:
        return None, None
    return db, conv_id_of(db, CID)


async def enqueue(ws, sid, text, req, msgtype=1, msgflag=0):
    """入队一条（可指定插入模式）。返回行 id 或 None。"""
    r = await bridge_call(ws, sid, "queue_add",
                          {"project_id": 0, "conversation_id": CID, "mid": 0,
                           "msgtype": msgtype, "message": text}, req=req)
    if not r or not r.get("ok"):
        return None
    rid = r["id"]
    if msgflag:
        rf = await bridge_call(ws, sid, "queue_set_flag",
                               {"project_id": 0, "conversation_id": CID, "id": rid, "msgflag": msgflag},
                               req=req + 1)
        if not rf or rf.get("ok") is False:
            return None
    return rid


async def send_round(ws, sid, text, req):
    """chat_start 跑一轮（**不带 queue_ids**）—— 后端收口后自己续跑队列。"""
    extra = json.dumps({})
    await _eval(ws, sid, "window.cppBridge('chat_start','%s','%s','%d','%s')"
                % (text, extra.replace('"', '\\"'), req, CID), req + 1)


def check_take(take, id_head, id_ins):
    """queue_take 的返回口径：ids = 队首普通项 + 插入项（不含未消费的第三条）。"""
    ids = take.get("ids") or []
    if ids == [id_head, id_ins]:
        ok("take_ids", "ids = 队首普通项 + 插入项（不含未消费的第三条）")
    else:
        bad("take_ids", "ids=%r ≠ [%s, %s]" % (ids, id_head, id_ins))
    if take.get("message") == MSG_HEAD:
        ok("take_message", "message = 队首普通项文本")
    else:
        bad("take_message", "message=%r ≠ 队首普通项文本" % (take.get("message"),))
    if take.get("inserts") == MSG_INSERT:
        ok("take_inserts", "inserts = 插入项文本")
    else:
        bad("take_inserts", "inserts=%r ≠ 插入项文本" % (take.get("inserts"),))


def check_auto_consumed(db, conv, mock):
    """后端自动续跑的结果：队列被消费光、user 行落库、插入项并进上下文。"""
    msgs = [m for _, m in user_rows(db, conv)]
    if any(m == MSG_HEAD for m in msgs):
        ok("auto_user_row", "后端自动续跑的那一轮：队首原文已落 messagelist")
    else:
        bad("auto_user_row", "messagelist 里没有队首原文 %r: %r" % (MSG_HEAD, msgs))
    if any(m == MSG_KEEP for m in msgs):
        ok("auto_drain_second", "队列里第二条普通项也被后端消费（一条 = 一轮）")
    else:
        bad("auto_drain_second", "第二条待发消息没被后端消费: %r" % (msgs,))
    ins = [v for _, v in insert_msgs(db, conv)]
    if MSG_INSERT in ins:
        ok("auto_insert_msg", "插入项并进了后端自动起的那一轮（roundlist.insert_msg）")
    else:
        bad("auto_insert_msg", "roundlist.insert_msg 取值 %r ≠ 补充信息" % (ins,))
    texts = [json.dumps(r, ensure_ascii=False) for r in (mock.requests or [])]
    if any(INSERT_MARK in t and MSG_INSERT in t for t in texts):
        ok("auto_insert_in_prompt", "补充信息并进了发给 LLM 的上下文")
    else:
        bad("auto_insert_in_prompt", "发给 LLM 的请求里没有补充信息标记")
    if any(MSG_HEAD in t for t in texts):
        ok("auto_head_in_prompt", "队首消息真被发给了 LLM（后端起的轮）")
    else:
        bad("auto_head_in_prompt", "发给 LLM 的请求里没有队首消息")


async def check_pump_command(ws, sid, db, conv, mock):
    """queue_pump 兜底命令：空队列不起轮；入队后请后端看一眼 ⇒ 起轮并消费。"""
    res = await bridge_call(ws, sid, "queue_pump",
                            {"project_id": 0, "conversation_id": CID}, req=160)
    if not res or res.get("ok") is False:
        infra("queue_pump_empty", "queue_pump 回包失败: %r" % (res,))
        return
    if res.get("started") is False and res.get("running") is False:
        ok("pump_idle", "队列空时 queue_pump 不起轮（started/running 都是 false）")
    else:
        bad("pump_idle", "队列空时 queue_pump 起了轮: %r" % (res,))
    rid = await enqueue(ws, sid, MSG_PUMP, req=170)
    if not rid:
        infra("pump_enqueue", "兜底那条入队失败")
        return
    res2 = await bridge_call(ws, sid, "queue_pump",
                             {"project_id": 0, "conversation_id": CID}, req=180)
    if not res2 or res2.get("ok") is False:
        infra("queue_pump_start", "queue_pump 回包失败: %r" % (res2,))
        return
    if res2.get("started") is True:
        ok("pump_started", "queue_pump 把队首起成了一轮（后端消费）")
    else:
        bad("pump_started", "queue_pump 没起轮: %r" % (res2,))
    got = await wait_until(lambda: any(m == MSG_PUMP for _, m in user_rows(db, conv)))
    if got:
        ok("pump_user_row", "queue_pump 起的那轮：消息已落 messagelist")
    else:
        bad("pump_user_row", "queue_pump 起的那轮没落 user 行")
    left = await wait_until(lambda: len(queue_rows(db, conv)) == 0)
    if left is not None:
        ok("pump_drained", "queue_pump 消费后队列空了")
    else:
        bad("pump_drained", "queue_pump 消费后队列还剩 %d 行" % len(queue_rows(db, conv)))


async def check_priority_insert(ws, sid, db, conv, mock):
    """「停止&插入」：点名一条**插入项**（msgflag=1）⇒ 后端要能选中它并起轮。

    🔴 现场（2026-11-03）：先点「插入」再点「停止&插入」⇒ 点了半天没反应。
    根因：queue_pump.cpp::TakeQueueHead 里 priority 匹配排在「跳过插入项」**之后**
    ⇒ priority_id 永远匹配不到 msgflag=1 的行 ⇒ 选不中 ⇒ 不起轮 ⇒ 也不报错。
    """
    # 🔴 必须等会话空闲：忙时 queue_pump 只记下 priority 不起轮（等收口）⇒ 测不到选中逻辑。
    #    入队也放在这之后：会话忙时那笔写库要等 SQLite 写锁（现场 17.7 秒）。
    if not await wait_idle(ws, sid, timeout=90.0):
        infra("priority_idle", "会话 90s 内没回到 idle（上一轮没收口？）")
        return
    rid = await enqueue(ws, sid, MSG_PRIORITY, req=190, msgflag=1)
    if not rid:
        infra("priority_enqueue", "点名那条入队失败")
        return
    res = await bridge_call(ws, sid, "queue_pump",
                            {"project_id": 0, "conversation_id": CID, "priority_id": rid}, req=200)
    if not res or res.get("ok") is False:
        infra("priority_pump", "queue_pump(priority) 回包失败: %r" % (res,))
        return
    if res.get("started") is True:
        ok("priority_started", "点名一条插入项 ⇒ 后端选中它并起了轮（修复前选不中）")
    else:
        bad("priority_started", "点名一条插入项没起轮: %r" % (res,))
        return
    got = await wait_until(lambda: any(m == MSG_PRIORITY for _, m in user_rows(db, conv)))
    if got:
        ok("priority_user_row", "被点名的那条已作为一轮的正文落库")
    else:
        bad("priority_user_row", "被点名的那条没落 user 行")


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
        ok("create_session", "建出会话 %s（库行 + 运行时会话都有，convId=%d）" % (CID, conv))
        id_head = await enqueue(ws, sid, MSG_HEAD, req=110)
        id_ins = await enqueue(ws, sid, MSG_INSERT, req=112, msgflag=1)
        id_keep = await enqueue(ws, sid, MSG_KEEP, req=114)
        if not (id_head and id_ins and id_keep):
            infra("queue_add", "入队失败")
            return
        ok("queue_add", "入队 3 条 id=%s/%s/%s（第二条为插入模式）" % (id_head, id_ins, id_keep))
        take = await bridge_call(ws, sid, "queue_take",
                                 {"project_id": 0, "conversation_id": CID}, req=120)
        if not take or take.get("ok") is False:
            infra("queue_take", "窥探队首失败: %r" % (take,))
            return
        check_take(take, id_head, id_ins)
        if len(queue_rows(db, conv)) == 3:
            ok("take_no_delete", "queue_take 不删行（仍 3 行）")
        else:
            bad("take_no_delete", "queue_take 后剩 %d 行 ≠ 3 行" % len(queue_rows(db, conv)))
        # 起一轮（**不带 queue_ids**）⇒ 这一轮收口后，后端自己起下一轮消费队列。
        await send_round(ws, sid, MSG_FIRST, req=130)
        drained = await wait_until(lambda: len(queue_rows(db, conv)) == 0, timeout=120.0)
        if drained is not None:
            ok("auto_drain", "后端在收口后自动把队列消费光了（前端没参与）")
        else:
            bad("auto_drain", "等 120s 队列仍未消费完，还剩 %d 行" % len(queue_rows(db, conv)))
        check_auto_consumed(db, conv, mock)
        await check_pump_command(ws, sid, db, conv, mock)
        await check_priority_insert(ws, sid, db, conv, mock)
    finally:
        await ws.close()


def main():
    log("=== verify_queue_consume（队列消费闭环：后端收口自动续跑 + queue_pump 兜底）===")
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

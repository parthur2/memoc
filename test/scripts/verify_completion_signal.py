# -*- coding: utf-8 -*-
"""verify_completion_signal.py —— 「任务完成」的判定口径：零工具调用 ≠ 任务完成。

被测行为（用户 2026-10-26 批准）：
  「『本轮没工具调用』= 任务完成 这个逻辑不对」⇒ 改成**显式完成信号**三态判定：
    - 零工具调用 + 有完成信号（<resultsummary> / tasksteps 全部 done）⇒ **完成**；
    - 零工具调用 + 无完成信号 ⇒ **未完成** ⇒ 续一轮（system 段带「任务尚未确认完成」提示）；
    - 连续 N 轮无完成信号（agent.round.completion_max_silent，默认 2）⇒ **失败**
      ⇒ done ok=false + 错误文案 + 排队消息不消费。
  兼容开关 agent.round.completion_signal=0 ⇒ 退回旧行为（零工具调用即完成）。

被测口径：
  A. 源码层：完成判据在 completion_judge.*；core.cpp 不再有「零工具调用即完成」的裸判据；
     复读压缩摘要的特例检测已删（被通用规则覆盖）；guard 不再是空实现。
  B. 运行期（有完成信号 ⇒ 完成；无完成信号 ⇒ 续轮；连续无信号 ⇒ 失败）。
  C. 运行期（completion_signal=0 ⇒ 旧行为：零工具调用即完成）。

跑法：py -3 test/scripts/verify_completion_signal.py
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 全程跑在 tmp/sbx_compsignal
      隔离沙箱里（build/release 的副本 + 专用 CDP 端口 9401 + 只杀沙箱实例）。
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
SBX = os.path.join(ROOT, "tmp", "sbx_compsignal")
# 🔴 绝不能用 9222（用户正式实例的默认 CDP 端口）⇒ 沙箱一律用专用端口。
CDP_PORT = 9401

CID = "completion-signal-test-1"
CID_COMPAT = "completion-signal-test-compat"
MSG_HEAD = "队列里排队的那条消息"

# 有完成信号：正文里带 <resultsummary>（agent yaml 的 resultsummary 指令要求模型给）。
REPLY_DONE = "任务已完成。\n<resultsummary>已经全部做完了。</resultsummary>"
# 无完成信号：既没有 <resultsummary>，也没有 tasksteps 段。
REPLY_SILENT = "我先想想这一步怎么做，还没动手。"
# 续轮提示的标记（下一轮 system 段里出现 ⇒ 说明续轮机制真的把提示带过去了）。
HINT_MARK = "【任务尚未确认完成】"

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
    """源码层断言：完成判据的位置与口径。"""
    judge = read_src("src/agent/product/round/completion_judge.cpp")
    if "<resultsummary>" in judge:
        ok("src_signal", "完成判据在 completion_judge.*：正文里的 <resultsummary>")
    else:
        bad("src_signal", "completion_judge.* 里没有找到完成信号判据")
    # 🔴 2026-10-26 用户口径：完成信号**只看正文** ⇒ think 不算、tasksteps 也不算。
    if "parseTaskSteps" not in judge:
        ok("src_signal_no_tasksteps", "完成判据不再用 tasksteps（步骤清单不算完成信号）")
    else:
        bad("src_signal_no_tasksteps", "完成判据还在用 tasksteps（步骤清单不算完成信号）")
    if "assistant_think" not in judge and "think" not in judge.split("judge(")[-1]:
        ok("src_signal_no_think", "完成判据不看思考内容（think 里的标签不算完成信号）")
    else:
        bad("src_signal_no_think", "完成判据里出现了 think（思考内容不算完成信号）")
    core = read_src("src/agent/product/core/core.cpp")
    if "round_out.completed" in core:
        ok("src_core", "core.cpp 的完成判据用 round_out.completed（不再是裸的 tool_calls.empty()）")
    else:
        bad("src_core", "core.cpp 没有用 round_out.completed 判完成")
    if "tool_calls.empty()" not in core:
        ok("src_core_no_bare", "core.cpp 里没有「零工具调用即完成」的裸判据")
    else:
        bad("src_core_no_bare", "core.cpp 还留着「零工具调用即完成」的裸判据")
    rd = read_src("src/agent/product/round/round.cpp")
    if "detectCompressedEcho" not in rd:
        ok("src_no_echo", "复读压缩摘要的特例检测已删（被通用完成判据覆盖）")
    else:
        bad("src_no_echo", "round.cpp 还留着 detectCompressedEcho 特例")
    gm = read_src("src/agent/infra/guard/guard_manager.cpp")
    if "return Verdict{};" in gm and "checkTextLoop" not in gm:
        bad("src_guard", "guard 的 check 还是空实现（循环检测没接上）")
    else:
        ok("src_guard", "guard 的 check 真的跑检测器了（文本循环 / 工具循环）")
    if os.path.exists(os.path.join(ROOT, "src/agent/product/round/round_guard.cpp")):
        ok("src_guard_round", "轮末 guard 检测（round_guard.*）在位")
    else:
        bad("src_guard_round", "找不到 round_guard.*（轮末 guard 检测没接上）")
    st = read_src("src/midware/_util/midware_storage_settings.cpp")
    if "completion_signal" in st and "completion_max_silent" in st:
        ok("src_cfg", "registry 的 agent.round.completion_signal / completion_max_silent 被读进来了")
    else:
        bad("src_cfg", "agent.round.completion_signal / completion_max_silent 没被读进来")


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


def round_rows(db_path, conv):
    """本会话的普通轮（rtype=0）：轮号 + 错误信息 + 正文。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return con.execute(
            "SELECT round_id, round_no, error, content FROM roundlist "
            "WHERE conv_id=? AND rtype=0 ORDER BY round_id", (conv,)).fetchall()
    finally:
        con.close()


def queue_rows(db_path, conv):
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return con.execute(
            "SELECT msgqueue_id, msgflag, message FROM messagequeuelist WHERE conv_id=? ORDER BY sort",
            (conv,)).fetchall()
    finally:
        con.close()


def oplog_contents(db_path, conv):
    """本会话的 oplogs 正文（失败轮会写「run reason=round_failed | err=...」）。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return [str(r[0] or "") for r in con.execute(
            "SELECT content FROM oplogs WHERE conv_id=? ORDER BY oplog_id", (conv,)).fetchall()]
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


async def enqueue(ws, sid, cid, text, req):
    r = await bridge_call(ws, sid, "queue_add",
                          {"project_id": 0, "conversation_id": cid, "mid": 0,
                           "msgtype": 1, "message": text}, req=req)
    if not r or not r.get("ok"):
        return None
    return r.get("id")


async def send_round(ws, sid, cid, text, req, timeout=240.0):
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


def sys_of(request):
    """取一次请求的 system 段全文（拼起来的 system 消息）。"""
    parts = []
    for m in (request.get("messages") or []):
        if m.get("role") == "system":
            parts.append(str(m.get("content") or ""))
    return "\n".join(parts)


def set_reg_config(reg_path, keypath, keyname, val):
    """往沙箱 registry 的 agent_config 写一个键（keypath/keyname/val）。"""
    now = int(time.time() * 1000)
    con = sqlite3.connect(reg_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        con.execute(
            "INSERT OR REPLACE INTO agent_config (keypath, \"desc\", keyname, val, createtime, lastupdate)"
            " VALUES (?,?,?,?,?,?)", (keypath, "", keyname, str(val), now, now))
        con.commit()
    finally:
        con.close()


async def run(ws_url, mock):
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            infra("cdp_attach", "没有 page target")
            return
        db, conv = await setup_session(ws, sid, CID, "任务完成判定测试", req=101)
        if not db or conv <= 0:
            infra("create_session", "建会话失败（库行或运行时会话没建起来）")
            return
        ok("create_session", "建出会话 %s（convId=%d）" % (CID, conv))

        # ---- 场景 1：有完成信号 ⇒ 完成（1 轮就收口）----
        mock.reply_fn = None
        mock.reply = REPLY_DONE
        mock.reset_requests()
        done1 = await send_round(ws, sid, CID, "正常完成的一轮", req=120)
        if done1 is None:
            infra("done1", "没等到场景 1 的 done 回包")
            return
        if done1.get("ok") is True and done1.get("reason") == "completed":
            ok("s1_completed", "有完成信号 ⇒ 按「任务完成」收口（ok=true / reason=completed）")
        else:
            bad("s1_completed", "有完成信号却没收口成完成，done=%r" % (done1,))
        rows1 = round_rows(db, conv)
        if len(rows1) == 1:
            ok("s1_one_round", "有完成信号 ⇒ 只跑了 1 轮（没有多余的续轮）")
        else:
            bad("s1_one_round", "有完成信号却跑了 %d 轮：%r" % (len(rows1), [(r[1], r[2]) for r in rows1]))
        if all(not (r[2] or "") for r in rows1):
            ok("s1_no_error", "完成轮的 roundlist.error 为空（正常轮不该被标异常）")
        else:
            bad("s1_no_error", "完成轮的 roundlist.error 不该有内容：%r" % ([(r[1], r[2]) for r in rows1]))

        # ---- 场景 2：无完成信号 ⇒ 续一轮（提示带过去了 ⇒ 第二轮补上完成标记）----
        def reply_nudge(index, requests):
            """第一轮无信号；收到「任务尚未确认完成」提示后补上完成标记。"""
            if requests and HINT_MARK in sys_of(requests[-1]):
                return REPLY_DONE
            return REPLY_SILENT

        mock.reply_fn = reply_nudge
        mock.reset_requests()
        done2 = await send_round(ws, sid, CID, "没给完成标记的一轮", req=140)
        if done2 is None:
            infra("done2", "没等到场景 2 的 done 回包")
            return
        rows2 = round_rows(db, conv)
        n2 = len(rows2) - len(rows1)
        if n2 == 2:
            ok("s2_continued", "无完成信号 ⇒ 续了一轮（共 %d 轮），没有当完成收口" % n2)
        else:
            bad("s2_continued", "无完成信号时轮数不对（新增 %d 轮，期望 2）：%r" % (n2, [(r[1], r[2]) for r in rows2]))
        first = rows2[len(rows1)] if len(rows2) > len(rows1) else None
        if first and (first[2] or ""):
            ok("s2_error_col", "「无法确认完成」写进了 roundlist.error：%s" % (first[2] or "")[:80])
        else:
            bad("s2_error_col", "「无法确认完成」没写进 roundlist.error：%r" % (first,))
        hinted = any(HINT_MARK in sys_of(r) for r in (mock.requests or []))
        if hinted:
            ok("s2_hint", "续轮那一轮的 system 段带了「%s」提示" % HINT_MARK)
        else:
            bad("s2_hint", "续轮那一轮没带续轮提示（模型不知道任务还没做完）")
        if done2.get("ok") is True:
            ok("s2_final_ok", "补上完成标记后正常收口（ok=true）")
        else:
            bad("s2_final_ok", "补上完成标记后没收口，done=%r" % (done2,))

        # ---- 场景 3：连续无完成信号 ⇒ 判失败（任务没做完 ⇒ 排队消息不消费）----
        mock.reply_fn = None
        mock.reply = REPLY_SILENT
        mock.reset_requests()
        await enqueue(ws, sid, CID, MSG_HEAD, req=150)
        done3 = await send_round(ws, sid, CID, "连续没给完成标记的一轮", req=160)
        if done3 is None:
            infra("done3", "没等到场景 3 的 done 回包")
            return
        if done3.get("ok") is False:
            ok("s3_failed", "连续无完成信号 ⇒ 判失败（done ok=false，不是「已完成」）")
        else:
            bad("s3_failed", "连续无完成信号却报完成，done=%r" % (done3,))
        msg3 = str(done3.get("msg") or "")
        if "提前收尾" in msg3 or "未调用任何工具" in msg3:
            ok("s3_msg", "失败文案说清了原因：%s" % msg3[:90])
        else:
            bad("s3_msg", "失败文案没说明原因：%r" % (done3,))
        # 对外 done 契约固定 reason="error"（BuildDoneJson 只看 errMsg/reason）；
        # 内部的 round_failed 落在 oplogs（"run reason=round_failed | err=..."）。
        if str(done3.get("reason")) == "error":
            ok("s3_reason", "失败回包 reason=error（对外契约固定值）")
        else:
            bad("s3_reason", "失败 reason 不对：%r" % (done3.get("reason"),))
        # 🔴 2026-10-26 起 reason 段带**失败分类**（round_no_signal / round_timeout /
        #    round_repeat / llm_failed / guard_abort / round_failed），不再一律 round_failed。
        if any("reason=round_no_signal" in c for c in oplog_contents(db, conv)):
            ok("s3_internal_reason", "内部失败语义（round_no_signal）写进了 oplogs（上层据此不消费排队消息）")
        elif any("reason=round_failed" in c for c in oplog_contents(db, conv)):
            ok("s3_internal_reason", "内部失败语义（round_failed）写进了 oplogs（上层据此不消费排队消息）")
        else:
            bad("s3_internal_reason", "oplogs 里没有失败记录：%r" % (oplog_contents(db, conv)[-3:],))
        qrows = queue_rows(db, conv)
        if any(MSG_HEAD in (r[2] or "") for r in qrows):
            ok("s3_queue_kept", "任务没做完 ⇒ 排队消息没被消费（队列仍有 %d 行）" % len(qrows))
        else:
            bad("s3_queue_kept", "排队消息被消费了（队列剩 %r）" % (qrows,))
    finally:
        await ws.close()


async def run_compat(ws_url, mock):
    """兼容开关：completion_signal=0 ⇒ 零工具调用即完成（旧行为，不续轮）。"""
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            infra("cdp_attach2", "没有 page target")
            return
        db, conv = await setup_session(ws, sid, CID_COMPAT, "完成判定兼容开关测试", req=301)
        if not db or conv <= 0:
            infra("create_session2", "建会话失败")
            return
        mock.reply_fn = None
        mock.reply = REPLY_SILENT
        mock.reset_requests()
        done = await send_round(ws, sid, CID_COMPAT, "兼容开关下的一轮", req=320)
        if done is None:
            infra("done_compat", "没等到兼容场景的 done 回包")
            return
        rows = round_rows(db, conv)
        if len(rows) == 1:
            ok("s4_one_round", "completion_signal=0 ⇒ 零工具调用即完成（只跑 1 轮，旧行为）")
        else:
            bad("s4_one_round", "completion_signal=0 却跑了 %d 轮：%r" % (len(rows), [(r[1], r[2]) for r in rows]))
        if done.get("ok") is True:
            ok("s4_ok", "completion_signal=0 ⇒ 正常收口（ok=true）")
        else:
            bad("s4_ok", "completion_signal=0 却失败，done=%r" % (done,))
    finally:
        await ws.close()


def main():
    log("=== verify_completion_signal（零工具调用 ≠ 任务完成：显式完成信号三态判定）===")
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        log("[FAIL] build/release/memoc.exe 不存在 —— 先跑 scripts/build.ps1 -Config Release")
        return 1
    check_source()
    mock = mock_llm_lib.MockLlm(REPLY_DONE)
    mock.start()
    try:
        # 🔴 沙箱的 max_rounds 必须收敛：用户真实 registry 里是 999（开发期故意放大的），
        #    不收敛的话「本该 1 轮收口」的场景会空转到 999 轮 —— 既慢又测不出判据对错。
        #    完成判据的两个开关也显式写死 ⇒ 闸门不依赖默认值。
        reg = sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT, extra_config=[
            ("agent.round", "max_rounds", "8"),
            ("agent.round", "completion_signal", "1"),
            ("agent.round", "completion_max_silent", "2"),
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
            asyncio.run(run(ws_url, mock))
        except Exception as ex:  # noqa: BLE001
            infra("run", "异常: %s" % ex)
        finally:
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        # ---- 兼容开关：改 registry 配置后重启 app（配置是启动期读的）----
        set_reg_config(reg, "agent.round", "completion_signal", 0)
        proc = sandbox_lib.start_app(SBX)
        ok_app, ws_url, why = sandbox_lib.wait_cdp(CDP_PORT, 60, proc)
        if not ok_app:
            infra("cdp_ready2", why)
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
            return 2
        log("[sandbox] app 重启（completion_signal=0）就绪：%s" % why)
        try:
            asyncio.run(run_compat(ws_url, mock))
        except Exception as ex:  # noqa: BLE001
            infra("run_compat", "异常: %s" % ex)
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

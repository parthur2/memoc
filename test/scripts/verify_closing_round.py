# -*- coding: utf-8 -*-
"""verify_closing_round.py —— 收尾轮（异常对话兜底）+ 总结/摘要分离。

被测行为（用户 2026-11-14 确认）：
  1) **总结 ≠ 摘要**：正文 = 总结（不限长度）；正文末尾另起一行的
     `<resultsummary>…</resultsummary>` = 摘要（150-300 字）。标签只包摘要，不包总结。
  2) **收尾轮（closing）**：连续 N 轮「零工具调用 + 无完成信号」⇒ 起一轮收尾轮 ——
     不执行工具（请求里不下发 tools）、只交总结 + 摘要、**同轮一起发出**、不占 max_rounds 额度。
     收尾轮仍没有完成信号 ⇒ 直接判失败（**不自激**）。
  3) **续轮提示只催工具**：提示里**不再**要求模型给 `<resultsummary>`
     （旧措辞会让模型在续轮里就交标签 ⇒ 任务提前收工、剩余步骤全丢）。
  4) 红绿对照：`agent.round.completion_max_silent = 0` ⇒ **关闭收尾轮** ⇒ 回到老行为
     （零工具无信号直接判失败，只跑 1 轮）。

场景：
  A 连续静默 ⇒ 起收尾轮 ⇒ 同轮交总结 + 摘要 ⇒ 判定完成（3 轮：2 静默 + 1 收尾轮）
  B 连续静默 ⇒ 起收尾轮 ⇒ 收尾轮也没有完成信号 ⇒ 判失败（**恰好 3 轮，不自激**）
  C 红绿对照：completion_max_silent=0 ⇒ 只跑 1 轮就判失败（**不起收尾轮**）

跑法：python test/scripts/verify_closing_round.py
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 全程跑在 tmp/sbx_closing
      隔离沙箱里（build/release 的副本 + 专用 CDP 端口 9403 + 只杀沙箱实例）。
"""
import asyncio
import glob
import os
import re
import sqlite3
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mock_llm_lib  # noqa: E402
import sandbox_lib  # noqa: E402
import verify_completion_signal as base  # noqa: E402
from tasksteps_lib import _attach, _eval, bad, infra, log, ok  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_closing")
# 🔴 绝不能用 9222（用户正式实例的默认 CDP 端口）⇒ 沙箱一律用专用端口。
CDP_PORT = 9403

CID_OK = "closing-round-ok"
CID_FAIL = "closing-round-fail"
CID_LEGACY = "closing-round-legacy"

# 连续静默时模型的回答：零工具调用、无完成信号。
REPLY_SILENT = "我先想想这一步怎么做，还没动手。"
# 收尾轮的回答：正文先写**总结**，正文末尾另起一行给**摘要**（两段式）。
SUMMARY_BODY = "SUMMARY_BODY_已完成第一步并写出交付物"
SUMMARY_TAG = "SUMMARY_TAG_第一步完成"
REPLY_CLOSING = (SUMMARY_BODY + "\n<resultsummary>" + SUMMARY_TAG + "</resultsummary>")

# 收尾轮的 system 标记（PromptBuilder 的 closing 分支独有措辞）。
CLOSING_MARK = "停止执行任何工具"
# 续轮提示的标记（渲染在 system 段尾部）。
HINT_MARK = "【任务尚未确认完成】"
# 排队消息（用来验「失败 ⇒ 不消费队列」）。
MSG_HEAD = "队列里排队的那条消息"


def read_src(rel):
    p = os.path.join(ROOT, rel)
    if not os.path.exists(p):
        return ""
    return open(p, "r", encoding="utf-8").read()


def check_source():
    """源码层断言：收尾轮 / 两段式摘要 / hint 只催工具。"""
    judge = read_src("src/agent/product/round/completion_judge.cpp")
    if "NeedsClosing" in judge and "ctx.closing" in judge:
        ok("src_closing_verdict", "完成判定有四态（NeedsClosing = 起收尾轮）且收尾轮分支在 judge 里")
    else:
        bad("src_closing_verdict", "completion_judge.cpp 里没有 NeedsClosing / ctx.closing 分支")
    # 🔴 续轮提示里**不许**再要求模型给完成标记（旧措辞会让模型提前收工）。
    m = re.search(r"std::string continueHint\(\)\s*\{(.*?)\n\}", judge, re.S)
    if m and "<resultsummary>" not in m.group(1):
        ok("src_hint_no_tag", "续轮提示只催工具（continueHint() 里没有 <resultsummary>）")
    else:
        bad("src_hint_no_tag", "续轮提示里还在要求 <resultsummary>（模型会提前收工）")
    core = read_src("src/agent/product/core/core.cpp")
    if "ctx.closing" in core and "needs_closing" in core:
        ok("src_core_closing", "core.cpp 把 needs_closing 接到 ctx.closing（下一轮起收尾轮）")
    else:
        bad("src_core_closing", "core.cpp 没把 needs_closing 接到 ctx.closing")
    pr = read_src("src/agent/product/prompt/prompt.cpp")
    if "req.tools.clear()" in pr:
        ok("src_closing_no_tools", "收尾轮不下发工具（req.tools.clear()）")
    else:
        bad("src_closing_no_tools", "收尾轮没清空 tools（模型仍可能动手 ⇒ 有副作用）")
    ip = read_src("src/agent/infra/prompt/prompt.cpp")
    if "只包摘要" in ip and "给出**这份总结的摘要**" in ip:
        ok("src_two_stage", "结果摘要块是两段式（正文=总结，标签只包摘要）")
    else:
        bad("src_two_stage", "结果摘要块不是两段式（总结被当成摘要塞进标签）")
    # 🔴 收尾轮的 system 段必须**同时**要求「总结 + 摘要」（旧措辞「直接输出总结文本」把摘要压掉了
    #    ⇒ 真模型只交总结 ⇒ 收尾轮必然判失败 ⇒ 白跑一轮；真 LLM 实测 2026-11-14 抓到的就是这个）。
    mc = re.search(r"if \(in\.closing\) \{(.*?)\n    \}", ip, re.S)
    if mc and "<resultsummary>" in mc.group(1):
        ok("src_closing_two_stage", "收尾轮的 system 段要求「总结 + <resultsummary> 摘要」同轮")
    else:
        bad("src_closing_two_stage", "收尾轮的 system 段没要求摘要（模型只交总结 ⇒ 收尾轮必然失败）")


def tools_of(request):
    """一次请求里的工具清单（后端在 tools 为空时**不下发**这个键）。"""
    return request.get("tools") or []


def closing_request(requests):
    """找出收尾轮那一次请求（system 里带 closing 措辞的那次）。"""
    for r in requests or []:
        if CLOSING_MARK in base.sys_of(r):
            return r
    return None


def hint_request(requests):
    """找出带续轮提示的那一次请求。"""
    for r in requests or []:
        if HINT_MARK in base.sys_of(r):
            return r
    return None


def project_db():
    hits = glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "0", "project.db"))
    return hits[0] if hits else None


def message_rows(db_path, conv):
    """本会话的 messagelist 行（result = 助手正文，result_summary = 摘要）。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return con.execute(
            "SELECT msg_id, result, result_summary FROM messagelist "
            "WHERE conv_id=? ORDER BY msg_id", (conv,)).fetchall()
    finally:
        con.close()


async def setup_session(ws, sid, cid, title, req):
    """建会话（库行 + 运行时会话）→ (project.db 路径, convId)。"""
    res = await base.bridge_call(ws, sid, "create_session_in_project",
                                 {"project_id": 0, "conversation_id": cid, "title": title},
                                 req=req)
    if not res or res.get("ok") is False:
        return None, None
    await _eval(ws, sid, "window.cppBridge('create_session','','','%d','%s')" % (req + 1, cid), req + 2)
    await asyncio.sleep(2)
    db = project_db()
    if not db:
        return None, None
    return db, base.conv_id_of(db, cid)


def reply_closing_on_closing_round(index, requests):
    """模型行为：普通轮沉默；收尾轮（system 带 closing 措辞）才交总结 + 摘要。"""
    return REPLY_CLOSING if closing_request(requests) else REPLY_SILENT


def assert_closing_request(requests):
    """请求层断言：收尾轮存在、不带工具、续轮提示只催工具。"""
    closing = closing_request(requests)
    if closing is not None:
        ok("a_closing_mark", "收尾轮那一轮的 system 段带了「%s」" % CLOSING_MARK)
    else:
        bad("a_closing_mark", "没找到收尾轮请求（system 里没有「%s」）" % CLOSING_MARK)
    if closing is not None and not tools_of(closing):
        ok("a_closing_no_tools", "收尾轮请求**没下发工具**（模型收不到工具定义 ⇒ 无副作用）")
    else:
        bad("a_closing_no_tools", "收尾轮请求仍带着工具：%r" % (tools_of(closing or {}),))
    normal = [r for r in requests or [] if r is not closing and tools_of(r)]
    if normal:
        ok("a_normal_has_tools", "正常轮确实下发了工具（%d 次）⇒ 收尾轮那次的空 tools 是真差异"
           % len(normal))
    else:
        bad("a_normal_has_tools", "正常轮也没带工具 ⇒ 闸门分不出「收尾轮清空工具」")
    hint = hint_request(requests)
    if hint is None:
        bad("a_hint_present", "续轮那一轮没带「%s」提示" % HINT_MARK)
        return
    tail = base.sys_of(hint).split(HINT_MARK)[-1]
    if "<resultsummary>" not in tail:
        ok("a_hint_no_tag", "续轮提示**只催工具**（提示里没有 <resultsummary>）")
    else:
        bad("a_hint_no_tag", "续轮提示里还在要求 <resultsummary>（模型会提前收工）：%r" % tail[:120])
    if HINT_MARK not in base.sys_of(closing or {}):
        ok("a_closing_no_hint", "收尾轮那一轮**没有**续轮提示（提示已清空）")
    else:
        bad("a_closing_no_hint", "收尾轮那一轮还带着续轮提示（提示没清空）")


def assert_closing_storage(db_path, conv):
    """落库断言：总结在 result、摘要在 result_summary、标签不落正文。"""
    rows = [r for r in message_rows(db_path, conv) if (r[2] or "") or (r[1] or "")]
    if not rows:
        bad("a_storage_row", "messagelist 里没有助手结果行")
        return
    result = str(rows[-1][1] or "")
    summary = str(rows[-1][2] or "")
    if SUMMARY_BODY in result:
        ok("a_result_summary", "messagelist.result 里是**总结**正文")
    else:
        bad("a_result_summary", "messagelist.result 里没有总结正文：%r" % result[:120])
    if SUMMARY_TAG in summary:
        ok("a_result_summary_col", "messagelist.result_summary 里是**摘要**（%r）" % summary[:60])
    else:
        bad("a_result_summary_col", "messagelist.result_summary 里没有摘要：%r" % summary[:120])
    if "<resultsummary>" not in result:
        ok("a_result_no_tag", "messagelist.result 里没有 <resultsummary> 标签（标签只存摘要列）")
    else:
        bad("a_result_no_tag", "messagelist.result 里还留着 <resultsummary> 标签")


async def scenario_a(ws, sid, mock):
    """场景 A：连续静默 ⇒ 起收尾轮 ⇒ 同轮交总结 + 摘要 ⇒ 判完成。"""
    db, conv = await setup_session(ws, sid, CID_OK, "收尾轮成功场景", req=101)
    if not db or conv <= 0:
        infra("create_session_a", "建会话失败")
        return
    mock.reply_fn = reply_closing_on_closing_round
    mock.reset_requests()
    done = await base.send_round(ws, sid, CID_OK, "连续不吭声的一轮", req=120)
    if done is None:
        infra("done_a", "没等到场景 A 的 done 回包")
        return
    rows = base.round_rows(db, conv)
    if len(rows) == 3:
        ok("a_three_rounds", "连续静默 ⇒ 起了收尾轮（共 3 轮：2 静默 + 1 收尾轮）")
    else:
        bad("a_three_rounds", "轮数不对（%d，期望 3）：%r" % (len(rows), [(r[1], r[2]) for r in rows]))
    assert_closing_request(mock.requests or [])
    assert_closing_storage(db, conv)
    if done.get("ok") is True and done.get("reason") == "completed":
        ok("a_completed", "收尾轮交了总结 + 摘要 ⇒ 按「任务完成」收口（ok=true / reason=completed）")
    else:
        bad("a_completed", "收尾轮交了总结 + 摘要 却没收口成完成，done=%r" % (done,))


async def scenario_b(ws, sid, mock):
    """场景 B：收尾轮也没有完成信号 ⇒ 判失败（恰好 3 轮，不自激）。"""
    db, conv = await setup_session(ws, sid, CID_FAIL, "收尾轮失败场景", req=201)
    if not db or conv <= 0:
        infra("create_session_b", "建会话失败")
        return
    mock.reply_fn = None
    mock.reply = REPLY_SILENT
    mock.reset_requests()
    await base.enqueue(ws, sid, CID_FAIL, MSG_HEAD, req=210)
    done = await base.send_round(ws, sid, CID_FAIL, "一直不吭声的一轮", req=220)
    if done is None:
        infra("done_b", "没等到场景 B 的 done 回包")
        return
    rows = base.round_rows(db, conv)
    if len(rows) == 3:
        ok("b_three_rounds", "收尾轮只跑 1 次（共 3 轮）⇒ **不自激**")
    else:
        bad("b_three_rounds", "轮数不对（%d，期望 3）：%r" % (len(rows), [(r[1], r[2]) for r in rows]))
    if done.get("ok") is False:
        ok("b_failed", "收尾轮也没给完成信号 ⇒ 判失败（done ok=false）")
    else:
        bad("b_failed", "收尾轮也没给完成信号 却报完成，done=%r" % (done,))
    msg = str(done.get("msg") or "")
    if "未调用任何工具" in msg:
        ok("b_msg", "失败文案含「未调用任何工具」（保住 round_no_signal 分类）：%s" % msg[:90])
    else:
        bad("b_msg", "失败文案没含「未调用任何工具」：%r" % (done,))
    if any("reason=round_no_signal" in c for c in base.oplog_contents(db, conv)):
        ok("b_internal_reason", "内部失败语义（round_no_signal）写进了 oplogs")
    else:
        bad("b_internal_reason", "oplogs 里没有 round_no_signal：%r" % (base.oplog_contents(db, conv)[-3:],))
    qrows = base.queue_rows(db, conv)
    if any(MSG_HEAD in (r[2] or "") for r in qrows):
        ok("b_queue_kept", "任务没做完 ⇒ 排队消息没被消费（队列仍有 %d 行）" % len(qrows))
    else:
        bad("b_queue_kept", "排队消息被消费了（队列剩 %r）" % (qrows,))


async def scenario_c(ws, sid, mock):
    """场景 C（红绿对照）：completion_max_silent=0 ⇒ 关闭收尾轮 ⇒ 老行为只跑 1 轮。"""
    db, conv = await setup_session(ws, sid, CID_LEGACY, "收尾轮关闭场景", req=301)
    if not db or conv <= 0:
        infra("create_session_c", "建会话失败")
        return
    mock.reply_fn = None
    mock.reply = REPLY_SILENT
    mock.reset_requests()
    done = await base.send_round(ws, sid, CID_LEGACY, "关闭收尾轮的一轮", req=320)
    if done is None:
        infra("done_c", "没等到场景 C 的 done 回包")
        return
    rows = base.round_rows(db, conv)
    if len(rows) == 1:
        ok("c_one_round", "completion_max_silent=0 ⇒ 零工具无信号直接判失败（只跑 1 轮，老行为）")
    else:
        bad("c_one_round", "completion_max_silent=0 却跑了 %d 轮（不该起收尾轮）：%r"
            % (len(rows), [(r[1], r[2]) for r in rows]))
    if done.get("ok") is False:
        ok("c_failed", "completion_max_silent=0 ⇒ 判失败（ok=false）")
    else:
        bad("c_failed", "completion_max_silent=0 却报完成，done=%r" % (done,))
    if any("reason=round_no_signal" in c for c in base.oplog_contents(db, conv)):
        ok("c_internal_reason", "内部失败语义（round_no_signal）写进了 oplogs")
    else:
        bad("c_internal_reason", "oplogs 里没有 round_no_signal：%r" % (base.oplog_contents(db, conv)[-3:],))


async def run_scenarios(ws_url, mock):
    """场景 A + B（同一个 app 实例）。"""
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            infra("cdp_attach", "没有 page target")
            return
        await scenario_a(ws, sid, mock)
        await scenario_b(ws, sid, mock)
    finally:
        await ws.close()


async def run_legacy(ws_url, mock):
    """场景 C：关掉收尾轮（改 registry 后重启 app —— 配置是启动期读的）。"""
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            infra("cdp_attach_c", "没有 page target")
            return
        await scenario_c(ws, sid, mock)
    finally:
        await ws.close()


def main():
    log("=== verify_closing_round（收尾轮 + 总结/摘要分离）===")
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        log("[FAIL] build/release/memoc.exe 不存在 —— 先跑 scripts/build.ps1 -Config Release")
        return 1
    check_source()
    mock = mock_llm_lib.MockLlm(REPLY_SILENT)
    mock.start()
    try:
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
            asyncio.run(run_scenarios(ws_url, mock))
        except Exception as ex:  # noqa: BLE001
            infra("run", "异常: %s" % ex)
        finally:
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        # ---- 红绿对照：关掉收尾轮（改 registry 配置后重启 app）----
        base.set_reg_config(reg, "agent.round", "completion_max_silent", 0)
        proc = sandbox_lib.start_app(SBX)
        ok_app, ws_url, why = sandbox_lib.wait_cdp(CDP_PORT, 60, proc)
        if not ok_app:
            infra("cdp_ready_c", why)
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
            return 2
        log("[sandbox] app 重启（completion_max_silent=0）就绪：%s" % why)
        try:
            asyncio.run(run_legacy(ws_url, mock))
        except Exception as ex:  # noqa: BLE001
            infra("run_legacy", "异常: %s" % ex)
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

# -*- coding: utf-8 -*-
"""verify_closing_round_real_llm.py —— 收尾轮 + 总结/摘要分离的**真 LLM** 端到端闸门。

与 mock 闸门（verify_closing_round.py）的分工：
  mock 闸门 = **我们的实现**对不对（剧本写死，红绿对照确定性）；
  本脚本   = **真模型**能不能配合（模型自己决定答不答题、用不用工具、什么时候收尾）。

🔴 **为什么必须走桌面 app（memoc.exe）而不是 agent_cli**：
   `messagelist.result_summary`（摘要落库）**只有 midware 那条链路会写**
   （`midware/chat/chat_assemble_run.cpp` 的 extractProtocolBlock + BackfillHistoryOnce）；
   agent_cli 走的是 agent 层自己的落库 ⇒ 摘要列恒空 ⇒ 测不到本次改造的核心。
   ⇒ 本脚本用**沙箱里的 memoc.exe**（build/release 的副本 + 专用 CDP 端口 + 真模型种进沙箱 registry）。

被测口径（用户 2026-11-14 确认）：
  1) 真实模型在**该收尾的那一轮**（静默轮）产出：正文写总结 + 正文末尾另起一行给摘要，
     两段**同一轮**给出 ⇒ `messagelist.result`（总结）与 `messagelist.result_summary`（摘要）分列落库。
  2) 收尾轮**不下发工具**（system 带「停止执行任何工具」，且该轮零工具调用）。
  3) 红绿对照：`agent.round.completion_max_silent = 0` ⇒ 关闭收尾轮 ⇒ 同一个静默轮直接判失败，
     **不再起收尾轮**（对比项：有没有那一轮 system 带 closing 措辞）。

跑法：python test/scripts/verify_closing_round_real_llm.py
约束：全程跑在 tmp/sbx_closing_llm 隔离沙箱里；**只杀沙箱实例**，不碰用户真实工作区与正式实例。
"""
import asyncio
import glob
import os
import sqlite3
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sandbox_lib  # noqa: E402
import verify_completion_signal as base  # noqa: E402
from _subagent_parts import conf  # noqa: E402
from _subagent_parts.case_setup import seed_real_registry  # noqa: E402
from _subagent_parts.probe import probe_llm  # noqa: E402
from tasksteps_lib import _attach, _eval, bad, infra, log, ok  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_closing_llm")
# 🔴 绝不能用 9222（用户正式实例的默认 CDP 端口）⇒ 沙箱一律用专用端口。
CDP_PORT = 9405

CID_GREEN = "closing-real-llm-green"
CID_RED = "closing-real-llm-red"

# 任务书：纯文字说明（**不需要任何工具**）⇒ 真模型大概率直接用文字回答。
# 🔴 这条任务书在 2026-11-14 真 LLM 探针里稳定复现「首轮只答不给完成标记」
#    ⇒ 正好落进「静默轮」⇒ 收尾轮被触发。
TASK = ("请用中文写一段 400 字的说明，讲清楚「数据库索引的作用与代价」。"
        "这一步只需要文字说明，不需要创建或修改任何文件。")

# 收尾轮的 system 标记（PromptBuilder 的 closing 分支独有措辞）。
CLOSING_MARK = "停止执行任何工具"
# 真模型一轮几十秒 ⇒ 预算给足。
ROUND_TIMEOUT = 1200

# 跨档状态：绿档是否真的见过收尾轮（红档用它做「同一模型、同一任务书」的对照）。
STATE = {"green_closing": False}


def project_db():
    hits = glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "0", "project.db"))
    return hits[0] if hits else None


def round_rows(db_path, conv):
    """本会话的轮（round_no / error / toolcalls / content / systemmsg）。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return con.execute(
            "SELECT round_id, round_no, error, toolcalls, content, systemmsg FROM roundlist "
            "WHERE conv_id=? AND rtype=0 ORDER BY round_id", (conv,)).fetchall()
    finally:
        con.close()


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


def closing_rows(rows):
    """挑出「收尾轮」那几行（system 段带 closing 措辞 ⇒ 真收尾轮跑过）。"""
    return [r for r in rows if CLOSING_MARK in (r[5] or "")]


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


def assert_green(db_path, conv, done):
    """绿：收尾轮真实发生 + 同轮两段式 + 摘要落库。"""
    rows = round_rows(db_path, conv)
    closings = closing_rows(rows)
    STATE["green_closing"] = bool(closings)
    if closings:
        ok("green_closing_round", "真模型触发了收尾轮（共 %d 轮，其中收尾轮 %d 轮）"
           % (len(rows), len(closings)))
    else:
        bad("green_closing_round", "没有收尾轮（%d 轮的 system 里都没有「%s」）：%r"
            % (len(rows), CLOSING_MARK, [(r[1], (r[2] or "")[:60]) for r in rows]))
        return
    if all(not (r[3] or "").strip("[]") for r in closings):
        ok("green_closing_no_tools", "收尾轮那一轮**零工具调用**（真证据：工具没下发）")
    else:
        bad("green_closing_no_tools", "收尾轮那轮有工具调用：%r" % ([r[3] for r in closings],))
    body = "\n".join((r[4] or "") for r in closings)
    if "<resultsummary>" in body and len(body.strip()) > 50:
        ok("green_two_stage", "收尾轮同一轮给出正文总结 + <resultsummary> 摘要（正文 %d 字）"
           % len(body))
    else:
        bad("green_two_stage", "收尾轮的正文形态不对（tag=%s / 长度=%d）：%r"
            % ("<resultsummary>" in body, len(body.strip()), body[-160:]))
    msgs = [m for m in message_rows(db_path, conv) if (m[2] or "") or (m[1] or "")]
    if not msgs:
        bad("green_db_row", "messagelist 里没有助手结果行")
        return
    result = str(msgs[-1][1] or "")
    summary = str(msgs[-1][2] or "")
    if summary.strip():
        ok("green_summary_db", "messagelist.result_summary 落了摘要（%d 字）：%s"
           % (len(summary), summary[:60]))
    else:
        bad("green_summary_db", "messagelist.result_summary 是空的（摘要没落库）")
    if result.strip() and "<resultsummary>" not in result:
        ok("green_result_db", "messagelist.result 存的是**总结正文**（标签已剥，%d 字）" % len(result))
    else:
        bad("green_result_db", "messagelist.result 不是纯总结正文：%r" % result[:120])
    if done.get("ok") is True:
        ok("green_done_ok", "真模型这一轮任务正常收口（ok=true）")
    else:
        bad("green_done_ok", "真模型这一轮没收口，done=%r" % (done,))


def assert_red(db_path, conv):
    """红：关掉收尾轮 ⇒ 同一个静默轮直接判失败，**不再起收尾轮**。"""
    rows = round_rows(db_path, conv)
    closings = closing_rows(rows)
    if not closings:
        ok("red_no_closing", "completion_max_silent=0 ⇒ **没有收尾轮**（对照绿：收尾轮真跑过）")
    else:
        bad("red_no_closing", "关了收尾轮却仍跑了收尾轮（%d 轮）：%r"
            % (len(closings), [(r[1], (r[2] or "")[:60]) for r in closings]))
    early = [r for r in rows if "提前收尾" in (r[2] or "")]
    if early:
        ok("red_early_fail", "静默轮直接判失败（诊断文案=提前收尾，%d 轮）" % len(early))
    else:
        bad("red_early_fail", "没看到「提前收尾」诊断：%r" % ([(r[1], (r[2] or "")[:60]) for r in rows],))
    # 🔴 红绿对照：同一个真模型、同一个任务书 —— 绿档起了收尾轮，红档没起 ⇒ 开关真切得动。
    if STATE.get("green_closing"):
        ok("red_contrast", "红绿对照成立：绿档起过收尾轮，红档（max_silent=0）没有")
    else:
        bad("red_contrast", "绿档没见过收尾轮 ⇒ 红绿对照无从谈起（绿档没跑成）")


async def run_one(ws_url, mock, cid, title, req_base, green):
    """跑一轮真模型任务（绿/红共用）。"""
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            infra("cdp_attach", "没有 page target")
            return
        db, conv = await setup_session(ws, sid, cid, title, req=req_base)
        if not db or conv <= 0:
            infra("create_session", "建会话失败")
            return
        t0 = time.time()
        done = await base.send_round(ws, sid, cid, TASK, req=req_base + 10, timeout=ROUND_TIMEOUT)
        if done is None:
            infra("done", "没等到 done 回包（真模型跑太久？）")
            return
        log("[real-llm] 跑完，耗时 %d 秒，ok=%s" % (int(time.time() - t0), done.get("ok")))
        if green:
            assert_green(db, conv, done)
        else:
            assert_red(db, conv)
    finally:
        await ws.close()


def set_reg_config(reg_path, keypath, keyname, val):
    """往沙箱 registry 的 agent_config 写一个键（配置是启动期读的 ⇒ 改完要重启 app）。"""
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


def start_and_wait():
    """起沙箱 app 并等 CDP 就绪 → (ok, ws_url, why)。"""
    proc = sandbox_lib.start_app(SBX)
    return sandbox_lib.wait_cdp(CDP_PORT, 90, proc)


def main():
    log("=== verify_closing_round_real_llm（真模型：收尾轮 + 总结/摘要分离）===")
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        log("[FAIL] build/release/memoc.exe 不存在 —— 先跑 scripts/build.ps1 -Config Release")
        return 1
    probe = probe_llm()
    if not probe:
        log("[SKIP] 真 LLM 不可用（%s）⇒ 跳过本闸门" % conf.REAL_LLM_BASE)
        return 0
    log("[real-llm] 端点=%s 模型=%s（key 不外传）" % (conf.REAL_LLM_BASE, conf.REAL_LLM_MODEL))
    reg = sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT, extra_config=[
        ("agent.round", "max_rounds", "6"),
        ("agent.round", "completion_signal", "1"),
        # 🔴 绿档：连续 **1** 轮静默就起收尾轮 ⇒ 真模型只要有一轮沉默就能观察到收尾轮。
        ("agent.round", "completion_max_silent", "1"),
    ])
    seed_real_registry(reg, conf.REAL_LLM_BASE, conf.REAL_LLM_MODEL,
                       int(os.environ.get("MEMOC_TEST_LLM_CTX", "0") or 0) or 131072)
    ok_app, ws_url, why = start_and_wait()
    if not ok_app:
        infra("cdp_ready", why)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        return 2
    log("[sandbox] app 就绪：%s" % why)
    try:
        asyncio.run(run_one(ws_url, None, CID_GREEN, "真模型收尾轮（绿）", 101, True))
    except Exception as ex:  # noqa: BLE001
        infra("run_green", "异常: %s" % ex)
    finally:
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
    # ---- 红档：关掉收尾轮（改 registry 配置后重启 app —— 配置是启动期读的）----
    set_reg_config(reg, "agent.round", "completion_max_silent", 0)
    ok_app, ws_url, why = start_and_wait()
    if not ok_app:
        infra("cdp_ready_red", why)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        return 2
    log("[sandbox] app 重启（completion_max_silent=0）就绪：%s" % why)
    try:
        asyncio.run(run_one(ws_url, None, CID_RED, "真模型收尾轮（红）", 301, False))
    except Exception as ex:  # noqa: BLE001
        infra("run_red", "异常: %s" % ex)
    finally:
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
    from tasksteps_lib import FAIL, INFRA, PASS
    log("===========")
    log("Total: %d/%d" % (PASS, PASS + FAIL))
    if INFRA:
        log("INFRA_MISSING: %d" % INFRA)
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())

# -*- coding: utf-8 -*-
"""verify_round_blocks.py —— 对话区「每个 round 一个段落」的轮号键回归闸门。

被测缺陷（用户投诉：`.tc` 工具调用卡片全堆在对话最下面）：
  工具卡要回到**它发生的那一轮**，前提是「轮块」与「工具行」用**同一个轮号键**。
  本脚本守住这个键：

  A. **轮块与工具行同源** —— load_session_history 回包里的 rounds[].round 必须与
     load_session_logs 回包里的工具行 round 取值一致（同一会话内都从 1 起）。
  B. **轮号是「会话累计轮号」，不是 roundlist.id** —— roundlist.id 是**项目内全局
     自增 PK**，第 2 个会话起就与轮号错位（真实库里 conv15 的轮号 6..9 对应的
     roundlist.id 是 85..89）。用 id 当键 ⇒ 工具卡挂不上轮块（= 用户投诉的老现象）。
     ⇒ 种**两个会话**，第二个会话的轮号必须仍是 1..N。
  C. **轮块逐轮对应** —— 每个执行轮一个块，正文按轮拆开（不是一整块）。

跑法：py -3 test/scripts/verify_round_blocks.py
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 全程跑在 tmp/sbx_rblk
      隔离沙箱里（build/release 的副本 + 专用 CDP 端口 9359 + 只杀沙箱实例）。
"""
import argparse
import asyncio
import glob
import json
import os
import sqlite3
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sandbox_lib  # noqa: E402
from tasksteps_lib import _attach, _eval, bad, infra, log, ok  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_rblk")
CDP_PORT = 9359

CID_A = "roundblocks-test-A"
CID_B = "roundblocks-test-B"

NORMAL_SYSTEM = "你是任务执行 Agent。用户给一个任务，你需要用工具一步步完成。…"

# 种子：每个会话一条 user 消息 + 若干执行轮 + 每轮的工具调用。
# 🔴 roundid 写**会话内轮号**（1 起）—— 与 agent 落库口径一致
#    （ctx.round_id = round_base + current_round，见 agent/product/core/core.cpp）。
SEED_A = {
    "user": "问题甲",
    "rounds": [("", "甲轮一正文。"), ("甲的思考", "甲轮二正文。"), ("", "甲轮三正文。")],
    "tools": [(1, "file_read"), (2, "shell"), (2, "file_write"), (3, "shell")],
}
SEED_B = {
    "user": "问题乙",
    "rounds": [("", "乙轮一正文。"), ("", "乙轮二正文。")],
    "tools": [(1, "shell"), (2, "file_read")],
}

_SEND_JS = """(() => {
    window.__probe = null;
    if (!window.__origOnCppResult) window.__origOnCppResult = window.onCppResult;
    const orig = window.__origOnCppResult;
    window.onCppResult = function(res) {
      if (res && String(res.reqId) === '%(req)d') { window.__probe = res; }
      return orig.apply(this, arguments);
    };
    const payload = JSON.stringify(%(args)s);
    window.cppBridge('%(cmd)s', payload, '', '%(req)d', '__global__');
    return 'sent';
})()"""
_POLL_JS = "(() => { const p = window.__probe; return p ? JSON.stringify(p) : null; })()"
_RESTORE_JS = "window.onCppResult = window.__origOnCppResult; 'restored'"


async def bridge_call(ws, sid, cmd, args, req, timeout=15.0):
    """经 CDP 调一个 C++ 桥命令 → 回包 dict（失败返回 None）。"""
    js = _SEND_JS % {"req": req, "cmd": cmd, "args": json.dumps(args, ensure_ascii=False)}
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


def find_inbox_db():
    """沙箱里未指定项目库 <sbx>/.memoc/workspace/<ws>/0/project.db（glob 取第一个）。"""
    hits = glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "0", "project.db"))
    return hits[0] if hits else None


def seed(db_path, cid, spec):
    """往未指定项目库写一条消息 + 若干执行轮 + 工具调用行 → 返回 convId。"""
    now = int(time.time() * 1000)
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        cur = con.execute("SELECT conv_id FROM conversationlist WHERE conversationId=?", (cid,)).fetchone()
        if not cur:
            raise RuntimeError("conversationlist 里没有 %s（建会话那步没成功？）" % cid)
        conv_id = cur[0]
        cur = con.execute(
            "INSERT INTO messagelist(project_id, model_id, agent_id, conv_id, message, summary,"
            " tasksteps, result_summary, result, createtime, lastupdate, runstatus,"
            " file_changes, usage_tokens, performtk)"
            " VALUES(0,'test-model',0,?,?,'','','',?,?,?,2,'[]',0,0)",
            (conv_id, spec["user"], spec["rounds"][-1][1], now, now))
        msg_id = cur.lastrowid          # 自增 id —— roundlist.messageId 必须用真值
        for think, content in spec["rounds"]:
            con.execute(
                "INSERT INTO roundlist(project_id, conv_id, subid, msg_id, model_id,"
                " systemmsg, usermsg, think, content, toolcalls, section, createtime,"
                " lastupdate, usage_tokens, performtk)"
                " VALUES(0,?,0,?,'test-model',?,'',?,?,'','',?,?,0,0)",
                (conv_id, msg_id, NORMAL_SYSTEM, think, content, now, now))
        for round_no, tool_name in spec["tools"]:
            con.execute(
                "INSERT INTO toolcalls(project_id, conv_id, msg_id, roundid, tool_name, input,"
                " output, createtime, durations_ms, status, errormsg)"
                " VALUES(0,?,?,?,?,'{}','ok',?,5,'done','')",
                (conv_id, msg_id, round_no, tool_name, now))
        con.commit()
        return conv_id
    finally:
        con.close()


def rounds_of(msgs):
    """回包里的 assistant 消息 → 轮号列表（取第一条助手消息的 rounds[]）。"""
    for m in msgs:
        if m.get("role") == "assistant":
            return [int(r.get("round") or 0) for r in (m.get("rounds") or [])]
    return []


def texts_of(msgs):
    for m in msgs:
        if m.get("role") == "assistant":
            return [r.get("text") or "" for r in (m.get("rounds") or [])]
    return []


def tool_rounds_of(logs):
    return sorted({int(r.get("round") or 0) for r in (logs or []) if r.get("log_type") in ("tool", "mcp")})


async def check_session(ws, sid, cid, req_base):
    """读一条会话的历史 + 工具行，断言轮号键一致。"""
    res = await bridge_call(ws, sid, "load_session_history",
                            {"project_id": 0, "conversation_id": cid, "max_msgs": 10},
                            req=req_base)
    if not res or res.get("ok") is False:
        infra("load_session_history_%s" % cid[-1], "读历史失败: %r" % (res,))
        return
    msgs = res.get("messages") or []
    rounds = rounds_of(msgs)
    log("[%s] 历史 %d 条，轮块轮号=%s" % (cid[-1], len(msgs), rounds))
    if rounds:
        ok("blocks_%s" % cid[-1], "%s：轮块轮号=%s" % (cid[-1], rounds))
    else:
        bad("blocks_%s" % cid[-1], "%s：assistant 消息没有 rounds[]" % cid[-1])

    res2 = await bridge_call(ws, sid, "load_session_logs",
                             {"project_id": 0, "conversation_id": cid, "types": ["tool"]},
                             req=req_base + 10)
    if not res2 or res2.get("ok") is False:
        infra("load_session_logs_%s" % cid[-1], "读工具行失败: %r" % (res2,))
        return
    logs = res2.get("logs") or []
    trounds = tool_rounds_of(logs)
    log("[%s] 工具行 %d 条，轮号=%s" % (cid[-1], len(logs), trounds))
    if not trounds:
        bad("toolrows_%s" % cid[-1], "%s：没有工具行" % cid[-1])
        return
    ok("toolrows_%s" % cid[-1], "%s：工具行轮号=%s" % (cid[-1], trounds))

    # A：轮块轮号 == 工具行轮号（同一套键 ⇒ 前端能把卡挂回轮块）
    if set(rounds) == set(trounds):
        ok("samekey_%s" % cid[-1], "%s：轮块与工具行轮号同源 %s" % (cid[-1], trounds))
    else:
        bad("samekey_%s" % cid[-1],
            "%s：轮块轮号 %s ≠ 工具行轮号 %s（工具卡挂不上轮块）" % (cid[-1], rounds, trounds))

    # B：轮号从 1 起且连续（不是 roundlist.id 那种项目内全局自增）
    expect = list(range(1, len(rounds) + 1))
    if rounds == expect:
        ok("seq_%s" % cid[-1], "%s：轮号是会话累计轮号 1..%d" % (cid[-1], len(rounds)))
    else:
        bad("seq_%s" % cid[-1],
            "%s：轮号 %s ≠ 会话累计轮号 %s（疑似用了 roundlist.id 全局自增）" % (cid[-1], rounds, expect))


async def run(ws_url):
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            infra("cdp_attach", "没有 page target")
            return
        for i, (cid, title) in enumerate([(CID_A, "轮块测试A"), (CID_B, "轮块测试B")]):
            res = await bridge_call(ws, sid, "create_session_in_project",
                                    {"project_id": 0, "conversation_id": cid, "title": title},
                                    req=101 + i)
            if not res or res.get("ok") is False:
                infra("create_session_%s" % cid[-1], "建会话失败: %r" % (res,))
                return
        ok("create_session", "建出会话 %s / %s" % (CID_A, CID_B))

        db = find_inbox_db()
        if not db:
            infra("find_db", "沙箱里找不到未指定项目库")
            return
        try:
            seed(db, CID_A, SEED_A)
            seed(db, CID_B, SEED_B)
        except Exception as ex:  # noqa: BLE001
            infra("seed", "种数据失败: %s" % ex)
            return
        ok("seed", "两个会话各写入消息 + 执行轮 + 工具调用行")

        await check_session(ws, sid, CID_A, 110)
        await check_session(ws, sid, CID_B, 130)

        # C：轮块逐轮对应（正文按轮拆开，不是一整块）
        res = await bridge_call(ws, sid, "load_session_history",
                                {"project_id": 0, "conversation_id": CID_A, "max_msgs": 10},
                                req=150)
        texts = texts_of(res.get("messages") or []) if res else []
        if texts == ["甲轮一正文。", "甲轮二正文。", "甲轮三正文。"]:
            ok("per_round_text", "轮块正文逐轮拆开：%s" % texts)
        else:
            bad("per_round_text", "轮块正文 %r ≠ 逐轮正文" % (texts,))
    finally:
        await ws.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--keep", action="store_true", help="跑完不关 memoc（人工看 UI）")
    args = ap.parse_args()
    log("=== verify_round_blocks（轮号键：轮块与工具行同源 + 会话累计轮号）===")
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        log("[FAIL] build/release/memoc.exe 不存在 —— 先跑 scripts/build.ps1 -Config Release")
        return 1
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    proc = sandbox_lib.start_app(SBX)
    ok_app, ws_url, why = sandbox_lib.wait_cdp(CDP_PORT, 60, proc)
    if not ok_app:
        infra("cdp_ready", why)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        return 2
    log("[sandbox] app 就绪：%s" % why)
    try:
        asyncio.run(run(ws_url))
    except Exception as ex:  # noqa: BLE001
        infra("run", "异常: %s" % ex)
    finally:
        if not args.keep:
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
    from tasksteps_lib import FAIL, INFRA, PASS
    log("===========")
    log("Total: %d/%d" % (PASS, PASS + FAIL))
    if INFRA:
        log("INFRA_MISSING: %d" % INFRA)
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())

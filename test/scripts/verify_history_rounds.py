# -*- coding: utf-8 -*-
"""verify_history_rounds.py —— 历史回放「逐轮正文 / 轮内顺序 / 遗留标题轮 / 空正文轮」回归闸门。

被测的四个缺陷（都来自「重新打开会话后，ae-body 里只剩 1 个 round」这个现象）：

  A. **轮内顺序颠倒** —— 旧实现在 MessageModel::listPage 里对整条消息向量做 reverse，
     把每轮的 [user, assistant] 也倒了过来 ⇒ 历史里「助手回答」排在「用户提问」**上方**。
     修法：按**轮**反序展开，轮内保持 user→assistant。

  B. **旧版「标题劫持」遗留轮进历史** —— 2026-10-19 之前的版本把「生成会话标题」当唯一任务
     单独起一轮 LLM 调用，并把那一轮当普通聊天轮写进 messagelist ⇒ 历史里多出假对话轮
     （用户直接看到模型生成标题的原始 <think>）。现行版本已把标题改成「附加要求」注入首轮，
     不再单独起轮 ⇒ 这类行只可能是历史遗留数据，读历史时整行剔除。

  C. **逐轮正文丢失** —— messagelist.result 只存**末轮**正文（累加器每轮清空，见
     midware.h 的 assistant_stream_text 说明），而实时运行时气泡是**所有执行轮**累加的
     ⇒ 长任务（几十个执行轮）重新打开后只剩最后一轮，roundlist 里 3 万多字的正文没人读。
     修法：历史回放回 roundlist 取本行各执行轮的正文/思考拼接。

  D. **助手正文为空 ⇒ 执行轮无处可挂** —— 模型整轮只调工具、一个字正文都没出时，
     messagelist.result 为空 ⇒ 消息展开层（message_model.cpp::expandTurn）只回 user 一条
     ⇒ 该行的 roundlist 轮块挂不上去（历史接口只把轮块挂 assistant 行）⇒ 前端 covered 为空
     ⇒ 每张工具卡都失去归属 ⇒ 全被堆进对话末尾的孤儿区，界面与 roundlist 完全对不上
     （用户 2026-10-25 报障：真实库 convId=51 的 65 个执行轮 / 72 张工具卡全成了孤儿）。
     修法：后端补出缺省的 assistant 行并挂上该行的全部轮块（session_store.cpp::synthAssistantMsg）。

跑法：py -3 test/scripts/verify_history_rounds.py
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 全程跑在 tmp/sbx_hist 隔离沙箱里
      （build/release 的副本 + 专用 CDP 端口 9357 + 只杀沙箱实例）。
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
from tasksteps_lib import _attach, _cmd, _eval, bad, infra, log, ok  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_hist")
CDP_PORT = 9357

# 被测会话的 conversation_id（自造，不与任何真实会话冲突）。
TEST_CID = "histrounds-test-0001"

# 旧版「标题劫持」提示词特征（与后端 session_store.cpp 的 kLegacyTitlePromptMark 逐字一致）。
LEGACY_MARK = "为本次对话生成一个"

# 种子数据：一条遗留行 + 两条真实行（真实行含多执行轮）。
# 🔴 convId 取 conversationlist.id、messageId 取 messagelist.id —— 都是**自增值**，
#    写死 1/2/3 会把数据写到别的会话/别的轮上去（第一版就踩了这个坑）。
# result 列故意只放「末轮正文」（旧口径），与 roundlist 的逐轮正文不同 ⇒ 回包里
# 能一眼看出后端走的是哪条路（聚合 or 回落 result）。
SEED_TURNS = [
    # key, user_msg, result(末轮正文), [(think, content, legacy?)]
    ("legacy", "问题乙", "<think>生成标题的思考</think>",
     [("<think>生成标题的思考</think>", "<think>生成标题的思考</think>", True)]),
    ("real_a", "问题甲", "末轮正文甲",
     [("甲的思考", "轮一正文。", False), ("", "轮二正文。", False)]),
    ("real_b", "问题丙", "末轮正文丙",
     [("", '丙的正文。\n\n<resultsummary>丙的摘要</resultsummary>\n\n```json\n'
            '{"section":"settitle","title":"丙"}\n```', False)]),
    # real_c 复刻真实长任务的**跨轮粘连**：上一轮收尾的 ``` 围栏标记与下一轮正文没有换行
    # ⇒ 拼起来是「```正文」同一行。此时若后端「先拼后剥」，stripAll 会把这一行当成
    # 「围栏结束标记行」整行删掉 ⇒ 下一轮的正文整句丢失（实测丢了末轮引导语）。
    ("real_c", "问题丁", "末轮正文丁",
     [("", '丁的前置正文。\n```json\n{"section":"tasksteps","steps":[]}\n```', False),
      ("", '丁的正文。\n\n```json\n{"section":"settitle","title":"丁"}\n```', False)]),
    # real_d 复刻用户 2026-10-25 报障的真实现场：**助手正文为空**的一轮
    #   （模型整轮只调工具、一个字正文都没出 ⇒ messagelist.result 为空）。
    #   旧实现里消息展开层只回 user 一条 ⇒ 该行的执行轮无处可挂 ⇒ 工具卡全成孤儿
    #   （「更早轮次」块里堆着 72 张卡、界面跟 roundlist 对不上）。
    #   修法：后端补出 assistant 行并挂上该行的全部轮块（session_store.cpp::synthAssistantMsg）。
    ("real_d", "问题戊", "",
     [("戊的思考", "", False), ("戊的思考", "", False)]),
]
LEGACY_SYSTEM = ("你是任务执行 Agent。用户给一个任务…\n--- 任务 ---\n"
                 "%s100字以内的会话标题，不得带标点符号。…" % LEGACY_MARK)
NORMAL_SYSTEM = "你是任务执行 Agent。用户给一个任务，你需要用工具一步步完成。…"

# 桥调用：包一层 onCppResult 抓回包（reqId 唯一），发完轮询 window.__probe。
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


def seed(db_path):
    """往未指定项目库写「遗留标题行 + 两个真实行（含多执行轮）」→ 返回 convId。"""
    now = int(time.time() * 1000)
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        cur = con.execute("SELECT conv_id FROM conversationlist WHERE conversationId=?", (TEST_CID,)).fetchone()
        if not cur:
            raise RuntimeError("conversationlist 里没有 %s（建会话那步没成功？）" % TEST_CID)
        conv_id = cur[0]
        for _key, user_msg, result, rounds in SEED_TURNS:
            cur = con.execute(
                "INSERT INTO messagelist(project_id, model_id, agent_id, conv_id, message, summary,"
                " tasksteps, result_summary, result, createtime, lastupdate, runstatus,"
                " file_changes, usage_tokens, performtk)"
                " VALUES(0,'test-model',0,?,?,'','','',?,?,?,2,'[]',0,0)",
                (conv_id, user_msg, result, now, now))
            msg_id = cur.lastrowid          # 自增 id —— roundlist.messageId 必须用真值
            for think, content, legacy in rounds:
                con.execute(
                    "INSERT INTO roundlist(project_id, conv_id, subid, msg_id, model_id,"
                    " systemmsg, usermsg, think, content, toolcalls, section, createtime,"
                    " lastupdate, usage_tokens, performtk)"
                    " VALUES(0,?,0,?,'test-model',?,'',?,?,'','',?,?,0,0)",
                    (conv_id, msg_id, LEGACY_SYSTEM if legacy else NORMAL_SYSTEM,
                     think, content, now, now))
        con.commit()
        return conv_id
    finally:
        con.close()


async def run(ws_url, timeout):
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            infra("cdp_attach", "没有 page target")
            return
        # ① 建会话（app 会顺带建出未指定项目库 + schema）
        res = await bridge_call(ws, sid, "create_session_in_project",
                                {"project_id": 0, "conversation_id": TEST_CID, "title": "历史轮次测试"},
                                req=101)
        if not res or res.get("ok") is False:
            infra("create_session", "建会话失败: %r" % (res,))
            return
        ok("create_session", "未指定项目里建出会话 %s" % TEST_CID)

        db_path = find_inbox_db()
        if not db_path:
            infra("inbox_db", "找不到未指定项目库: %s" %
                  os.path.join(SBX, ".memoc", "workspace", "*", "0", "project.db"))
            return
        ok("inbox_db", db_path)

        # ② 种数据（遗留标题行 + 两个真实行）
        try:
            conv_id = seed(db_path)
        except Exception as ex:  # noqa: BLE001
            infra("seed", "种数据失败: %s" % ex)
            return
        ok("seed", "convId=%s（遗留行 + 4 个真实行：多执行轮 / 单轮 / 跨轮粘连 / 正文为空）" % conv_id)

        # ③ 读历史
        res = await bridge_call(ws, sid, "load_session_history",
                                {"project_id": 0, "conversation_id": TEST_CID, "max_msgs": 10},
                                req=102)
        if not res or res.get("ok") is False:
            infra("load_session_history", "读历史失败: %r" % (res,))
            return
        msgs = res.get("messages") or []
        roles = [m.get("role") for m in msgs]
        log("[回包] %d 条：%s" % (len(msgs), json.dumps(
            [{"role": m.get("role"), "text": (m.get("text") or "")[:24],
              "reasoning": (m.get("reasoning") or "")[:16]} for m in msgs],
            ensure_ascii=False)))

        # A1：遗留标题轮整行不进历史（问题乙不该出现）
        if any("问题乙" in (m.get("text") or "") for m in msgs):
            bad("A1_legacy_row_dropped", "旧版标题劫持行仍出现在历史里")
        else:
            ok("A1_legacy_row_dropped", "遗留标题行已剔除")

        # A2：轮内顺序 = user 在 assistant 之前（不再是「回答在上、提问在下」）
        pairs_ok = True
        for i in range(0, len(msgs) - 1, 2):
            if msgs[i].get("role") != "user" or msgs[i + 1].get("role") != "assistant":
                pairs_ok = False
                break
        if pairs_ok and len(msgs) >= 2:
            ok("A2_round_order", "每轮 user → assistant")
        else:
            bad("A2_round_order", "轮内顺序不对：roles=%s" % roles)

        # C1：助手正文 = 该行**所有执行轮**的正文拼接（不是只有末轮）
        asst = [m for m in msgs if m.get("role") == "assistant"]
        if not asst:
            bad("C1_all_rounds_text", "没有 assistant 消息")
        elif asst[0].get("text") == "轮一正文。轮二正文。":
            ok("C1_all_rounds_text", "助手正文 = 2 个执行轮拼接（%r）" % asst[0].get("text"))
        else:
            bad("C1_all_rounds_text", "期望 '轮一正文。轮二正文。'，实际 %r" % asst[0].get("text"))

        # C2：思考块回来了（历史原本完全没有 reasoning）
        if asst and asst[0].get("reasoning") == "甲的思考":
            ok("C2_reasoning", "逐轮思考已还原（%r）" % asst[0].get("reasoning"))
        else:
            bad("C2_reasoning", "期望 reasoning='甲的思考'，实际 %r" %
                (asst[0].get("reasoning") if asst else None))

        # C3：单执行轮的行不受影响；协议标签与围栏按落库口径剥掉（与推前端一致）
        if len(asst) >= 2:
            t2 = asst[1].get("text") or ""
            if ("丙的正文。" in t2 and "<resultsummary>" not in t2 and "```json" not in t2
                    and "丙的摘要" in t2):
                ok("C3_single_round", "单执行轮行正文正确且协议标签/围栏已剥（%r）" % t2)
            else:
                bad("C3_single_round", "第二行助手正文不对：%r" % t2)
        else:
            bad("C3_single_round", "没有第二个助手消息")

        # C4：**跨轮粘连的围栏标记行**不能把下一轮正文整行带走。
        # 上一轮收尾 "```" 与下一轮正文没有换行 ⇒ 拼起来是「```正文」同一行；
        # 若后端「先拼后剥」，stripAll 会把这行当围栏结束标记行整行删掉 ⇒ 下一轮正文丢失。
        if len(asst) >= 3:
            t3 = asst[2].get("text") or ""
            if "丁的前置正文。" in t3 and "丁的正文。" in t3 and "```json" not in t3:
                ok("C4_cross_round_fence", "跨轮粘连围栏行未吞掉下一轮正文（%r）" % t3)
            else:
                bad("C4_cross_round_fence", "跨轮粘连围栏行吞掉了正文：%r" % t3)
        else:
            bad("C4_cross_round_fence", "没有第三个助手消息")

        # A3：用户原文仍在（不被遗留行剔除误伤）
        if any(m.get("role") == "user" and m.get("text") == "问题甲" for m in msgs):
            ok("A3_user_text_kept", "用户提问保留")
        else:
            bad("A3_user_text_kept", "用户提问丢了")

        # D1：**助手正文为空**的轮（纯工具轮）⇒ 回包仍要有 assistant 行 + 该行的全部执行轮块。
        #   缺了它 ⇒ 前端 covered 为空 ⇒ 每张工具卡都失去归属 ⇒ 全被堆进孤儿区（用户 2026-10-25 报障）。
        agent_msgs = [m for m in msgs
                      if m.get("role") == "assistant" and not (m.get("text") or "").strip()
                      and (m.get("rounds") or [])]
        if len(agent_msgs) != 1:
            bad("D1_agentic_round_blocks",
                "期望恰好 1 条「正文为空但带轮块」的 assistant 消息，实际 %d 条" % len(agent_msgs))
        else:
            rounds = agent_msgs[0].get("rounds") or []
            nos = [r.get("round") for r in rounds]
            consecutive = len(nos) == 2 and isinstance(nos[0], int) and nos[1] == nos[0] + 1
            think_ok = all((r.get("reasoning") or "") == "戊的思考" for r in rounds)
            if consecutive and think_ok:
                ok("D1_agentic_round_blocks",
                   "正文为空的轮仍回了 assistant 行 + %d 个轮块（轮号 %s，思考已还原）" % (len(nos), nos))
            else:
                bad("D1_agentic_round_blocks",
                    "轮块不对：轮号 %s（连续=%s）思考还原=%s" % (nos, consecutive, think_ok))
    finally:
        await ws.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--keep", action="store_true", help="跑完不关 memoc（人工看 UI）")
    args = ap.parse_args()

    log("=== verify_history_rounds（历史回放：逐轮正文 / 轮内顺序 / 遗留标题轮）===")
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        log("[FAIL] build/release/memoc.exe 不存在 —— 先跑 scripts/buildall.bat")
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
        asyncio.run(run(ws_url, 120.0))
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

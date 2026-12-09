# -*- coding: utf-8 -*-
"""verify_history_rounds_realdata.py —— 用**真实项目库**复验「历史回放逐轮正文」（只读 + 沙箱）。

为什么单独一个脚本：`verify_history_rounds.py` 用**种出来的**数据验逻辑（确定性）；
本脚本用**用户真实库**里的长任务会话验「用户反馈的那个现象真的没了」——
真实库里那条 75 个执行轮的视频app 会话，`messagelist.result` 只有 991 字符（只剩末轮），
`roundlist` 里有 3.7 万字**原文**（其中 3 万字是 tasksteps 协议块，真正散文约 1.3 千字）。
种数据验不出「真实长任务的正文量级」这件事。

断言口径（不写死字数，全部从**快照库**现算，避免阈值漂移）：
  A  历史助手正文长度 > 该行 `result`（末轮落库正文）长度 ⇒ 不止末轮；
  B  历史助手正文含**首轮**散文片段 ⇒ 第一轮真的进来了（修复前绝无此项）；
  C  历史助手正文含**末轮**散文片段 ⇒ 末轮没被剥坏；
  D  **正文为空但有执行轮**的消息行 ⇒ 回包必须有 assistant 行 + 该行的全部轮块
     （用户 2026-10-25 报障的那条：65 个执行轮 / 72 张工具卡，模型一个字的正文都没出
      ⇒ 修前整段历史只剩 2 条用户提问 + 一坨孤儿工具卡）。

安全口径：
  · **只读**用户真实库：用 SQLite backup API 做**一致快照**拷进沙箱，全程不写真实工作区；
  · 跑在 `tmp/sbx_hist_real` 隔离副本里（`build/release` 的副本 + 专用 CDP 端口 9358）；
  · 真实库不存在/没有会话时 **SKIP 退出 0**（不制造假红）。

跑法：py -3 test/scripts/verify_history_rounds_realdata.py
"""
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
SBX = os.path.join(ROOT, "tmp", "sbx_hist_real")
REAL_WS = os.path.join(SRC, ".memoc", "workspace")
CDP_PORT = 9358

# 旧版「标题劫持」提示词特征（与后端 session_store.cpp 的 kLegacyTitlePromptMark 逐字一致）：
# 命中它的轮是历史遗留数据，读历史时**整行剔除** ⇒ 不算「正文为空但有执行轮」的目标行。
LEGACY_MARK = "为本次对话生成一个"

# 真实会话（conversation_id → (project_id, 备注)）；不存在就跳过那一条。
CONVS = [
    (18, "f0a3d7b4-6318-42d7-89cf-da9f3784fb82", "75 执行轮的长任务"),
    (0, "2379529e-f0bf-4ea5-b3f7-33d9732c42ed", "含旧版标题劫持遗留轮"),
    (18, "4ecf89c4-8b4f-49f0-8d09-771b5de90f47", "普通单轮会话"),
    # 用户 2026-10-25 报障的那条：65 个执行轮 / 72 张工具卡，**模型一个字的正文都没出**
    # （messagelist.result 为空）⇒ 修前整段历史只剩 2 条用户提问 + 一坨孤儿工具卡。
    (0, "38228433-cdff-4c1b-b0d6-5aa7a7fc91c7", "正文为空的长任务（65 轮 / 72 卡）"),
]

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


# ---- 协议块定位（与 C++ section_text::collectBlockSpans 同口径：JSON 形态 + 括号平衡）----
def _is_section_start(s, i):
    if s[i] != "{":
        return False
    j = i + 1
    while j < len(s) and s[j] in " \t\r\n":
        j += 1
    if j >= len(s) or s[j] != '"':
        return False
    k = s.find('"', j + 1)
    if k < 0 or s[j + 1:k] not in ("section", "tp"):
        return False
    m = k + 1
    while m < len(s) and s[m] in " \t\r\n":
        m += 1
    return m < len(s) and s[m] == ":"


def _balanced_end(s, start):
    depth = 0
    i = start
    while i < len(s):
        ch = s[i]
        if ch == '"':
            i += 1
            while i < len(s):
                if s[i] == "\\":
                    i += 2
                    continue
                if s[i] == '"':
                    break
                i += 1
        elif ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return i + 1
        i += 1
    return -1


def _block_spans(text):
    spans = []
    i = 0
    while i < len(text):
        if text[i] == "{" and _is_section_start(text, i):
            e = _balanced_end(text, i)
            if e < 0:
                i += 1
                continue
            spans.append((i, e))
            i = e
            continue
        i += 1
    return spans


def prose_fragment(text, want=15, min_len=12):
    """取块外的一段散文片段（协议块里的字会被剥掉，不能拿它当期望值）。"""
    text = text or ""
    spans = _block_spans(text)
    cuts = [0]
    for s, e in spans:
        cuts.append(s)
        cuts.append(e)
    cuts.append(len(text))
    for k in range(0, len(cuts) - 1, 2):
        flat = " ".join(text[cuts[k]:cuts[k + 1]].split())
        if len(flat) >= min_len:
            return flat[:want]
    return ""


def read_snapshot(cid):
    """从**沙箱快照**库读该会话的 messagelist / roundlist（只读，不碰真实工作区）。"""
    for db in glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "*", "project.db")):
        try:
            s = sqlite3.connect("file:%s?mode=ro" % db.replace("\\", "/"), uri=True)
            conv = s.execute(
                "SELECT conv_id FROM conversationlist WHERE conversationId=?", (cid,)).fetchone()
            if not conv:
                s.close()
                continue
            conv_id = conv[0]
            rows = s.execute(
                "SELECT msg_id, result FROM messagelist WHERE conv_id=? ORDER BY msg_id", (conv_id,)
            ).fetchall()
            rounds = {}
            sysmarks = {}
            for mid, content, sm in s.execute(
                    "SELECT msg_id, content, systemmsg FROM roundlist WHERE conv_id=? ORDER BY round_id",
                    (conv_id,)).fetchall():
                rounds.setdefault(mid, []).append(content or "")
                sysmarks.setdefault(mid, []).append(sm or "")
            s.close()
            return {"conv_id": conv_id, "rows": rows, "rounds": rounds, "sysmarks": sysmarks}
        except sqlite3.Error:
            continue
    return None


async def bridge_call(ws, sid, cmd, args, req, timeout=30.0):
    """经 CDP 调桥命令 → 回包 dict（超时/失败返回 None）。"""
    js = _SEND_JS % {"req": req, "cmd": cmd, "args": json.dumps(args, ensure_ascii=False)}
    v, e = await _eval(ws, sid, js, req)
    if v is None:
        log("[cdp] %s 发送失败: %s" % (cmd, e))
        return None
    deadline = time.time() + timeout
    while time.time() < deadline:
        await asyncio.sleep(0.25)
        raw, e2 = await _eval(ws, sid, _POLL_JS, req + 1000)
        if e2 is None and raw:
            try:
                return json.loads(raw)
            except ValueError as ex:
                log("[cdp] 回包解析失败: %s" % ex)
                return None
    log("[cdp] %s 超时" % cmd)
    return None


def check_full_text(cid, tag, msgs):
    """长任务会话：历史助手正文必须是「所有执行轮拼接」而不是「只剩末轮」。"""
    snap = read_snapshot(cid)
    if not snap:
        log("[skip] %s：快照库里没有该会话，跳过正文量级断言" % tag)
        return
    asst = [m for m in msgs if m.get("role") == "assistant"]
    if not asst:
        bad("real_%s_full_text" % cid[:8], "%s：回包里没有 assistant 消息" % tag)
        return
    text = max((m.get("text") or "") for m in asst)
    # 该消息行的末轮落库正文（修复前历史回放只会给这个）。
    result_len = max((len(r[1] or "") for r in snap["rows"]), default=0)
    if len(text) > result_len:
        ok("real_%s_not_last_round" % cid[:8],
           "%s：历史正文 %d 字 > 末轮落库正文 %d 字（不止末轮）" % (tag, len(text), result_len))
    else:
        bad("real_%s_not_last_round" % cid[:8],
            "%s：历史正文 %d 字 ≤ 末轮落库正文 %d 字 ⇒ 只剩末轮" % (tag, len(text), result_len))
    # 首轮 / 末轮的散文片段必须都在历史正文里（协议块里的字会被剥掉，不能拿它当期望）。
    rounds = snap["rounds"].get(snap["rows"][0][0], []) if snap["rows"] else []
    if len(rounds) < 2:
        log("[skip] %s：执行轮不足 2 轮，跳过首/末轮片段断言" % tag)
        return
    for label, frag in (("first", prose_fragment(rounds[0])), ("last", prose_fragment(rounds[-1]))):
        if not frag:
            log("[skip] %s：%s 轮没有可用的散文片段" % (tag, label))
            continue
        if frag in text:
            ok("real_%s_has_%s_round" % (cid[:8], label),
               "%s：历史正文含 %s 轮散文 %r" % (tag, label, frag))
        else:
            bad("real_%s_has_%s_round" % (cid[:8], label),
                "%s：历史正文缺 %s 轮散文 %r" % (tag, label, frag))


def check_agentic_rounds(cid, tag, msgs):
    """「正文为空但有执行轮」的消息行：回包必须有 assistant 行 + 该行的全部轮块。

    缺了它 ⇒ 前端 covered 为空 ⇒ 每张工具卡都失去归属 ⇒ 全被堆进孤儿区
    （用户 2026-10-25 报障：真实库那条 65 轮 / 72 卡的会话只剩 2 条用户提问）。
    """
    snap = read_snapshot(cid)
    if not snap:
        log("[skip] %s：快照库里没有该会话，跳过空正文轮断言" % tag)
        return
    target = 0
    want = 0
    for mid, result in snap["rows"]:
        if (result or "").strip():
            continue
        # 🔴 旧版「标题劫持」遗留轮**整行剔除**（后端口径：session_store.cpp::kLegacyTitlePromptMark）
        #    ⇒ 这类行本来就不该出现在历史里，不算本断言的目标。
        marks = snap["sysmarks"].get(mid) or []
        real_rounds = sum(1 for sm in marks if LEGACY_MARK not in (sm or ""))
        if real_rounds > want:
            target = mid
            want = real_rounds
    if not target:
        log("[skip] %s：没有「正文为空但有执行轮」的消息行，跳过" % tag)
        return
    hit = None
    for m in msgs:
        if m.get("role") != "assistant":
            continue
        if len(m.get("rounds") or []) == want:
            hit = m
            break
    if hit is None:
        bad("real_%s_agentic_blocks" % cid[:8],
            "%s：正文为空的行（%d 个执行轮）没有对应的 assistant 轮块 ⇒ 工具卡会全成孤儿"
            % (tag, want))
        return
    ok("real_%s_agentic_blocks" % cid[:8],
       "%s：正文为空的行回了 assistant 行 + %d 个轮块（轮号 %s）"
       % (tag, want, [r.get("round") for r in hit.get("rounds") or []][:8]))


async def run(ws_url):
    import websockets
    ws = await websockets.connect(ws_url, max_size=32 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            infra("cdp_attach", "没有 page target")
            return
        for i, (pid, cid, tag) in enumerate(CONVS):
            res = await bridge_call(ws, sid, "load_session_history",
                                   {"project_id": pid, "conversation_id": cid, "max_msgs": 20},
                                   req=200 + i)
            if not res or res.get("ok") is False:
                log("[skip] %s：会话不存在或读失败（%r）" % (tag, res))
                continue
            msgs = res.get("messages") or []
            if not msgs:
                log("[skip] %s：回包为空" % tag)
                continue
            total = sum(len(m.get("text") or "") for m in msgs)
            think = sum(len(m.get("reasoning") or "") for m in msgs)
            log("[%s] %d 条消息，正文合计 %d 字，思考合计 %d 字" % (tag, len(msgs), total, think))
            for m in msgs:
                t = (m.get("text") or "")
                log("    %-9s %6d 字  %s" % (m.get("role"), len(t), t[:40].replace("\n", " ")))
            order_ok = all(msgs[j].get("role") == "user" and msgs[j + 1].get("role") == "assistant"
                            for j in range(0, len(msgs) - 1, 2))
            if order_ok:
                ok("real_%s_order" % cid[:8], "%s：轮内 user→assistant" % tag)
            else:
                bad("real_%s_order" % cid[:8], "%s：轮内顺序不对 %s"
                    % (tag, [m.get("role") for m in msgs]))
            if "75 执行轮" in tag:
                check_full_text(cid, tag, msgs)
            check_agentic_rounds(cid, tag, msgs)
    finally:
        await ws.close()


def main():
    log("=== verify_history_rounds_realdata（真实 project.db 只读快照 + 沙箱）===")
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        log("[skip] build/release/memoc.exe 不存在")
        return 0
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    n = snapshot_project_dbs()
    log("[sandbox] 已快照 %d 个真实 project.db 进沙箱" % n)
    if n == 0:
        log("[skip] 真实 project.db 不存在（还没在真实 app 里用过项目）")
        return 0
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
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
    from tasksteps_lib import FAIL, INFRA, PASS
    log("===========")
    log("Total: %d/%d" % (PASS, PASS + FAIL))
    if INFRA:
        log("INFRA_MISSING: %d" % INFRA)
    return 1 if FAIL else 0


def snapshot_project_dbs():
    """把真实 workspace 的 project.db 做一致快照拷进沙箱（backup API ⇒ 含 WAL 内容）。"""
    n = 0
    for src in glob.glob(os.path.join(REAL_WS, "*", "*", "project.db")):
        rel = os.path.relpath(src, REAL_WS)
        dst = os.path.join(SBX, ".memoc", "workspace", rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        try:
            s = sqlite3.connect("file:%s?mode=ro" % src.replace("\\", "/"), uri=True)
            d = sqlite3.connect(dst)
            try:
                s.backup(d)
                n += 1
            finally:
                s.close()
                d.close()
        except sqlite3.Error as ex:
            log("[snapshot] 跳过 %s: %s" % (src, ex))
    return n


if __name__ == "__main__":
    sys.exit(main())

# -*- coding: utf-8 -*-
"""verify_queue_bridge.py —— 会话级用户消息队列的 7 个桥命令 + 会话模型 mid 往返闸门。
覆盖：入队/列表/改文案/标记/删除/窥探/请后端消费的桥契约（入队不插队、窥探不删行）+ conversationlist.config 里 model_id 是 JSON 数字。
跑法：py -3 test/scripts/verify_queue_bridge.py（沙箱 tmp/sbx_qbridge + 专用 CDP 端口 9397；绝不碰用户真实工作区）。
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

# 🔴 Windows 控制台默认 GBK 代码页(936) ⇒ 打印中文/特殊符号会抛 UnicodeEncodeError
#   ⇒ 崩溃点在 print 而不在断言（断言全过也白搭）⇒ 统一降级错误处理（只改 errors，不改编码）。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(errors="replace")
    except Exception:
        pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_qbridge")
CDP_PORT = 9397

CID = "queue-bridge-test"
TITLE = "队列桥测试"
MID_A = 5
MID_B = 7
TXT_A = "队列第一条"
TXT_B = "队列第二条"
TXT_A2 = "队列第一条（改）"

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
_TYPE_JS = ("(() => { const p = window.__probe; return p ? "
            "JSON.stringify({t: typeof p.model_id, v: p.model_id}) : null; })()")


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


async def bridge_typeof(ws, sid, req):
    """回包里 model_id 的 JS typeof + 值（证是 number 而不是字符串）。"""
    raw, _ = await _eval(ws, sid, _TYPE_JS, req)
    if not raw:
        return None
    try:
        return json.loads(raw)
    except Exception:  # noqa: BLE001
        return None


def qargs(**kw):
    """队列命令公共入参（project_id=0 未指定项目 + 会话 TEXT sid）。"""
    d = {"project_id": 0, "conversation_id": CID}
    d.update(kw)
    return d


def find_inbox_dbs():
    """沙箱里未指定项目库 <sbx>/.memoc/workspace/<ws>/0/project.db（全部候选）。"""
    return sorted(glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "0", "project.db")))


def db_pick_session(cid):
    """找出装着该会话的沙箱 project.db → (库路径, 会话行号)；找不到返回 (None, 0)。"""
    for path in find_inbox_dbs():
        try:
            con = sqlite3.connect(path, timeout=20)
            try:
                row = con.execute("SELECT conv_id FROM conversationlist WHERE conversationId=?",
                                  (cid,)).fetchone()
            finally:
                con.close()
            if row:
                return path, row[0]
        except sqlite3.Error:
            continue
    return None, 0


def queue_rows_db(db_path, conv_row_id):
    """直查 messagequeuelist：id/mid/msgtype/msgflag/message/createts/lastupdate/sort。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return con.execute(
            "SELECT msgqueue_id, mid, msgtype, msgflag, message, createts, lastupdate, sort"
            " FROM messagequeuelist WHERE project_id=0 AND conv_id=? ORDER BY sort ASC, msgqueue_id ASC",
            (conv_row_id,)).fetchall()
    finally:
        con.close()


def session_config_db(db_path, cid):
    """直查 conversationlist.config 原文（JSON 文本）。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        row = con.execute("SELECT config FROM conversationlist WHERE conversationId=?",
                          (cid,)).fetchone()
        return row[0] if row else ""
    finally:
        con.close()


def check_rows(rows, names, expect_msgs, expect_mids):
    """核对队列行：条数 / 顺序 / sort / msgtype+msgflag / 时间戳 / mid。"""
    nm_count, nm_order, nm_sort, nm_type, nm_ts, nm_mid = names
    if len(rows) != len(expect_msgs):
        bad(nm_count, "行数 %d ≠ 期望 %d：%r" % (len(rows), len(expect_msgs), rows))
        return False
    ok(nm_count, "队列 %d 行" % len(rows))
    msgs = [r.get("message") for r in rows]
    if msgs == expect_msgs:
        ok(nm_order, "顺序 = 入队顺序（不插队）：%s" % msgs)
    else:
        bad(nm_order, "顺序 %s ≠ %s" % (msgs, expect_msgs))
    sorts = [r.get("sort") for r in rows]
    if sorts == list(range(1, len(rows) + 1)):
        ok(nm_sort, "sort 依次 1..%d：%s" % (len(rows), sorts))
    else:
        bad(nm_sort, "sort %s ≠ 1..%d" % (sorts, len(rows)))
    types = [r.get("msgtype") for r in rows]
    flags = [r.get("msgflag") for r in rows]
    if types == [1] * len(rows) and all(f in (0, 1) for f in flags):
        ok(nm_type, "msgtype 全 1，msgflag=%s" % flags)
    else:
        bad(nm_type, "msgtype=%s msgflag=%s" % (types, flags))
    ts_ok = all(isinstance(r.get("createts"), int) and r.get("createts") > 0
                and isinstance(r.get("lastupdate"), int) and r.get("lastupdate") > 0
                for r in rows)
    if ts_ok:
        ok(nm_ts, "createts/lastupdate 均 > 0")
    else:
        bad(nm_ts, "时间戳异常：%r" % ([(r.get("createts"), r.get("lastupdate")) for r in rows],))
    mids = [r.get("mid") for r in rows]
    if mids == expect_mids:
        ok(nm_mid, "mid 与入队一致：%s" % mids)
    else:
        bad(nm_mid, "mid %s ≠ %s" % (mids, expect_mids))
    return True


async def step_create(ws, sid, req):
    """建会话（pid=0 ⇒ 落「未指定项目」库）。"""
    res = await bridge_call(ws, sid, "create_session_in_project",
                            {"project_id": 0, "conversation_id": CID, "title": TITLE}, req)
    if not res or res.get("ok") is not True:
        bad("A_create_session", "建会话失败: %r" % (res,))
        return False
    ok("A_create_session", "建出会话 %s（未指定项目库）" % CID)
    return True


async def step_add(ws, sid, req):
    """入队两条 → 返回两条的队列行 id。"""
    ids = []
    for i, (mid, txt) in enumerate(((MID_A, TXT_A), (MID_B, TXT_B))):
        res = await bridge_call(ws, sid, "queue_add",
                                qargs(mid=mid, msgtype=1, message=txt), req + i * 10)
        if not res or res.get("ok") is not True or not isinstance(res.get("id"), int):
            bad("B_add_ok", "第 %d 次 queue_add 失败: %r" % (i + 1, res))
            return []
        ids.append(res["id"])
    ok("B_add_ok", "两次 queue_add 都 ok")
    if ids[1] > ids[0] > 0:
        ok("B_add_ids", "队列行 id 递增且 >0：%d → %d" % (ids[0], ids[1]))
    else:
        bad("B_add_ids", "队列行 id 未递增：%s" % ids)
    return ids


async def step_list(ws, sid, req):
    """列队列 → rows 数组（失败返回空表）。"""
    res = await bridge_call(ws, sid, "queue_list", qargs(), req)
    if not res or res.get("ok") is not True:
        bad("C_list_ok", "queue_list 失败: %r" % (res,))
        return []
    return res.get("rows") or []


async def step_update(ws, sid, req, ids):
    """改队首文案 → 复核文案变了、id/sort 不动。"""
    res = await bridge_call(ws, sid, "queue_update",
                            qargs(id=ids[0], message=TXT_A2), req)
    if not res or res.get("ok") is not True:
        bad("D_update_ok", "queue_update 失败: %r" % (res,))
        return []
    ok("D_update_ok", "改写队首文案成功")
    rows = await step_list(ws, sid, req + 10)
    if not rows:
        return []
    head = rows[0]
    if head.get("message") == TXT_A2:
        ok("D_update_text", "队首 message 已改：%s" % TXT_A2)
    else:
        bad("D_update_text", "队首 message %r ≠ %r" % (head.get("message"), TXT_A2))
    if head.get("id") == ids[0] and head.get("sort") == 1:
        ok("D_update_sort_stable", "改文案不动 id/sort（仍是队首 sort=1）")
    else:
        bad("D_update_sort_stable", "id/sort 被改动：id=%r sort=%r"
            % (head.get("id"), head.get("sort")))
    return rows


async def step_set_flag(ws, sid, req, ids):
    """第二条置 msgflag=1（插入模式）→ 复核列表里生效。"""
    res = await bridge_call(ws, sid, "queue_set_flag",
                            qargs(id=ids[1], msgflag=1), req)
    if not res or res.get("ok") is not True:
        bad("E_set_flag_ok", "queue_set_flag 失败: %r" % (res,))
        return []
    ok("E_set_flag_ok", "第二条置 msgflag=1 成功")
    rows = await step_list(ws, sid, req + 10)
    if len(rows) < 2:
        bad("E_flag_in_list", "列表只剩 %d 行" % len(rows))
        return rows
    if rows[1].get("msgflag") == 1:
        ok("E_flag_in_list", "第二条 msgflag=1")
    else:
        bad("E_flag_in_list", "第二条 msgflag=%r ≠ 1" % rows[1].get("msgflag"))
    return rows


async def step_take(ws, sid, req, ids):
    """窥探队列：队首普通项 + 全部插入项。"""
    res = await bridge_call(ws, sid, "queue_take", qargs(), req)
    if not res or res.get("ok") is not True:
        bad("F_take_ok", "queue_take 失败: %r" % (res,))
        return
    ok("F_take_ok", "queue_take 回包 ok")
    got_ids = res.get("ids") or []
    if sorted(got_ids) == sorted(ids):
        ok("F_take_ids", "ids 含队首普通项 + 插入项：%s" % got_ids)
    else:
        bad("F_take_ids", "ids %s ≠ %s" % (got_ids, ids))
    if res.get("message") == TXT_A2:
        ok("F_take_message", "message = 队首普通项文本")
    else:
        bad("F_take_message", "message %r ≠ %r" % (res.get("message"), TXT_A2))
    if res.get("inserts") == TXT_B:
        ok("F_take_inserts", "inserts = 插入项文本")
    else:
        bad("F_take_inserts", "inserts %r ≠ %r" % (res.get("inserts"), TXT_B))
    if res.get("mid") == MID_A:
        ok("F_take_mid", "mid = 队首普通项的 mid（%d）" % MID_A)
    else:
        bad("F_take_mid", "mid %r ≠ %d" % (res.get("mid"), MID_A))


async def step_take_no_delete(ws, sid, req, ids):
    """窥探是只读的：再列一次仍是两条。"""
    rows = await step_list(ws, sid, req)
    got = sorted(r.get("id") for r in rows)
    if len(rows) == 2 and got == sorted(ids):
        ok("G_take_no_delete", "queue_take 是只读窥探：队列仍是 2 行")
    else:
        bad("G_take_no_delete", "队列剩 %d 行（ids=%s）" % (len(rows), got))


async def step_delete_first(ws, sid, req, ids):
    """删掉队首普通项 → 复核只剩那条 msgflag=1 的。"""
    res = await bridge_call(ws, sid, "queue_delete", qargs(id=ids[0]), req)
    if not res or res.get("ok") is not True:
        bad("H_delete_ok", "queue_delete 失败: %r" % (res,))
        return []
    ok("H_delete_ok", "删掉队首成功")
    rows = await step_list(ws, sid, req + 10)
    if len(rows) == 1:
        ok("H_list_left_one", "删后剩 1 行")
    else:
        bad("H_list_left_one", "删后剩 %d 行" % len(rows))
    if rows and rows[0].get("msgflag") == 1:
        ok("H_left_is_insert", "剩下那条是 msgflag=1 的插入项")
    else:
        bad("H_left_is_insert", "剩余行 msgflag=%r" % (rows[0].get("msgflag") if rows else None))
    return rows


async def step_take_only_insert(ws, sid, req):
    """队列只剩插入项时，窥探不起新轮 ⇒ ids/message/inserts 全空。"""
    res = await bridge_call(ws, sid, "queue_take", qargs(), req)
    if not res or res.get("ok") is not True:
        bad("H_take_only_insert", "queue_take 失败: %r" % (res,))
        return
    ids = res.get("ids") or []
    if not ids and not (res.get("message") or "") and not (res.get("inserts") or ""):
        ok("H_take_only_insert", "只剩插入项时 ids/message/inserts 全空（不起新轮）")
    else:
        bad("H_take_only_insert", "只剩插入项却回了 ids=%s message=%r inserts=%r"
            % (ids, res.get("message"), res.get("inserts")))


async def step_delete_rest(ws, sid, req, ids):
    """删掉最后一条 + 删不存在的 id → 复核。"""
    res = await bridge_call(ws, sid, "queue_delete", qargs(id=ids[1]), req)
    if not res or res.get("ok") is not True:
        bad("I_delete_all_ok", "queue_delete 失败: %r" % (res,))
        return
    ok("I_delete_all_ok", "删掉最后一条成功")
    rows = await step_list(ws, sid, req + 10)
    if len(rows) == 0:
        ok("I_list_empty", "队列已清空")
    else:
        bad("I_list_empty", "队列还剩 %d 行" % len(rows))
    res2 = await bridge_call(ws, sid, "queue_delete", qargs(id=999999), req + 20)
    if res2 and res2.get("ok") is False:
        ok("I_delete_missing_false", "删不存在的 id → ok:false（msg=%r）" % res2.get("msg"))
    else:
        bad("I_delete_missing_false", "删不存在的 id 回包 %r" % (res2,))


async def step_pump_empty(ws, sid, req):
    """queue_pump：队列空 ⇒ 不起轮（started/running 都是 false）。"""
    res = await bridge_call(ws, sid, "queue_pump", qargs(), req)
    if not res or res.get("ok") is not True:
        bad("I_pump_ok", "queue_pump 失败: %r" % (res,))
        return
    ok("I_pump_ok", "queue_pump 回包 ok")
    if res.get("started") is False and res.get("running") is False:
        ok("I_pump_idle", "队列空时 queue_pump 不起轮（started=false running=false）")
    else:
        bad("I_pump_idle", "队列空却起了轮: %r" % (res,))


def step_db_rows(db_path, conv_row_id, bridge_rows):
    """直查沙箱库：行数与桥回包一致，且每行 message/mid/sort/msgflag 逐字段相同。"""
    rows = queue_rows_db(db_path, conv_row_id)
    if len(rows) != len(bridge_rows):
        bad("J_db_rows_count", "库里 %d 行 ≠ 桥回包 %d 行" % (len(rows), len(bridge_rows)))
        return False
    ok("J_db_rows_count", "直查 messagequeuelist：%d 行" % len(rows))
    same = True
    for r, b in zip(rows, bridge_rows):
        if (r[0] != b.get("id") or r[1] != b.get("mid") or r[3] != b.get("msgflag")
                or r[4] != b.get("message") or r[7] != b.get("sort")):
            same = False
            break
    if same:
        ok("J_db_row_match", "库行 id/mid/msgflag/message/sort 与桥回包逐字段一致")
    else:
        bad("J_db_row_match", "库行 %r vs 桥回包 %r" % (rows, bridge_rows))
    return True


def step_db_final(db_path, conv_row_id):
    """删完后直查：库里 messagequeuelist 0 行。"""
    rows = queue_rows_db(db_path, conv_row_id)
    if len(rows) == 0:
        ok("J_db_final_empty", "删完后直查 messagequeuelist 0 行")
    else:
        bad("J_db_final_empty", "删完后库里还剩 %d 行：%r" % (len(rows), rows))


async def step_errors(ws, sid, req):
    """错误分支：不存在的会话 / 非法 msgflag / 空 message。"""
    res = await bridge_call(ws, sid, "queue_add",
                            {"project_id": 0, "conversation_id": "no-such-conv-404",
                             "mid": MID_A, "msgtype": 1, "message": "不该落库"}, req)
    if res and res.get("ok") is False:
        ok("K_add_unknown_conv_false", "不存在的 conversation_id → ok:false（reason=%r）"
           % res.get("reason"))
    else:
        bad("K_add_unknown_conv_false", "回包 %r" % (res,))
    res = await bridge_call(ws, sid, "queue_set_flag",
                            qargs(id=1, msgflag=2), req + 10)
    if res and res.get("ok") is False:
        ok("K_flag_invalid_false", "msgflag=2 → ok:false（msg=%r）" % res.get("msg"))
    else:
        bad("K_flag_invalid_false", "回包 %r" % (res,))
    res = await bridge_call(ws, sid, "queue_update",
                            qargs(id=1, message=""), req + 20)
    if res and res.get("ok") is False:
        ok("K_update_empty_msg_false", "空 message → ok:false（msg=%r）" % res.get("msg"))
    else:
        bad("K_update_empty_msg_false", "回包 %r" % (res,))
    res = await bridge_call(ws, sid, "queue_pump",
                            {"project_id": 0, "conversation_id": "no-such-conv-404"}, req + 30)
    if res and res.get("ok") is False:
        ok("K_pump_unknown_conv_false", "queue_pump 不存在的 conversation_id → ok:false（reason=%r）"
           % res.get("reason"))
    else:
        bad("K_pump_unknown_conv_false", "回包 %r" % (res,))


async def step_model(ws, sid, req, db_path):
    """会话模型 mid 往返：set_session_model → load_session_draft → 直查 config JSON。"""
    res = await bridge_call(ws, sid, "set_session_model",
                            qargs(model_ref=MID_A), req)
    if not res or res.get("ok") is not True:
        bad("L_set_model_ok", "set_session_model 失败: %r" % (res,))
        return
    if res.get("model_id") == MID_A and res.get("conversation_id") == CID:
        ok("L_set_model_ok", "set_session_model 回包 model_id=%d" % res.get("model_id"))
    else:
        bad("L_set_model_ok", "回包 %r" % (res,))
    res = await bridge_call(ws, sid, "load_session_draft", qargs(), req + 10)
    if not res or res.get("ok") is not True:
        bad("L_draft_ok", "load_session_draft 失败: %r" % (res,))
        return
    t = await bridge_typeof(ws, sid, req + 20)
    if t and t.get("t") == "number" and t.get("v") == MID_A:
        ok("L_draft_mid_number", "load_session_draft.model_id 是 JS number（%d）" % MID_A)
    else:
        bad("L_draft_mid_number", "typeof/值 = %r" % (t,))
    cfg = session_config_db(db_path, CID)
    try:
        obj = json.loads(cfg)
    except Exception as ex:  # noqa: BLE001
        bad("L_db_model_id_number", "config 不是合法 JSON: %s（原文 %r）" % (ex, cfg))
        return
    mid = obj.get("model_id")
    if isinstance(mid, int) and not isinstance(mid, bool) and mid == MID_A:
        ok("L_db_model_id_number", "config 里 model_id 是 JSON 数字 %d（原文 %s）" % (mid, cfg))
    else:
        bad("L_db_model_id_number", "config.model_id=%r（type=%s）原文 %s"
            % (mid, type(mid).__name__, cfg))


async def run(ws_url):
    """连上 CDP → 跑完 A..L 全套断言。"""
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            infra("cdp_attach", "没有 page target")
            return
        if not await step_create(ws, sid, 101):
            return
        db_path, conv_row = db_pick_session(CID)
        if not db_path:
            infra("find_db", "沙箱里找不到带 %s 的未指定项目库" % CID)
            return
        ok("A_find_db", "沙箱库 %s（会话行号 %d）" % (db_path, conv_row))
        ids = await step_add(ws, sid, 110)
        if len(ids) != 2:
            return
        rows = await step_list(ws, sid, 130)
        check_rows(rows, ("C_rows_count", "C_order", "C_sort", "C_msgtype_msgflag",
                          "C_ts", "C_mid"), [TXT_A, TXT_B], [MID_A, MID_B])
        rows = await step_update(ws, sid, 140, ids)
        rows = await step_set_flag(ws, sid, 150, ids)
        step_db_rows(db_path, conv_row, rows)
        await step_take(ws, sid, 160, ids)
        await step_take_no_delete(ws, sid, 170, ids)
        await step_delete_first(ws, sid, 180, ids)
        await step_take_only_insert(ws, sid, 190)
        await step_delete_rest(ws, sid, 200, ids)
        step_db_final(db_path, conv_row)
        await step_pump_empty(ws, sid, 205)
        await step_errors(ws, sid, 210)
        await step_model(ws, sid, 220, db_path)
    finally:
        await ws.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--keep", action="store_true", help="跑完不关 memoc（人工看 UI）")
    args = ap.parse_args()
    log("=== verify_queue_bridge（队列 7 桥命令 + 会话模型 mid 往返）===")
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        log("[FAIL] build/release/memoc.exe 不存在 —— 先跑 scripts/build.ps1 -Target all -Config Release")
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

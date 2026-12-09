# -*- coding: utf-8 -*-
"""verify_round_error.py —— 「本轮错误信息」落 roundlist.error + 无完成信号时不当完成。

被测行为（用户原话，2026-10-26）：
  「messageid 46 又断了。看不到任何错误。1. 你先把错误信息也放到 roundlist 中。增加一个列来保存。
    2. 分析一下是什么错误导致的暂停。这次还是上下文压缩后中断。」

现场根因（message 46 / round 206，取证见 doc/development/index.md v1.48.5）：
  HTTP 200、finish_reason=stop、**零工具调用**；模型把上下文里的压缩摘要**原样重写了一遍**
  当最终回答（相似度 0.97）⇒ agent 判「本轮没工具调用 = 任务做完了」⇒ 静默收口 ⇒ 用户看不到任何错误。

🔴 v1.48.6 起「复读压缩摘要」不再单独判失败（特例已删）：它只是「零工具调用且无完成信号」的
  一个实例 ⇒ 走通用规则（未完成 ⇒ 续一轮 ⇒ 连续 N 轮无信号 ⇒ 判失败）。

被测口径：
  A. DDL 真源：roundlist 有 error 列 + 老库补列条目都在（老库重开即自动对齐）。
  B. 运行期：沙箱 project.db 的 roundlist 真有 error 列（DDL / 迁移都生效）。
  C. 复读压缩摘要 ⇒ **不当完成** ⇒ 续轮 ⇒ 连续无完成信号 ⇒ done 回包 ok=false + 错误文案
     + roundlist.error 有内容 + 排队消息不被消费（任务没做完 ⇒ 排队消息不许抢占）+ oplogs 有记录。
  D. LLM 调用失败（注入 500）⇒ roundlist.error 有内容（原始失败原因）。
  E. 正常轮（带 <resultsummary>）⇒ roundlist.error **为空**（不写这一列，别把正常轮也标成失败）。

跑法：py -3 test/scripts/verify_round_error.py
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 全程跑在 tmp/sbx_rounderr
      隔离沙箱里（build/release 的副本 + 专用 CDP 端口 9400 + 只杀沙箱实例）。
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
SBX = os.path.join(ROOT, "tmp", "sbx_rounderr")
SCHEMA_SRC = os.path.join(ROOT, "src", "storage", "model", "schema", "project_schema.h")
# 🔴 绝不能用 9222（用户正式实例的默认 CDP 端口）⇒ 沙箱一律用专用端口。
CDP_PORT = 9400

CID = "round-error-test-1"
MSG_HEAD = "队列里排队的那条消息"
# 正常一轮：正文带 <resultsummary>（显式完成标记）⇒ 这一轮就是「任务完成」。
REPLY = "这一轮的助手正文。\n<resultsummary>已经做完了。</resultsummary>"
# 复读压缩摘要的假正文：形态与现场一致（以 "<compressed " 开头、零工具调用、无完成标记）。
# 🔴 v1.48.6 起，「复读压缩摘要」不再单独判失败：它只是「零工具调用且无完成信号」的一个实例
#    ⇒ 走通用规则（未完成 ⇒ 续一轮 ⇒ 连续 N 轮无信号 ⇒ 判失败）。
ECHO = "<compressed id=1-9>\n【上下文摘要】\n**任务状态**\n- 剩余待扩写短章节：15章\n</compressed>"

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


def round_rows(db_path, conv):
    """本会话的普通轮（rtype=0）：轮号 + 错误信息。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return con.execute(
            "SELECT round_id, round_no, error, content FROM roundlist "
            "WHERE conv_id=? AND rtype=0 ORDER BY round_id", (conv,)).fetchall()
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


def table_columns(db_path, table):
    """某表的列名集合。"""
    con = sqlite3.connect(db_path, timeout=20)
    try:
        con.execute("PRAGMA busy_timeout=20000")
        return set(r[1] for r in con.execute("PRAGMA table_info(%s)" % table))
    finally:
        con.close()


def check_schema_source():
    """DDL 真源里有 error 列 + 老库补列条目（**按列名**断言，不写死 schema 版本号）。"""
    if not os.path.exists(SCHEMA_SRC):
        infra("schema_src", "找不到 schema 真源 %s" % SCHEMA_SRC)
        return
    txt = open(SCHEMA_SRC, "r", encoding="utf-8").read()
    if "error         TEXT    NOT NULL DEFAULT ''" in txt:
        ok("schema_ddl", "DDL 真源里 roundlist 有 error 列")
    else:
        bad("schema_ddl", "DDL 真源里 roundlist 没有 error 列")
    if '{"roundlist", "error", "TEXT NOT NULL DEFAULT \'\'"}' in txt:
        ok("schema_migration", "老库补列条目里有 roundlist.error（老库重开即自动对齐）")
    else:
        bad("schema_migration", "老库补列条目里没有 roundlist.error")


# 🔴 **旧 schema** 的 roundlist（= 加 error 列之前的样子）—— 用来验「老库补列」这条路真的能跑。
#    不能只验新库（新库走 DDL 直接建齐）⇒ 老库那条 ALTER 路径必须单独验。
_OLD_ROUNDLIST_DDL = """
CREATE TABLE IF NOT EXISTS roundlist (
  round_id           INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id   INTEGER NOT NULL,
  conv_id       INTEGER NOT NULL,
  subid        INTEGER NOT NULL DEFAULT 0,
  msg_id    INTEGER NOT NULL DEFAULT 0,
  round_no     INTEGER NOT NULL DEFAULT 0,
  rtype        INTEGER NOT NULL DEFAULT 0,
  model_id     TEXT    NOT NULL DEFAULT '',
  systemmsg    TEXT    NOT NULL DEFAULT '',
  usermsg      TEXT    NOT NULL DEFAULT '',
  insert_msg   TEXT    NOT NULL DEFAULT '',
  compressed_ctx TEXT  NOT NULL DEFAULT '',
  think        TEXT    NOT NULL DEFAULT '',
  content      TEXT    NOT NULL DEFAULT '',
  toolcalls    TEXT    NOT NULL DEFAULT '',
  section      TEXT    NOT NULL DEFAULT '',
  usage        TEXT    NOT NULL DEFAULT '',
  createtime   INTEGER NOT NULL,
  lastupdate   INTEGER NOT NULL,
  usage_tokens INTEGER NOT NULL DEFAULT 0,
  performtk    REAL    NOT NULL DEFAULT 0
);
"""


def seed_old_schema_db(reg_path, sbx):
    """在沙箱里放一个**旧 schema**（roundlist 没有 error 列）的项目库。

    app 启动时打开它 ⇒ 走「老库补列」路径（ALTER TABLE roundlist ADD COLUMN error …）。
    返回库路径；放不了返回 None。
    """
    ws = 1
    try:
        con = sqlite3.connect(reg_path, timeout=20)
        try:
            row = con.execute("SELECT workspace_id FROM projectlist ORDER BY project_id LIMIT 1").fetchone()
            if row:
                ws = int(row[0])
        finally:
            con.close()
    except Exception:  # noqa: BLE001
        pass
    d = os.path.join(sbx, ".memoc", "workspace", str(ws), "0")
    os.makedirs(d, exist_ok=True)
    db = os.path.join(d, "project.db")
    con = sqlite3.connect(db, timeout=20)
    try:
        con.executescript(_OLD_ROUNDLIST_DDL)
        con.commit()
    finally:
        con.close()
    return db


async def setup_session(ws, sid):
    """建会话：库行（create_session_in_project）+ 运行时会话（create_session）。"""
    res = await bridge_call(ws, sid, "create_session_in_project",
                            {"project_id": 0, "conversation_id": CID, "title": "轮次错误信息测试"},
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


async def wait_until(fn, timeout=90.0, step=1.0):
    """轮询直到 fn() 返回真值（或超时返回 None）—— 不靠固定 sleep。"""
    deadline = time.time() + timeout
    while time.time() < deadline:
        v = fn()
        if v:
            return v
        await asyncio.sleep(step)
    return None


def check_failed(done, db, conv, tag, expect_keyword):
    """失败收口三件套：done ok=false + 错误文案 + roundlist.error 有内容。"""
    if done is None:
        infra("%s_done" % tag, "没等到 done 回包")
        return
    if done.get("ok") is False:
        ok("%s_failed" % tag, "本轮异常 ⇒ done 回包 ok=false（不是「已完成」）")
    else:
        bad("%s_failed" % tag, "本轮异常却报完成，done=%r" % (done,))
    msg = str(done.get("msg") or "")
    if expect_keyword in msg:
        ok("%s_msg" % tag, "done 回包带失败原因：%s" % msg[:90])
    else:
        bad("%s_msg" % tag, "done 回包没有失败原因（期望含 %r）：%r" % (expect_keyword, done))
    rows = round_rows(db, conv)
    hit = [r for r in rows if expect_keyword in (r[2] or "")]
    if hit:
        ok("%s_round_error" % tag, "roundlist.error 写进了本轮错误（轮号 %s）" % hit[-1][1])
    else:
        bad("%s_round_error" % tag, "roundlist.error 没有本轮错误：%r" % ([(r[1], r[2]) for r in rows],))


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

        cols = table_columns(db, "roundlist")
        if "error" in cols:
            ok("db_column", "沙箱 project.db 的 roundlist 真有 error 列（DDL / 迁移都生效）")
        else:
            bad("db_column", "沙箱 project.db 的 roundlist 没有 error 列：%r" % (sorted(cols),))

        # ---- 场景 1：正常一轮 ⇒ error 列为空（别把正常轮标成失败）----
        mock.reply = REPLY
        mock.fail_at = set()
        mock.reset_requests()
        done0 = await send_round(ws, sid, "正常的一轮", req=120)
        if done0 is None:
            infra("normal_done", "没等到正常轮的 done 回包")
            return
        if done0.get("ok") is True:
            ok("normal_ok", "正常一轮按正常完成收口")
        else:
            bad("normal_ok", "正常一轮却失败，done=%r" % (done0,))
        rows0 = round_rows(db, conv)
        if any((r[2] or "") for r in rows0):
            bad("normal_no_error", "正常轮的 roundlist.error 不该有内容：%r" % ([(r[1], r[2]) for r in rows0],))
        else:
            ok("normal_no_error", "正常轮的 roundlist.error 为空（这一列只记异常）")

        # ---- 场景 2：模型复读压缩摘要（零工具调用 + 无完成标记）⇒ 未完成 ⇒ 续轮 ⇒ 判失败 ----
        mock.reply = ECHO
        mock.fail_at = set()
        mock.reset_requests()
        id_head = await enqueue(ws, sid, MSG_HEAD, req=130)
        if not id_head:
            infra("queue_add", "入队失败")
            return
        done = await send_round(ws, sid, "复读压缩摘要的一轮", req=140)
        check_failed(done, db, conv, "echo", "未调用任何工具")
        qrows = queue_rows(db, conv)
        if any(MSG_HEAD in (r[2] or "") for r in qrows):
            ok("echo_queue_kept", "任务没做完 ⇒ 排队消息没被消费（队列仍有 %d 行）" % len(qrows))
        else:
            bad("echo_queue_kept", "排队消息被消费了（队列剩 %r）" % (qrows,))
        errs = error_logs(db, conv)
        if any("未调用任何工具" in (c or "") for _, c in errs):
            ok("echo_oplog", "oplogs 里有 error 级记录（能查哪一轮失败）")
        else:
            bad("echo_oplog", "oplogs 没有失败记录：%r" % (errs,))
        if len(mock.requests or []) >= 2:
            ok("echo_retried", "复读后没当完成收口，而是续了一轮（mock 收到 %d 次请求）" % len(mock.requests))
        else:
            bad("echo_retried", "复读后直接收口了（mock 只收到 %d 次请求）" % len(mock.requests or []))

        # ---- 场景 3：LLM 调用失败（注入 500）⇒ roundlist.error 记原始失败原因 ----
        mock.reply = REPLY
        mock.fail_at = {0, 1}
        mock.reset_requests()
        done2 = await send_round(ws, sid, "注入 500 的一轮", req=150)
        check_failed(done2, db, conv, "llm", "LLM 调用失败")
    finally:
        await ws.close()


def main():
    log("=== verify_round_error（本轮错误信息落 roundlist.error / 复读压缩摘要判失败）===")
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        log("[FAIL] build/release/memoc.exe 不存在 —— 先跑 scripts/build.ps1 -Config Release")
        return 1
    check_schema_source()
    mock = mock_llm_lib.MockLlm(REPLY)
    mock.start()
    try:
        reg = sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
        # 🔴 放一个**旧 schema** 的项目库（roundlist 没有 error 列）⇒ app 启动即走补列路径。
        old_db = seed_old_schema_db(reg, SBX)
        if old_db and "error" in table_columns(old_db, "roundlist"):
            bad("old_db_seeded", "旧 schema 库放歪了（本该没有 error 列）")
        else:
            ok("old_db_seeded", "沙箱里放好旧 schema 项目库（roundlist 无 error 列）")
        sandbox_lib.seed_mock_model(reg, mock.base_url, "mock-model")
        proc = sandbox_lib.start_app(SBX)
        ok_app, ws_url, why = sandbox_lib.wait_cdp(CDP_PORT, 60, proc)
        if not ok_app:
            infra("cdp_ready", why)
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
            return 2
        log("[sandbox] app 就绪：%s" % why)
        if old_db and "error" in table_columns(old_db, "roundlist"):
            ok("old_db_migrated", "旧 schema 库重开后自动补上了 error 列（老库不用重建）")
        else:
            bad("old_db_migrated", "旧 schema 库重开后**没有**补上 error 列")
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

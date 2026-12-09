# -*- coding: utf-8 -*-
"""test/scripts/smoke_persist_4tables.py — v1.15.4 真实 LLM 落库冒烟（隔离沙箱，证据 = SQLite 真实产出）

对应用户需求 #1 / #3 —— **不看脚本自评，只看落库的真实字节**：
  #1 真实 LLM 两轮对话（轮1 纯对话 / 轮2 工具调用），核对
     conversationlist / messagelist / roundlist / toolcalls **四表每列**都正常落库。
  #3 roundlist / toolcalls / oplogs 的 messageId 必须 = **本轮** messagelist 行 id（>0）；
     旧缺陷：运行期取 latestMessageId 而 user 行任务结束才插 ⇒ 首任务 0 / 后续任务陈旧 id。
  #2（顺带闸门）oplogs 每项目保留最近 3000 条：灌超量假行 → 再次打开会话 → 裁剪到 3000。

隔离：全程在 tmp/sbx_persist（build/release 的**副本**）里跑，**绝不写用户工作区**
  （inbox 会话 project_root 由 exeDir 推导 ⇒ 落沙箱内 workspace/default；轮2 工具写入也在沙箱内）。
用法：python test/scripts/smoke_persist_4tables.py   （退出码 = 失败项数）
"""
import os
import sys
import glob
import json
import time
import shutil
import sqlite3
import asyncio
import subprocess
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# 控制台默认 GBK:脚本里有 ⇒ 等非 GBK 字符,直接 print 会 UnicodeEncodeError 崩掉整个用例
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_persist")
EXE = os.path.join(SBX, "memoc.exe")
WS = os.path.join(SBX, ".memoc", "workspace")
REG = os.path.join(SBX, ".memoc", "workspace", "registry.db")
CDP_PORT = 9334          # 专用端口:避开用户实例占着的 9222

RUN = time.strftime("%H%M%S")
T1 = "S1" + RUN                    # 轮1 唯一标记
T2 = "S2" + RUN                    # 轮2 唯一标记
SID = "smoke-persist-" + RUN
P1 = "请只回答一个短句：已收到持久化冒烟测试 %s。不要使用任何工具。" % T1
# 轮2 只要求**一次** file_write + 一次 file_read：步骤少 → LLM 少有机会进「一条 tool_call 塞多个
#   <function>」的格式死循环（实测该弱格式会连环重试，拖到几百轮）。仍允许「取消 + 重试」兜底。
P2 = ("请调用 file_write 工具在当前目录创建文件 smoke_%s.txt，内容写 %s；"
      "然后调用 file_read 读回该文件。每次只调用一个工具，不要直接回答。" % (RUN, T2))

KEEP_DEFAULT = 3000                # ui.retention.oplogs_max_rows 出厂默认
FAILS = []


def check(name, ok, detail="", llm=False):
    tag = "[LLM] " if llm else ""
    print("%s%s  %s%s" % ("PASS  " if ok else "FAIL  ", tag, name,
                          ("  [%s]" % detail) if detail else ""), flush=True)
    if not ok:
        FAILS.append(name)
    return ok


# ---------------- 沙箱生命周期 ----------------

def kill_sbx():
    q = ("Get-Process memoc -ErrorAction SilentlyContinue | "
         "Where-Object { $_.Path -like '*sbx_persist*' } | ")
    for _ in range(6):
        ids = subprocess.run(["powershell", "-NoProfile", "-Command",
                              q + "Select -ExpandProperty Id"],
                             capture_output=True, text=True).stdout.split()
        if not ids:
            return
        subprocess.run(["powershell", "-NoProfile", "-Command",
                        q + "Stop-Process -Force"], capture_output=True, text=True)
        time.sleep(2)


def make_sandbox():
    print("==== 落库冒烟（隔离沙箱 + 真实 LLM）====")
    kill_sbx()
    shutil.rmtree(SBX, ignore_errors=True)
    # cefdata* 必须排除：CEF 的本地 profile(Cookies/Sessions)会被**用户自己正在跑的**
    # memoc 实例锁住 → copytree 报 WinError 32；沙箱也不需要它(app 会自建)。
    copy_exc = None
    for attempt in range(4):
        try:
            shutil.copytree(SRC, SBX, ignore=shutil.ignore_patterns(
                "logs", "trash", ".trash", "*.log", "cefdata*"), dirs_exist_ok=True)
            copy_exc = None
            break
        except Exception as e:          # 文件被占用 → 等锁释放再试
            copy_exc = e
            time.sleep(2.0)
    if copy_exc is not None:
        raise copy_exc
    os.makedirs(os.path.join(SBX, "logs"), exist_ok=True)
    # 专用 CDP 端口:webview 段从 agent_config 表读(base_config 同名行不生效)。
    con = sqlite3.connect(REG)
    try:
        now = int(time.time() * 1000)
        con.execute("INSERT INTO agent_config(keypath, keyname, val, createtime, lastupdate) "
                    "VALUES('webview','cdp_port',?,?,?) "
                    "ON CONFLICT(keypath, keyname) DO UPDATE SET val=excluded.val",
                    (str(CDP_PORT), now, now))
        con.commit()
    finally:
        con.close()
    print("  沙箱 = %s" % SBX)


# ---------------- CDP 驱动 ----------------

async def launch():
    import websockets
    proc = subprocess.Popen([EXE], cwd=SBX)
    host = None
    for _ in range(45):
        for h in ("::1", "127.0.0.1", "localhost"):
            try:
                urllib.request.urlopen("http://%s:%d/json/version" % (h, CDP_PORT),
                                       timeout=2).read()
                host = h
                break
            except Exception:
                pass
        if host:
            break
        time.sleep(1)
    if not host:
        proc.terminate()
        return proc, None, None
    data = json.loads(urllib.request.urlopen("http://%s:%d/json/list" % (host, CDP_PORT),
                                             timeout=5).read())
    page = next(t for t in data if t.get("type") == "page"
                and "devtools" not in (t.get("url") or ""))
    # 必须连到**沙箱这一份** webview:端口被别人占着时连错实例,测出来的全是假的
    if SBX.replace("\\", "/") not in (page.get("url") or "").replace("\\", "/"):
        proc.terminate()
        raise RuntimeError("CDP 连到的不是沙箱实例: %s" % page.get("url"))
    ws = await websockets.connect(page["webSocketDebuggerUrl"],
                                  max_size=64 * 1024 * 1024, ping_interval=None)
    n = [0]

    async def ev(expr):
        n[0] += 1
        await ws.send(json.dumps({"id": n[0], "method": "Runtime.evaluate",
                                  "params": {"expression": expr, "returnByValue": True,
                                             "awaitPromise": True}}))
        while True:
            m = json.loads(await ws.recv())
            if m.get("id") == n[0]:
                return (m.get("result") or {}).get("result", {}).get("value")

    return proc, ws, ev


def call(cmd, content, extra, req, sid):
    esc = content.replace("\\", "\\\\").replace("'", "\\'")
    return "window.cppBridge('%s','%s','%s','%s','%s')" % (cmd, esc, extra, req, sid)


# ---------------- 库定位 / 读取 ----------------

def find_session_db(cid):
    """扫沙箱所有 project.db，找 conversationlist 里 conversationId=cid 的行。
    返回 (db_path, conv_row_id, project_id) 或 None。"""
    for db in sorted(glob.glob(os.path.join(WS, "*", "*", "project.db"))):
        try:
            con = sqlite3.connect(db, timeout=30)
            r = con.execute("SELECT conv_id, project_id FROM conversationlist "
                            "WHERE conversationId=?", (cid,)).fetchone()
            con.close()
            if r:
                return db, r[0], r[1]
        except Exception:
            continue
    return None


def q(db, sql, args=()):
    # 读写连接：只读连接在 WAL 模式下看不到未 checkpoint 的新写入
    con = sqlite3.connect(db, timeout=30)
    try:
        return con.execute(sql, args).fetchall()
    finally:
        con.close()


def wait_round_done(db, token, timeout=240):
    """等「message 含 token」的**最新**行 runstatus==2（= 本轮真收口）。
    返回 (id, message, result, runstatus, file_changes) 或 None。"""
    t0 = time.time()
    while time.time() - t0 < timeout:
        r = q(db, "SELECT msg_id, message, result, runstatus, file_changes FROM messagelist "
                  "WHERE message LIKE ? ORDER BY msg_id DESC LIMIT 1", ("%" + token + "%",))
        if r and r[0][3] == 2:
            return r[0]
        time.sleep(3)
    return None


def wait_not_running(db, token, timeout=180):
    """等该轮最新行 runstatus != 1（= 在飞 run 已结束）—— 收口完成或已被取消。"""
    t0 = time.time()
    while time.time() - t0 < timeout:
        r = q(db, "SELECT runstatus FROM messagelist WHERE message LIKE ? ORDER BY msg_id DESC LIMIT 1",
              ("%" + token + "%",))
        if r and r[0][0] != 1:
            return True
        time.sleep(3)
    return False


async def send_wait(ev, db, prompt, token, req, timeout=240):
    await ev(call("chat_start", prompt, "", req, SID))
    return await asyncio.to_thread(wait_round_done, db, token, timeout)


async def send_wait_or_cancel(ev, db, prompt, token, req, timeout):
    """发一轮并等收口。超时 = 在飞 run 卡在 LLM 死循环里（弱格式连环重试会拖到几百轮）——
    这时**先 chat_cancel 掐掉在飞 run**（否则重发 chat_start 只会命中 busy 预检、变成空操作），
    等它落成 runstatus=2，再由调用方重发。"""
    r = await send_wait(ev, db, prompt, token, req, timeout)
    if r is not None:
        return r
    print("  [cancel] 轮 %s 超时未收口 ⇒ chat_cancel 掐掉在飞 run" % token)
    await ev(call("chat_cancel", "", "", req + "9", SID))
    await asyncio.to_thread(wait_not_running, db, token)
    return None


# ---------------- 断言：四表逐列 ----------------

def assert_conversationlist(db, cid, conv_id):
    r = q(db, "SELECT conversationId, project_id, title, config, createtime, lastupdate, "
              "parent_id, is_delete, status FROM conversationlist WHERE conv_id=?", (conv_id,))
    if not r:
        return check("S3 conversationlist 1 行", False, "无该会话行")
    cid_s, pid, title, config, ct, lu, parent, dele, status = r[0]
    try:
        json.loads(config or "{}")
        cfg_ok = True
    except Exception:
        cfg_ok = False
    ok = (cid_s == cid and pid >= 0 and isinstance(title, str) and cfg_ok and ct > 0
          and lu >= ct and parent == 0 and dele == 0 and status == 2)
    return check("S3 conversationlist 全列合法（config 可解析 / status=2）", ok,
                 "pid=%s title=%r cfg=%r ct=%s lu=%s parent=%s del=%s status=%s"
                 % (pid, title, str(config)[:20], ct, lu, parent, dele, status))


def assert_messagelist(db, conv_id, r1, r2):
    rows = q(db, "SELECT msg_id, conv_id, model_id, agent_id, message, result, runstatus, "
                 "file_changes, createtime, lastupdate FROM messagelist WHERE msg_id IN (?,?) "
                 "ORDER BY msg_id", (r1["id"], r2["id"]))
    if len(rows) != 2:
        return check("S4 messagelist 每轮 1 行", False, "命中 %d 行" % len(rows))
    bad = []
    for row in rows:
        if row[1] != conv_id:
            bad.append("id=%s convId=%s" % (row[0], row[1]))
        if not isinstance(row[2], str) or row[3] < 0:
            bad.append("id=%s model_id/agent_id 非法" % row[0])
        if not (row[4] or "").strip():
            bad.append("id=%s message 空" % row[0])
        if not (row[5] or "").strip():
            bad.append("id=%s result 空" % row[0])
        if row[6] != 2:
            bad.append("id=%s runstatus=%s" % (row[0], row[6]))
        if "changelist" not in (row[7] or ""):
            bad.append("id=%s file_changes 非 changelist 结构" % row[0])
        if row[8] <= 0 or row[9] < row[8]:
            bad.append("id=%s 时间戳 ct=%s lu=%s" % (row[0], row[8], row[9]))
    return check("S4 messagelist 每轮 1 行 + 全列（message/result/file_changes/runstatus=2/时间戳）",
                 not bad, "; ".join(bad) or ("ids=%s" % [r[0] for r in rows]))


def _tag_rows(db, token):
    """本会话 messagelist 中「message 含 token 且已收口」的行 id 集（= 该轮所有尝试的行）。"""
    return {r[0] for r in q(db, "SELECT msg_id FROM messagelist WHERE message LIKE ? AND runstatus=2",
                            ("%" + token + "%",))}


def _all_conv_msg_ids(db, conv_id):
    """本会话全部 messagelist 行 id（含被取消的尝试行）—— 落库行只要求「挂本会话的某一行」。"""
    return {r[0] for r in q(db, "SELECT msg_id FROM messagelist WHERE conv_id=?", (conv_id,))}


def assert_roundlist(db, conv_id, r1, r2, conv_msg_ids):
    rs = q(db, "SELECT round_id, conv_id, subid, msg_id, systemmsg, usermsg, createtime "
               "FROM roundlist WHERE conv_id=? AND subid=0 ORDER BY round_id", (conv_id,))
    if not rs:
        return check("S5 roundlist >=1 行", False, "无该会话轮次行")
    r2_ids = _tag_rows(db, T2)
    r1_ids = _tag_rows(db, T1)
    bad = []
    for row in rs:
        # usermsg = 本轮送进模型的**完整输入上下文**（含历史 user/assistant；不含 system）
        # ⇒ 轮2 的上下文里同时含 T1 与 T2，轮1 的上下文里只有 T1；
        #   故用 **T2 是否出现** 判别该行属哪一轮：含 T2 → 轮2；不含 → 轮1。
        #   这样对「超时取消 + 重发」的多尝试形态同样成立。
        has_t2 = T2 in (row[5] or "")
        tags = r2_ids if has_t2 else r1_ids
        if row[1] != conv_id:
            bad.append("id=%s convId=%s" % (row[0], row[1]))
        if row[3] <= 0 or row[3] not in conv_msg_ids:
            bad.append("id=%s messageId=%s 不属于本会话任何消息行 %s"
                       % (row[0], row[3], sorted(conv_msg_ids)))
        elif row[3] not in tags:
            bad.append("id=%s(%s) messageId=%s 未挂该轮的已收口行 %s"
                       % (row[0], "轮2" if has_t2 else "轮1", row[3], sorted(tags)))
        if not (row[4] or "").strip():
            bad.append("id=%s systemmsg 空" % row[0])
        if not (row[5] or "").strip():
            bad.append("id=%s usermsg 空" % row[0])
        if row[6] <= 0:
            bad.append("id=%s createtime=%s" % (row[0], row[6]))
    n1 = len([r for r in rs if T1 in (r[5] or "") and T2 not in (r[5] or "")])
    n2 = len([r for r in rs if T2 in (r[5] or "")])
    if n1 == 0:
        bad.append("无 usermsg 含轮1标记的行")
    if n2 == 0:
        bad.append("无 usermsg 含轮2标记的行")
    if not [r for r in rs if T2 in (r[5] or "") and r[3] == r2["id"]]:
        bad.append("无「轮2行」挂到本轮 messagelist 行 %s" % r2["id"])
    return check("S5 roundlist 逐列 + messageId==本轮 messagelist 行 id(>0)",
                 not bad, "; ".join(bad) or ("n=%d 轮1=%d 轮2=%d" % (len(rs), n1, n2)))


def assert_toolcalls(db, conv_id, r2, conv_msg_ids):
    ts = q(db, "SELECT toolcall_id, conv_id, msg_id, roundid, tool_name, input, output, status, "
               "createtime FROM toolcalls WHERE conv_id=? ORDER BY toolcall_id", (conv_id,))
    if not ts:
        return check("S6 toolcalls 第2轮 >=1 行（工具落库）", False,
                     "无 toolcalls 行（LLM 未产生工具调用？）", llm=True)
    r2_ids = _tag_rows(db, T2)   # 工具只可能属于「带 T2 的任务」其 messagelist 行
    bad = []
    for row in ts:
        if row[1] != conv_id:
            bad.append("id=%s convId=%s" % (row[0], row[1]))
        if row[2] <= 0 or row[2] not in conv_msg_ids:
            bad.append("id=%s messageId=%s 不属于本会话任何消息行" % (row[0], row[2]))
        elif row[2] not in r2_ids:
            bad.append("id=%s messageId=%s 未挂轮2的已收口行 %s"
                       % (row[0], row[2], sorted(r2_ids)))
        if row[3] <= 0:
            bad.append("id=%s roundid=%s" % (row[0], row[3]))
        if not (row[4] or "").strip():
            bad.append("id=%s tool_name 空" % row[0])
        if not (row[5] or "").strip():
            bad.append("id=%s input 空" % row[0])
        if not (row[6] or "").strip():
            bad.append("id=%s output 空" % row[0])
        if (row[6] or "").startswith("tool=") or (row[6] or "").startswith("ok="):
            bad.append("id=%s output 含展示前缀" % row[0])
        if row[7] not in ("done", "error"):
            bad.append("id=%s status=%r" % (row[0], row[7]))
        if row[8] <= 0:
            bad.append("id=%s createtime=%s" % (row[0], row[8]))
    to_r2 = [r for r in ts if r[2] == r2["id"]]
    if not to_r2:
        bad.append("无 messageId==轮2行 id(%s) 的工具行" % r2["id"])
    names = [r[4] for r in ts]
    ids = [(r[0], r[2]) for r in ts]
    return check("S6 toolcalls 逐列（messageId==本轮行 / input,output 非空 / output 纯 out / status）",
                 not bad, "; ".join(bad) or ("n=%d names=%s (id,messageId)=%s"
                                             % (len(ts), names, ids)), llm=True)


def assert_oplogs(db, conv_id, conv_msg_ids, r2):
    rs = q(db, "SELECT oplog_id, conv_id, msg_id, roundid, logtype, content, createtime "
               "FROM oplogs WHERE conv_id=? ORDER BY oplog_id", (conv_id,))
    if not rs:
        return check("S7 oplogs >=1 行", False, "无 oplogs 行")
    bad = []
    for row in rs:
        if row[1] != conv_id:
            bad.append("id=%s convId=%s" % (row[0], row[1]))
        if row[2] <= 0 or row[2] not in conv_msg_ids:
            bad.append("id=%s messageId=%s 不属于本会话任何消息行" % (row[0], row[2]))
        if row[3] <= 0:
            bad.append("id=%s roundid=%s" % (row[0], row[3]))
        if not (row[4] or "").strip() or not (row[5] or "").strip():
            bad.append("id=%s logtype/content 空" % row[0])
        if row[6] <= 0:
            bad.append("id=%s createtime=%s" % (row[0], row[6]))
    # 陈旧 id 缺陷的判据：旧实现下轮 2 运行期取到的是**上一任务**的行 id ⇒ 永远不会有
    #   oplogs 挂到 r2（本轮收口行）。这一条才是真正区分「修复前/后」的断言。
    if not [r for r in rs if r[2] == r2["id"]]:
        bad.append("无挂到轮2行 id(%s) 的 oplogs（疑似陈旧 messageId）" % r2["id"])
    dist = {}
    for row in rs:
        dist[row[2]] = dist.get(row[2], 0) + 1
    return check("S7 oplogs 逐列（messageId==本轮行 / roundid>0 / logtype,content 非空）",
                 not bad, "; ".join(bad) or ("n=%d messageId 分布=%s" % (len(rs), dist)))


# ---------------- #2 oplogs 保留策略（每项目 3000） ----------------

def seed_fake_oplogs(db, pid, conv_id, n):
    con = sqlite3.connect(db, timeout=30)
    try:
        now = int(time.time() * 1000)
        con.executemany("INSERT INTO oplogs(project_id, conv_id, msg_id, roundid, logtype, "
                        "content, createtime) VALUES(?,?,?,?,?,?,?)",
                        [(pid, conv_id, 1, 1, "info", "smoke-fake-%d" % i, now)
                         for i in range(n)])
        con.commit()
    finally:
        con.close()


async def assert_oplogs_trim(ev, db, pid, conv_id):
    """灌 3005 条假行 → 再次 create_session（= 打开项目对话）→ 应按默认 3000 裁剪到最近 3000 条。"""
    before = q(db, "SELECT COUNT(*) FROM oplogs WHERE project_id=?", (pid,))[0][0]
    seed_fake_oplogs(db, pid, conv_id, 3005)
    mx = q(db, "SELECT MAX(oplog_id) FROM oplogs WHERE project_id=?", (pid,))[0][0]
    print("  [trim] 灌 3005 假行：before=%s 峰值=%s" % (before, mx))
    # 再次 create_session 命中复用分支 → trimOpLogsByConfig(pid)
    await ev(call("create_session", "", "", "399", SID))
    t0 = time.time()
    after = None
    while time.time() - t0 < 30:
        time.sleep(2)
        after = q(db, "SELECT COUNT(*) FROM oplogs WHERE project_id=?", (pid,))[0][0]
        if after == KEEP_DEFAULT:
            break
    ids = q(db, "SELECT MIN(oplog_id), MAX(oplog_id) FROM oplogs WHERE project_id=?", (pid,))[0]
    ok = (after == KEEP_DEFAULT and ids[0] == mx - KEEP_DEFAULT + 1 and ids[1] == mx)
    return check("S8 oplogs 每项目保留最近 3000 条（reopen 触发裁剪）", ok,
                 "after=%s 峰值=%s 保留区间=[%s,%s]（期望 [%s,%s]）"
                 % (after, mx, ids[0], ids[1], mx - KEEP_DEFAULT + 1, mx))


# ---------------- 主流程 ----------------

async def main():
    make_sandbox()
    proc, ws, ev = await launch()
    if not ev:
        check("S1 沙箱 app 启动 / CDP 就绪", False, "CDP 未就绪")
        return
    print("  CDP 就绪；SID=%s" % SID)
    await asyncio.sleep(2)

    await ev(call("create_session", "", "", "301", SID))
    await asyncio.sleep(3)
    loc = find_session_db(SID)
    if not check("S2 create_session 落库（定位会话库）", loc is not None, str(loc)):
        await ws.close()
        proc.terminate()
        return
    db, conv_id, pid = loc
    print("  会话库 %s convId=%s pid=%s" % (os.path.basename(os.path.dirname(db)), conv_id, pid))

    # ---- 轮 1：纯对话 ----
    r1 = await send_wait_or_cancel(ev, db, P1, T1, "302", 240)
    if not check("S2 轮1 真实 LLM 收口（runstatus=2）", r1 is not None,
                 "240s 内未见收口（已 cancel）" if not r1
                 else "id=%s result_len=%s" % (r1[0], len(r1[2] or "")), llm=True):
        await ws.close()
        proc.terminate()
        return

    # ---- 轮 2：工具调用（超时则 cancel 掐掉死循环再重发；最多 2 次）----
    r2 = await send_wait_or_cancel(ev, db, P2, T2, "303", 240)
    if r2 is None or not (r2[2] or "").strip():
        print("  [retry] 轮2 首跑未收口/结果为空 ⇒ 重发一次")
        r2 = await send_wait_or_cancel(ev, db, P2, T2, "304", 300)
    if not check("S2 轮2 真实 LLM 收口（runstatus=2）", r2 is not None,
                 "未收口" if not r2 else "id=%s result_len=%s" % (r2[0], len(r2[2] or "")),
                 llm=True):
        await ws.close()
        proc.terminate()
        return

    conv_msg_ids = _all_conv_msg_ids(db, conv_id)
    assert_conversationlist(db, SID, conv_id)
    assert_messagelist(db, conv_id, {"id": r1[0]}, {"id": r2[0]})
    assert_roundlist(db, conv_id, {"id": r1[0]}, {"id": r2[0]}, conv_msg_ids)
    assert_toolcalls(db, conv_id, {"id": r2[0]}, conv_msg_ids)
    assert_oplogs(db, conv_id, conv_msg_ids, {"id": r2[0]})

    # ---- 沙箱隔离：轮2 工具写入的文件必须落在沙箱内 ----
    hits = glob.glob(os.path.join(SBX, "**", "smoke_%s.txt" % RUN), recursive=True)
    check("S9 工具写入落在沙箱内（绝不写用户工作区）", bool(hits), str(hits[:2]))

    # ---- #2 oplogs 保留策略 ----
    await assert_oplogs_trim(ev, db, pid, conv_id)

    await ws.close()
    proc.terminate()
    await asyncio.sleep(3)


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except Exception as e:  # noqa: BLE001
        import traceback
        traceback.print_exc()
        FAILS.append("异常：%s" % e)
    print("\n== smoke_persist_4tables：FAIL %d 项 ==" % len(FAILS))
    sys.exit(0 if not FAILS else 1)

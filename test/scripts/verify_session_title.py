# -*- coding: utf-8 -*-
"""
verify_session_title.py —— 会话标题(conversationlist.title)配置链端到端测试。

覆盖 title 的完整链路：
  写 ① 用户手改标题(bridge `rename_session`) → title 落库 + config.title_locked=1
      ② LLM 自动标题(<section tp=settitle> / JSON 形态) → 标题写回(仅 title 为空时)
  读 ③ `list_sessions_db` 回包 title / title_locked
      ④ 重新读库逐列核对

Part A（确定性，不依赖模型行为）：建会话 → 手改标题 → 落库 → 读回 → 中文/特殊字符 → 重复修改
Part B（真 LLM，**条件断言**）：自动标题写回 与 title_locked 保护
        —— 模型这次没输出标题块时只记 INFO，不判失败（外部行为不该让用例变红）；
           模型输出了标题块时，断言必须成立（这才真正验到写回链路）。

用法：python test/scripts/verify_session_title.py     （退出码 = 失败数）
"""
import asyncio
import glob
import json
import os
import re
import shutil
import sqlite3
import subprocess
import sys
import time
import urllib.request

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_title")
EXE = os.path.join(SBX, "memoc.exe")
WS = os.path.join(SBX, ".memoc", "workspace")
REG = os.path.join(SBX, ".memoc", "workspace", "registry.db")
LOGS = os.path.join(SBX, "logs")
CDP_PORT = 9335          # 专用端口：避开 9222(用户实例) / 9333(GUI E2E) / 9334(落库冒烟)

RUN = time.strftime("%H%M%S")
SID_A = "title-a-" + RUN          # 手改标题的会话
SID_B = "title-b-" + RUN          # 自动标题的会话（未锁定）

FAILS = []
INFO = []


def check(name, ok, detail="", llm=False):
    tag = "[LLM] " if llm else ""
    print("%s%s  %s%s" % ("PASS  " if ok else "FAIL  ", tag, name,
                          ("  [%s]" % detail) if detail else ""), flush=True)
    if not ok:
        FAILS.append(name)
    return ok


def info(name, detail=""):
    INFO.append(name)
    print("INFO    %s%s" % (name, ("  [%s]" % detail) if detail else ""), flush=True)


def log(s):
    print(s, flush=True)


# ---------------- 沙箱生命周期 ----------------

def kill_sbx():
    q = ("Get-Process memoc -ErrorAction SilentlyContinue | "
         "Where-Object { $_.Path -like '*sbx_title*' } | ")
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
    log("==== 会话标题配置链测试（隔离沙箱）====")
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
    os.makedirs(LOGS, exist_ok=True)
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
    log("  沙箱 = %s" % SBX)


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


# 桥命令回包走 window.onCppResult（fire-and-forget）→ 挂钩子再发命令，等回包。
# 钩子**永久**挂着且把非目标回包原样转发（不能恢复成 undefined，否则前端后续回包没人接）。
JS_HOOK = """(() => {
  if (window.__memocHooked) return 'already';
  const orig = window.onCppResult;
  window.onCppResult = function (r) {
    try {
      if (r && String(r.reqId) === String(window.__memocProbeReq)) {
        window.__memocProbe = r;
        return;
      }
    } catch (e) { /* ignore */ }
    if (orig) return orig.apply(this, arguments);
  };
  window.__memocHooked = true;
  window.__memocProbe = null;
  window.__memocProbeReq = '';
  return 'ok';
})()"""


async def bridge_call_json(ev, cmd, payload, req_id, sid, timeout=30):
    """发一条**参数为 JSON 对象**的桥命令（project 域：rename_session / list_sessions_db）
    并等它的回包。第 2 参必须是 JSON 字符串（C++ 侧 argObj() 解析它）。"""
    await ev(JS_HOOK)
    await ev("window.__memocProbeReq = '%s'; window.__memocProbe = null;" % req_id)
    payload_json = json.dumps(payload, ensure_ascii=False)
    js = "window.cppBridge('%s', %s, '', '%s', '%s')" % (
        cmd, json.dumps(payload_json), req_id, sid)
    await ev(js)
    t0 = time.time()
    while time.time() - t0 < timeout:
        res = await ev("window.__memocProbe")
        if res:
            return res
        await asyncio.sleep(0.3)
    return None


# ---------------- 库读取 ----------------

def q(db, sql, args=()):
    # 读写连接：只读连接在 WAL 模式下看不到未 checkpoint 的新写入
    con = sqlite3.connect(db, timeout=30)
    try:
        return con.execute(sql, args).fetchall()
    finally:
        con.close()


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


def session_row(db, cid):
    """读该会话的 (row_id, title, config 原文, title_locked)。"""
    r = q(db, "SELECT conv_id, title, config FROM conversationlist WHERE conversationId=?", (cid,))
    if not r:
        return None
    row_id, title, config = r[0]
    try:
        locked = bool(json.loads(config or "{}").get("title_locked"))
    except Exception:
        locked = False
    return row_id, title or "", config or "", locked


def llm_content_log(sid):
    """读该会话的 llm_content 日志（模型原始输出，按 SSE chunk 追加）。
    每行形如 'data: {json}' → 解出 delta.content 拼成完整正文
    （直接对原文做正则会被 JSON 转义挡掉：\\"section\\" 这种）。"""
    sid8 = sid[:8]
    p = os.path.join(LOGS, "llm_content_%s.log" % sid8)
    if not os.path.exists(p):
        return ""
    out = []
    with open(p, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line.startswith("data:"):
                continue
            raw = line[5:].strip()
            if not raw or raw == "[DONE]":
                continue
            try:
                obj = json.loads(raw)
            except Exception:
                out.append(raw)
                continue
            try:
                out.append(obj["choices"][0]["delta"].get("content") or "")
            except Exception:
                pass
    return "".join(out)


def parse_sett_title(text):
    """从模型正文里取自动标题（XML 形态 <section tp=settitle title=..> / JSON 形态）。"""
    if not text:
        return ""
    m = re.search(r'<section\s+tp=settitle\s+title=([^>]*)>', text)
    if m:
        return m.group(1).strip()
    m = re.search(r'"section"\s*:\s*"settitle"\s*,\s*"title"\s*:\s*"([^"]*)"', text)
    if m:
        return m.group(1).strip()
    return ""


def wait_round_done(db, token, timeout=240):
    """等「message 含 token」的**最新**行 runstatus==2（= 本轮真收口）。"""
    t0 = time.time()
    while time.time() - t0 < timeout:
        r = q(db, "SELECT msg_id, message, result, runstatus FROM messagelist "
                  "WHERE message LIKE ? ORDER BY msg_id DESC LIMIT 1", ("%" + token + "%",))
        if r and r[0][3] == 2:
            return r[0]
        time.sleep(3)
    return None


async def send_wait(ev, db, prompt, token, req, sid, timeout=240):
    await ev(call("chat_start", prompt, "", req, sid))
    return await asyncio.to_thread(wait_round_done, db, token, timeout)


# ---------------- Part A：手动改标题（确定性） ----------------

async def part_a(ev):
    log("\n---- Part A：手动改标题（bridge rename_session → 落库 → 读回）----")
    # A1 建会话（create_session 的 sid 就是 conversationId）
    await ev(call("create_session", "", "", "101", SID_A))
    await asyncio.sleep(3)
    loc = find_session_db(SID_A)
    if not check("A1 create_session 落库（定位会话库）", loc is not None, str(loc)):
        return None
    db, conv_id, pid = loc
    log("  会话库 %s convId=%s pid=%s" % (os.path.basename(os.path.dirname(db)), conv_id, pid))

    row = session_row(db, SID_A)
    check("A2 初始标题为空 + 未锁定", row is not None and row[1] == "" and row[3] is False,
          "title=%r locked=%s" % (row[1], row[3]) if row else "无行")

    # A3 手改标题
    new_title = "用户手改的标题"
    res = await bridge_call_json(ev, "rename_session",
                                 {"project_id": pid, "conversation_id": SID_A, "title": new_title},
                                 "102", SID_A)
    check("A3 rename_session 回包 ok", isinstance(res, dict) and res.get("ok") is True,
          str(res)[:160] if res else "无回包")
    row = session_row(db, SID_A)
    check("A4 手改标题落库（title 已是新值）", row is not None and row[1] == new_title,
          "title=%r" % (row[1] if row else None))
    check("A5 手改后 title_locked=1（自动标题不再覆盖）", row is not None and row[3] is True,
          "config=%r" % (row[2][:90] if row else None))

    # A6 中文 + 特殊字符 + emoji 原样落库（UTF-8 链路）
    tricky = "中文标题 · emoji 🎯 · 引号\"与<尖括号> · 反斜杠\\ · 单引号'"
    res = await bridge_call_json(ev, "rename_session",
                                 {"project_id": pid, "conversation_id": SID_A, "title": tricky},
                                 "103", SID_A)
    check("A6 rename_session(特殊字符) 回包 ok", isinstance(res, dict) and res.get("ok") is True,
          str(res)[:160] if res else "无回包")
    row = session_row(db, SID_A)
    check("A7 中文/特殊字符/emoji 原样落库", row is not None and row[1] == tricky,
          "title=%r" % (row[1] if row else None))
    check("A8 特殊字符改名后仍保持 title_locked=1", row is not None and row[3] is True,
          "locked=%s" % (row[3] if row else None))

    # A9 读侧：list_sessions_db 回包的 title / title_locked
    res = await bridge_call_json(ev, "list_sessions_db", {"project_id": pid}, "104", SID_A)
    sess = []
    if isinstance(res, dict):
        sess = (res.get("sessions") or [])
    hit = next((s for s in sess if s.get("conversation_id") == SID_A), None)
    check("A9 list_sessions_db 回包含该会话", hit is not None,
          "sessions=%d" % len(sess))
    check("A10 list_sessions_db 回包 title 与库内一致", hit is not None and hit.get("title") == tricky,
          "title=%r" % (hit.get("title") if hit else None))
    check("A11 list_sessions_db 回包 title_locked=1", hit is not None and int(hit.get("title_locked") or 0) == 1,
          "title_locked=%r" % (hit.get("title_locked") if hit else None))

    # A12 重复修改（可重复改，不是只能改一次）
    again = "第二次改的标题"
    res = await bridge_call_json(ev, "rename_session",
                                 {"project_id": pid, "conversation_id": SID_A, "title": again},
                                 "105", SID_A)
    row = session_row(db, SID_A)
    check("A12 可重复修改标题", row is not None and row[1] == again,
          "title=%r" % (row[1] if row else None))

    # A13 手动改完标题后，自动标题写回不得覆盖（locked 保护）
    check("A13 手改后 title 非空且 locked=1（自动标题写回必被挡住）",
          row is not None and row[1] == again and row[3] is True,
          "title=%r locked=%s" % (row[1], row[3]) if row else "无行")
    return db, pid


# ---------------- Part B：自动标题写回（真 LLM，条件断言） ----------------

async def part_b(ev):
    log("\n---- Part B：自动标题写回（真 LLM；模型没给标题块时只记 INFO）----")
    token = "T" + RUN
    prompt = "请用一句话回答：标题测试 %s。不要使用任何工具。" % token

    # B1 未锁定的会话：模型给了标题块 → 必须写进 title
    await ev(call("create_session", "", "", "201", SID_B))
    await asyncio.sleep(3)
    loc = find_session_db(SID_B)
    if not check("B1 第二个会话落库", loc is not None, str(loc)):
        return
    db_b, conv_b, pid_b = loc
    row = session_row(db_b, SID_B)
    check("B2 新会话 title 为空且未锁定", row is not None and row[1] == "" and row[3] is False,
          "title=%r locked=%s" % (row[1], row[3]) if row else "无行")

    r = await send_wait(ev, db_b, prompt, token, "202", SID_B)
    if not check("B3 真实 LLM 收口（runstatus=2）", r is not None,
                 "240s 内未见收口" if not r else "id=%s" % r[0], llm=True):
        return

    text = llm_content_log(SID_B)
    auto_title = parse_sett_title(text)
    if not auto_title:
        info("B4 自动标题写回（本轮模型未输出标题块 → 该分支未覆盖，标题应仍为空）",
             "llm_content 里没找到 settitle 块")
        row = session_row(db_b, SID_B)
        check("B4' 模型没给标题 → title 仍为空（不误写）",
              row is not None and row[1] == "",
              "title=%r" % (row[1] if row else None))
    else:
        row = session_row(db_b, SID_B)
        check("B4 模型给了标题块 → 自动标题写回 conversationlist.title",
              row is not None and row[1] == auto_title,
              "期望=%r 实际=%r" % (auto_title, row[1] if row else None), llm=True)
        check("B5 自动标题不置 title_locked（用户之后仍可手改）",
              row is not None and row[3] is False,
              "locked=%s" % (row[3] if row else None), llm=True)

    # B6 已锁定会话：模型给了标题块 → 不得覆盖用户标题
    log("  [B6] 已锁定会话再跑一轮（自动标题必须被 locked 挡住）")
    token2 = "L" + RUN
    prompt2 = "请用一句话回答：锁定测试 %s。不要使用任何工具。" % token2
    db_a = find_session_db(SID_A)
    if not db_a:
        return
    r = await send_wait(ev, db_a[0], prompt2, token2, "203", SID_A)
    if not check("B6 已锁定会话真实 LLM 收口（runstatus=2）", r is not None,
                 "240s 内未见收口" if not r else "id=%s" % r[0], llm=True):
        return
    text_a = llm_content_log(SID_A)
    auto_title_a = parse_sett_title(text_a)
    row_a = session_row(db_a[0], SID_A)
    if not auto_title_a:
        info("B7 自动标题不覆盖 locked（本轮模型未输出标题块 → 该分支未覆盖）")
        check("B7' 模型没给标题 → 用户标题原样保留",
              row_a is not None and row_a[1] == "第二次改的标题",
              "title=%r" % (row_a[1] if row_a else None))
    else:
        check("B7 自动标题不覆盖用户手改的标题（title_locked=1 生效）",
              row_a is not None and row_a[1] == "第二次改的标题",
              "模型给的=%r 实际=%r" % (auto_title_a, row_a[1] if row_a else None), llm=True)


async def main():
    make_sandbox()
    proc, ws, ev = await launch()
    if not ev:
        check("沙箱 app 启动 / CDP 就绪", False, "CDP 未就绪")
        return
    await asyncio.sleep(2)
    try:
        await part_a(ev)
        await part_b(ev)
    finally:
        try:
            await ws.close()
        except Exception:
            pass
        proc.terminate()


if __name__ == "__main__":
    asyncio.run(main())
    log("\n=========== 结果 ===========")
    if FAILS:
        log("FAIL %d 项:" % len(FAILS))
        for f in FAILS:
            log("  - " + f)
    else:
        log("ALL PASS" + ("（%d 条 INFO：外部行为未触发，非失败）" % len(INFO) if INFO else ""))
    sys.exit(len(FAILS))

# -*- coding: utf-8 -*-
"""
test/scripts/verify_gui_human_ops.py —— 桌面端「完整模拟人操作」端到端测试（真 LLM）。

与既有 verify_runtime_delivery.py 的区别：**不调 bridge 命令**，全程用 CDP 的
Input 域发真事件，走和人一样的路径 —— 真点输入框、真逐字敲键盘、真按 Enter /
真点发送按钮。

真人路径：
  1. 起 memoc.exe 桌面端（隔离沙箱 tmp/sbx_gui；registry.db 用真库拷贝 ⇒ 真 provider/key）
  2. CDP 连上 webview 的 page target
  3. **真点**输入框（Input.dispatchMouseEvent 打在 textarea.cin 的实测坐标上）
     → 断言 textarea 真的拿到焦点
  4. **真逐字敲**（Input.dispatchKeyEvent，一个字符一个 keyDown/keyUp）
     → 断言 textarea.value 真的等于敲进去的原文
  5. **真发送**：第一轮按 Enter（React onKeyDown），第二轮点发送按钮（onClick）
  6. 等助手回复真渲染出来（.conv .msg 里的助手气泡有正文）
  7. 第二轮：再点 → 再敲 → 再发（多轮，同一会话）
  8. 落库断言：四表 conversationlist / messagelist / roundlist / toolcalls

隔离：全程在 tmp/sbx_gui（build/release 的副本）里跑，不写用户工作区；
registry.db 里的项目路径改写到沙箱内，agent 的工作目录也就在沙箱里。

用法：python test/scripts/verify_gui_human_ops.py      （退出码 = 失败数）
"""
import asyncio
import glob
import json
import os
import shutil
import sqlite3
import subprocess
import sys
import time
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# 控制台默认 GBK:中文日志直接 print 会乱码,非 GBK 字符还会 UnicodeEncodeError 崩用例
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_gui")
EXE = os.path.join(SBX, "memoc.exe")
REG = os.path.join(SBX, ".memoc", "workspace", "registry.db")
WSDIR = os.path.join(SBX, "workspace")          # 沙箱内工作目录（agent 的 cwd）
CDP_PORT = 9333              # 专用端口：避开用户/其它实例占着的 9222

# 两轮真人输入（中文 ⇒ 走真实键盘事件，不是 insertText 抄近路）
T1 = "你好，请用一句话介绍你自己"
T2 = "请用工具读取当前工作目录下的 human_probe.txt，把第一行原样告诉我"
PROBE_LINE = "MEMOC-HUMAN-PROBE-LINE-1"

TURN_TIMEOUT = 300      # 真 LLM 一轮的等待上限（秒）
FAILS = []
LOG_PATH = os.path.join(ROOT, "tmp", "gui_e2e_out.txt")


def log(*a):
    """同时写标准输出与日志文件（后台跑时 PowerShell 管道会缓冲，文件才是实时进度）。"""
    line = " ".join(str(x) for x in a)
    print(line, flush=True)
    try:
        with open(LOG_PATH, "a", encoding="utf-8") as f:
            f.write(line + "\n")
    except OSError:
        pass


def check(name, ok, detail=""):
    log(f"{'PASS' if ok else 'FAIL'}  {name}" + (f"  [{detail}]" if detail else ""))
    if not ok:
        FAILS.append(name)
    return ok


# ---------------- 沙箱 ----------------

def kill_sbx():
    """只清**自己沙箱** sbx_gui 的残留 memoc 进程。

    🔴 不能按项目根目录清（`-like '{ROOT}*'`）：那会把**并发跑的其它沙箱测试**
    的 app 一起杀掉（实测把 shell 测试的沙箱 app 杀了 → 那个测试永久卡在 CDP 收包）。
    每个测试用各自专属 CDP 端口（sbx_gui=9333 / sbx_persist=9334 /
    sbx_title=9335 / sbx_shell=9336），本来就不需要清别人的进程。
    """
    q = ("Get-Process memoc -ErrorAction SilentlyContinue | "
         "Where-Object { $_.Path -like '*sbx_gui*' } | ")
    for _ in range(8):
        ids = subprocess.run(["powershell", "-NoProfile", "-Command", q + "Select -ExpandProperty Id"],
                             capture_output=True, text=True).stdout.split()
        if not ids:
            return
        subprocess.run(["powershell", "-NoProfile", "-Command", q + "Stop-Process -Force"],
                       capture_output=True, text=True)
        time.sleep(2)


def make_sandbox():
    """复制 build/release → tmp/sbx_gui；项目路径改写到沙箱内；埋一个探针文件。"""
    kill_sbx()
    # 上一次跑完可能残留被占用的文件：多轮重试删干净，删不掉就带旧文件覆盖复制。
    for _ in range(4):
        shutil.rmtree(SBX, ignore_errors=True)
        if not os.path.exists(SBX):
            break
        time.sleep(1.5)
    shutil.copytree(SRC, SBX, ignore=shutil.ignore_patterns("logs", "cefdata*"),
                    dirs_exist_ok=True)
    os.makedirs(os.path.join(SBX, "logs"), exist_ok=True)
    if not os.path.exists(REG):
        raise SystemExit(f"沙箱 registry.db 不存在: {REG}")
    # 各项目的 project.db 清空：沙箱带着用户真实数据来的，旧会话/旧消息会混进断言
    # （而且每个库的 conversationlist.id 都从 1 开始，跨库混算看着像重复行）。
    # 🔴 project.db* 连 -wal/-shm 边车一起删：只删主库 ⇒ SQLite 把残留 WAL 重放回来
    #    ⇒ 用户的真实会话在沙箱里复活 ⇒ 断言又会被旧数据污染（见 sandbox_lib.purge_project_dbs）。
    for db in glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "*", "project.db*")):
        try:
            os.remove(db)
        except OSError:
            pass
    # registry.db 里的项目路径改写到沙箱内（agent 的工作目录不能落在用户真实目录上）
    con = sqlite3.connect(REG)
    try:
        rows = con.execute("SELECT project_id, display_name FROM projectlist").fetchall()
        for pid, name in rows:
            d = os.path.join(WSDIR, name)
            os.makedirs(d, exist_ok=True)
            con.execute("UPDATE projectlist SET path=? WHERE project_id=?", (d, pid))
            # 探针文件放进项目目录：agent 的相对路径以项目目录为基准
            with open(os.path.join(d, "human_probe.txt"), "w", encoding="utf-8") as f:
                f.write(PROBE_LINE + "\n第二行内容\n")
        # 专用 CDP 端口：避开用户/其它实例占着的 9222。
        # 注意：webview 段是从 **agent_config** 表读的（base_config 里的同名行不生效）。
        con.execute("INSERT INTO agent_config(keypath, keyname, val, createtime, lastupdate) "
                    "VALUES('webview','cdp_port',?,?,?) "
                    "ON CONFLICT(keypath, keyname) DO UPDATE SET val=excluded.val",
                    (str(CDP_PORT), int(time.time() * 1000), int(time.time() * 1000)))
        # 工作目录口径固定成 shared：agent 的 cwd = 项目目录，探针文件才在 cwd 根下
        now_ms = int(time.time() * 1000)
        con.execute("INSERT INTO agent_config(keypath, keyname, val, createtime, lastupdate) "
                    "VALUES('webview','project_scope','shared',?,?) "
                    "ON CONFLICT(keypath, keyname) DO UPDATE SET val=excluded.val",
                    (now_ms, now_ms))
        con.commit()
    finally:
        con.close()
    log(f"  沙箱 = {SBX}")
    log(f"  探针文件 = {os.path.join(WSDIR, '<项目名>', 'human_probe.txt')}")


# ---------------- CDP ----------------

JS_BOX = """(() => {
  const el = document.querySelector('textarea.cin');
  if (!el) return null;
  const r = el.getBoundingClientRect();
  return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
           w: Math.round(r.width), h: Math.round(r.height) };
})()"""

JS_FOCUS = """(() => {
  const el = document.querySelector('textarea.cin');
  return !!el && document.activeElement === el;
})()"""

JS_VALUE = """(() => {
  const el = document.querySelector('textarea.cin');
  return el ? el.value : null;
})()"""

JS_SEND_BTN = """(() => {
  const b = document.querySelector('button.send');
  if (!b) return null;
  const r = b.getBoundingClientRect();
  return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
           title: b.getAttribute('title'), disabled: !!b.disabled };
})()"""

JS_MSGS = """(() => {
  const out = [];
  document.querySelectorAll('.conv .msg').forEach((m) => {
    const av = m.querySelector('.mav');
    const body = m.querySelector('.mb');
    // 🔴 正文容器是 **.md**（Markdown 渲染层），不是 .mb 的直接子 p。
    //    f6836ca（对话区 Markdown）之后段落变成 .mb > .md > p.md-p，
    //    老选择器 ':scope > p' 匹配不到任何东西 ⇒ 助手正文恒为空 ⇒ 白等 300s 超时。
    //    新老两种结构都兼容：先取 .md 容器，没有再退回 ':scope > p'。
    let text = '';
    if (body) {
      const mds = Array.from(body.querySelectorAll('.md'));
      if (mds.length) {
        text = mds.map((e) => e.innerText || e.textContent || '')
                   .filter((t) => t.trim()).join('\\n');
      } else {
        text = Array.from(body.querySelectorAll(':scope > p'))
                    .map((p) => p.innerText || '').filter((t) => t.trim()).join('\\n');
      }
    }
    out.push({ role: av && av.classList.contains('u') ? 'user' : 'assistant',
               text });
  });
  return out;
})()"""

# 桥命令回包是 fire-and-forget（结果走 window.onCppResult），先挂钩子再发命令。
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


async def bridge_call(cdp, cmd, payload, req_id, session_id, timeout=30):
    """发一条桥命令并等它的回包（走 window.onCppResult 钩子）。"""
    await cdp.ev(JS_HOOK)
    await cdp.ev("window.__memocProbeReq = '%s'; window.__memocProbe = null;" % req_id)
    # 第 2 参必须是 **JSON 字符串**（C++ 侧 argObj() 解析它）—— 传对象会拿到空串
    payload_json = json.dumps(payload, ensure_ascii=False)
    js = "window.cppBridge('%s', %s, '', '%s', '%s')" % (
        cmd, json.dumps(payload_json), req_id, session_id)
    await cdp.ev(js)
    t0 = time.time()
    while time.time() - t0 < timeout:
        res = await cdp.ev("window.__memocProbe")
        if res:
            return res
        await asyncio.sleep(0.4)
    return None


class Cdp:
    """CDP 客户端：call 发命令，ev 执行页面表达式。"""

    def __init__(self, ws):
        self.ws = ws
        self.seq = 0

    async def call(self, method, params=None):
        self.seq += 1
        await self.ws.send(json.dumps({"id": self.seq, "method": method, "params": params or {}}))
        while True:
            msg = json.loads(await self.ws.recv())
            if msg.get("id") == self.seq:
                if "error" in msg:
                    raise RuntimeError(f"{method} 失败: {msg['error']}")
                return msg.get("result", {})

    async def ev(self, expr):
        r = await self.call("Runtime.evaluate",
                            {"expression": expr, "returnByValue": True, "awaitPromise": True})
        res = r.get("result", {})
        if res.get("subtype") == "error":
            raise RuntimeError(res.get("description") or "页面表达式异常")
        return res.get("value")


async def launch_app():
    """起桌面端并连上 webview 的 page target。"""
    import websockets
    proc = subprocess.Popen([EXE], cwd=SBX)
    host = None
    for _ in range(60):
        for h in ("127.0.0.1", "localhost", "::1"):
            try:
                urllib.request.urlopen(f"http://{h}:{CDP_PORT}/json/version", timeout=2).read()
                host = h
                break
            except Exception:
                pass
        if host:
            break
        time.sleep(1)
    if not host:
        proc.terminate()
        raise SystemExit("CDP 没起来（桌面端没暴露 9222）")
    data = json.loads(urllib.request.urlopen(f"http://{host}:{CDP_PORT}/json/list", timeout=5).read())
    page = next(t for t in data if t.get("type") == "page" and "devtools" not in (t.get("url") or ""))
    # 必须连到**沙箱这一份** webview：端口被别人占着时连错实例，测出来的全是假的
    if SBX.replace("\\", "/") not in (page.get("url") or "").replace("\\", "/"):
        proc.terminate()
        raise SystemExit(f"CDP 连到的不是沙箱实例: {page.get('url')}")
    ws = await websockets.connect(page["webSocketDebuggerUrl"], max_size=64 * 1024 * 1024,
                                  ping_interval=None)
    return proc, Cdp(ws)


# ---------------- 真人操作原语 ----------------

async def click(cdp, x, y):
    for kind in ("mousePressed", "mouseReleased"):
        await cdp.call("Input.dispatchMouseEvent",
                       {"type": kind, "x": x, "y": y, "button": "left", "clickCount": 1})
    await asyncio.sleep(0.15)


# 逐字打字原语已抽到 gui_type.py（桌面端 E2E 共用一份）。
from gui_type import type_and_verify  # noqa: E402


async def press_enter(cdp):
    """按 Enter（不送 text，否则会插入换行而不是触发 onKeyDown）。"""
    for kind in ("keyDown", "keyUp"):
        await cdp.call("Input.dispatchKeyEvent",
                       {"type": kind, "key": "Enter", "code": "Enter",
                        "windowsVirtualKeyCode": 13, "nativeVirtualKeyCode": 13})
    await asyncio.sleep(0.1)


async def wait_assistant(cdp, before_len, proc, timeout=None):
    """等本轮助手回复真渲染出来（.conv 里出现新的、非空的助手气泡）。

    `timeout` 缺省取模块级 `TURN_TIMEOUT`（运行时读）⇒ 调用方可覆盖。
    """
    t0 = time.time()
    last = []
    while time.time() - t0 < (timeout or TURN_TIMEOUT):
        if proc.poll() is not None:
            log(f"  [桌面端已退出 code=0x{proc.returncode & 0xFFFFFFFF:08X}]")
            return None, last
        msgs = await cdp.ev(JS_MSGS) or []
        last = msgs
        if len(msgs) > before_len:
            for m in msgs[before_len:]:
                if m["role"] == "assistant" and m["text"].strip():
                    return m, msgs
        await asyncio.sleep(1.5)
    return None, last


def turn_row_status(user_text):
    """本轮 user 行在 messagelist 里的 runstatus（0=在跑 2=已收口）；找不到返回 None。

    🔴 匹配用**前 40 字前缀**而不是全文：落库时 user 消息的尾部换行会被规整掉
    （实测库里比原文少 1 个字符）⇒ 按全文 `in` 匹配永远落空 ⇒ 收口判定恒不成立。
    """
    key = (user_text or "").strip()[:40]
    for row in collect_rows():
        for m in row["msgs"]:
            if key and key in (m[2] or ""):
                return m[5]
    return None


async def wait_turn_done(cdp, proc, user_text, timeout=None):
    """等本轮**真跑完**：库里的 user 行 runstatus=2（助手正文已回写收口）。

    只等「气泡有字」不够：思考文本先流进气泡，那时机器人还在跑工具，查库看不到 toolcalls。
    """
    t0 = time.time()
    while time.time() - t0 < (timeout or TURN_TIMEOUT):
        if proc.poll() is not None:
            return False
        st = turn_row_status(user_text)
        if st == 2:
            return True
        await asyncio.sleep(1.5)
    return False


async def human_turn(cdp, proc, text, by_button, tag):
    """一轮完整真人操作：点输入框 → 逐字敲 → 发送 → 等回复。"""
    log(f"\n---- 第 {tag} 轮（{'点发送按钮' if by_button else '按 Enter'}）----")
    box = await cdp.ev(JS_BOX)
    if not check(f"{tag}: 输入框可见(div.comp/textarea.cin)", box is not None, str(box)):
        return None, None
    # ① 真点输入框
    await click(cdp, box["x"], box["y"])
    focused = await cdp.ev(JS_FOCUS)
    check(f"{tag}: 点击输入框后真的拿到焦点", focused is True)
    # ② 真逐字敲（丢字会自动清空重敲）
    val = await type_and_verify(cdp, text, on_warn=lambda m: log("  [warn] " + m))
    check(f"{tag}: 逐字敲进去的字进了输入框", val == text, f"value={val!r}")
    # ③ 发送
    before = len(await cdp.ev(JS_MSGS) or [])
    if by_button:
        btn = await cdp.ev(JS_SEND_BTN)
        if not check(f"{tag}: 发送按钮可见(button.send)", btn is not None, str(btn)):
            return None, None
        check(f"{tag}: 发送按钮可点(非 disabled)", btn.get("disabled") is False, str(btn.get("title")))
        await click(cdp, btn["x"], btn["y"])
    else:
        await press_enter(cdp)
    # ④ 等回复
    reply, msgs = await wait_assistant(cdp, before, proc)
    check(f"{tag}: 助手回复渲染出来了", reply is not None,
          (reply or {}).get("text", "")[:60] if reply else f"超时 {TURN_TIMEOUT}s")
    if reply is None:
        return None, None
    # ⑤ 等本轮真跑完（库里 runstatus=2），再取最终正文
    done = await wait_turn_done(cdp, proc, text)
    check(f"{tag}: 本轮真跑完（user 行 runstatus=2）", done)
    msgs = await cdp.ev(JS_MSGS) or msgs
    for m in reversed(msgs or []):
        if m["role"] == "assistant" and m["text"].strip():
            reply = m
            break
    if reply:
        log(f"  回复正文: {reply['text'][:160]}")
        # 协议标签不能漏进气泡(agent yaml 的 resultsummary 开关打开后,
        # 模型会用 <resultsummary> 包裹最终总结;midware 端负责把标签剥掉)
        check(f"{tag}: 气泡里没有 <resultsummary> 标签",
              "<resultsummary" not in reply["text"].lower(),
              reply["text"][:120])
    return reply, msgs


# ---------------- 落库断言 ----------------

def collect_rows(tag_hint=""):
    """扫沙箱 storage 下所有 project.db；每个库各自返回四表行（不能跨库混算）。

    用读写连接：只读连接在 WAL 模式下看不到未 checkpoint 的新写入。
    """
    dbs = glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "*", "project.db"))
    out = []
    for db in dbs:
        try:
            con = sqlite3.connect(db)
        except sqlite3.Error:
            continue
        try:
            def q(sql, tag=""):
                try:
                    return con.execute(sql).fetchall()
                except sqlite3.Error as e:
                    log(f"  [db] 查询失败 {tag}: {e}")
                    return []
            convs = q("SELECT conv_id, project_id, conversationId, title, status FROM conversationlist", "conversationlist")
            msgs = q("SELECT msg_id, conv_id, message, result, result_summary, runstatus, model_id "
                     "FROM messagelist", "messagelist")
            rounds = q("SELECT round_id, conv_id, msg_id, model_id, systemmsg, usermsg, content, "
                       "usage_tokens FROM roundlist", "roundlist")
            tools = q("SELECT toolcall_id, conv_id, msg_id, roundid, tool_name, "
                      "CAST(input AS BLOB), CAST(output AS BLOB), status "
                      "FROM toolcalls", "toolcalls")
            if tag_hint:
                log(f"  [db] {os.path.basename(os.path.dirname(db))}/{tag_hint}: "
                    f"conv={len(convs)} msg={len(msgs)} round={len(rounds)} tool={len(tools)} "
                    f"size={os.path.getsize(db)}")
        finally:
            con.close()
        if convs or msgs or rounds or tools:
            out.append({"db": db, "convs": convs, "msgs": msgs,
                        "rounds": rounds, "tools": tools})
    return out


def pick_project_db(all_rows):
    """挑出本轮真正用的那个库：含第 1 轮用户原文的那个 project.db。

    沙箱里 registry.db 带着用户真实项目，每个项目一个 project.db，
    跨库混算会把别的项目的行算进来（id 都是从 1 开始，看着像重复行）。
    """
    for row in all_rows:
        if any(T1 in (m[2] or "") for m in row["msgs"]):
            return row
    return None


def check_db():
    """落库契约核对；返回本轮会话信息(project_id / 业务 cid / 会话行 id)供后续重开核对。"""
    time.sleep(2.0)   # 等最后一批写入落稳(WAL 提交 + 异步写)
    all_rows = collect_rows()
    row = pick_project_db(all_rows)
    if not check("本轮会话所在的 project.db 找得到（含第 1 轮用户原文）", row is not None,
                 str([r["db"] for r in all_rows])):
        return None
    convs, msgs, rounds, tools = row["convs"], row["msgs"], row["rounds"], row["tools"]
    log(f"\n---- 落库核对（库 {row['db']}：{len(convs)} 会话 / {len(msgs)} 消息 / "
        f"{len(rounds)} 轮 / {len(tools)} 工具调用）----")
    # ① 本轮会话定位：含第 1 轮用户原文的 messagelist 行 → 它的 convId
    hit = [m for m in msgs if T1 in (m[2] or "")]
    if not check("messagelist 有第 1 轮的用户原文", bool(hit)):
        return None
    conv_id = hit[0][1]
    # ② 会话行不得分裂：同一会话只允许 1 行 conversationlist，
    #    且不得出现「行号当 conversationId」的历史脏行(旧缺陷)。
    conv_rows = [c for c in convs if c[0] == conv_id]
    check("conversationlist 有该会话行", len(conv_rows) == 1,
          f"convId={conv_id} 命中 {len(conv_rows)} 行")
    if not conv_rows:
        return None
    c = conv_rows[0]
    log(f"  会话: id={c[0]} project={c[1]} cid={c[2]} title={c[3]!r} status={c[4]}")
    numeric_cids = [c2 for c2 in convs if (c2[2] or "").isdigit()]
    check("conversationlist 没有「行号当 conversationId」的脏行", not numeric_cids,
          str([(c2[0], c2[2]) for c2 in numeric_cids]))
    # ③ 两轮提问必须落在同一个会话（旧缺陷：两轮被拆到两个会话行）
    t1_rows = [m for m in msgs if T1 in (m[2] or "")]
    t2_rows = [m for m in msgs if T2 in (m[2] or "")]
    check("messagelist 两轮提问都在", bool(t1_rows) and bool(t2_rows),
          f"T1={len(t1_rows)} 行 / T2={len(t2_rows)} 行")
    if t2_rows:
        check("两轮提问挂在同一个会话行", t2_rows[0][1] == conv_id,
              f"T1.convId={conv_id} T2.convId={t2_rows[0][1]}")
    # ④ 助手回复有正文（写在同一条 user 行的 result 列：每轮 1 行）
    my_msgs = [m for m in msgs if m[1] == conv_id]
    check("messagelist 该会话 ≥2 条（用户 + 助手）", len(my_msgs) >= 2, f"{len(my_msgs)} 条")
    assistant = [m for m in my_msgs if (m[3] or "").strip()]
    check("messagelist 助手回复有正文", bool(assistant),
          (assistant[0][3][:60] if assistant else "无"))
    # 落库正文同样不能带协议标签(midware 收口时剥 <resultsummary>)
    tagged = [m[0] for m in assistant if "<resultsummary" in (m[3] or "").lower()]
    check("messagelist 助手正文没有 <resultsummary> 标签", not tagged,
          f"带标签的行 id={tagged}")
    # 结果摘要(模型给了 <resultsummary> 块时才有值;没给不算失败)
    sums = [(m[0], (m[4] or "").strip()) for m in my_msgs if (m[4] or "").strip()]
    log(f"  result_summary: {[(i, s[:40]) for i, s in sums]}")
    for mid, s in sums:
        check(f"messagelist 行 {mid} 的 result_summary 不含标签",
              "<resultsummary" not in s.lower(), s[:80])
    check("messagelist 两轮都已收口（runstatus=2）",
          all((m[5] or 0) == 2 for m in my_msgs),
          str([(m[0], m[5]) for m in my_msgs]))
    # ⑤ 本轮 user 行 id（roundlist/toolcalls 的 messageId 必须挂在这里）
    user_ids = {m[0] for m in my_msgs if (m[2] or "").strip()}
    check("messagelist 有 user 行可作 messageId 锚点", bool(user_ids), str(sorted(user_ids)))
    # ⑥ roundlist：同会话 + messageId 指向本轮 user 行
    my_rounds = [r for r in rounds if r[1] == conv_id]
    check("roundlist 有该会话的轮次行", len(my_rounds) >= 1, f"{len(my_rounds)} 行")
    if my_rounds:
        r0 = my_rounds[0]
        log(f"  轮次: usermsg={r0[5][:50]!r} content={r0[6][:50]!r} tokens={r0[7]}")
        check("roundlist.usermsg 记了用户原文", T1 in (r0[5] or "") or T2 in (r0[5] or ""))
        # 助手正文按轮分组（messageId = 本轮 user 行 id）：每轮至少有一行带正文。
        # 不能只看第一行 —— 模型可能先跑几轮工具/思考才给正文，正文落在该轮最后一行。
        by_turn = {}
        for r in my_rounds:
            by_turn.setdefault(r[2], []).append(r)
        empty_turns = [t for t, rs in by_turn.items()
                       if not any((x[6] or "").strip() for x in rs)]
        check("roundlist 每轮都记了助手正文", not empty_turns,
              f"轮次分组 messageId={sorted(by_turn)} 无正文的轮={empty_turns}")
        bad = [(r[0], r[2]) for r in my_rounds if r[2] not in user_ids]
        check("roundlist.messageId 都挂本会话的 user 行", not bad,
              str(bad) if bad else f"ids={sorted({r[2] for r in my_rounds})}")
    # ⑦ toolcalls：同会话 + messageId 指向本轮 user 行
    my_tools = [t for t in tools if t[1] == conv_id]
    if not my_tools:
        # 工具调用行可能晚于助手正文可见（写事务/异步落库）→ 轮询等它出现
        for i in range(8):
            time.sleep(1.5)
            again = pick_project_db(collect_rows("wait-tool-%d" % i))
            if again and again["tools"]:
                tools = again["tools"]
                my_tools = [t for t in tools if t[1] == conv_id]
                log(f"  toolcalls 第 {i + 1} 次轮询才可见（{len(my_tools)} 行）")
                break
    check("toolcalls 表有该会话的工具调用行", len(my_tools) >= 1, f"{len(my_tools)} 行")
    for t in my_tools[:5]:
        log(f"  工具: {t[4]} status={t[7]} messageId={t[2]} input={(t[5] or '')[:50]!r}")
    done_tools = [t for t in my_tools if t[7] == "done"]
    check("toolcalls 至少一行 status=done（工具真执行成功）", bool(done_tools),
          str([(t[4], t[7]) for t in my_tools]))
    bad_t = [(t[0], t[2]) for t in my_tools if t[2] not in user_ids]
    check("toolcalls.messageId 都挂本会话的 user 行", not bad_t,
          str(bad_t) if bad_t else f"ids={sorted({t[2] for t in my_tools})}")
    return {"conv_id": conv_id, "project_id": c[1], "cid": c[2]}


async def check_reopen_history(cdp, sess):
    """重开会话(load_session_history):库里要能还原出「用户提问 + 助手回答」。

    两条读路径都要过：max_turns(旧口径)与 max_msgs(翻页口径,webui 实际走这条)。
    """
    if not sess:
        return
    log("\n---- 重开会话还原历史（load_session_history）----")
    for tag, params in (
        ("旧口径(max_turns)", {}),
        ("翻页口径(max_msgs=webui 实际走这条)", {"max_msgs": 20}),
    ):
        payload = {"project_id": sess["project_id"], "conversation_id": sess["cid"]}
        payload.update(params)
        res = await bridge_call(cdp, "load_session_history", payload, "9001", sess["cid"])
        if not check(f"[{tag}] load_session_history 有回包", res is not None):
            continue
        if not res.get("ok"):
            check(f"[{tag}] load_session_history 回包 ok", False, str(res)[:200])
            continue
        msgs = res.get("messages") or []
        log(f"  [{tag}] 回包 {len(msgs)} 条: "
            f"{[(m.get('role'), (m.get('text') or '')[:24]) for m in msgs]}")
        users = [m for m in msgs if m.get("role") == "user"]
        asst = [m for m in msgs if m.get("role") == "assistant"]
        check(f"[{tag}] 重开后用户提问可还原",
              any(T1 in (m.get("text") or "") for m in users) and
              any(T2 in (m.get("text") or "") for m in users),
              f"user={len(users)} 条")
        check(f"[{tag}] 重开后助手回答可还原",
              len(asst) >= 2 and all((m.get("text") or "").strip() for m in asst),
              f"assistant={len(asst)} 条")


# ---------------- 主流程 ----------------

async def main():
    log("==== 桌面端「完整模拟人操作」E2E（真 LLM）====")
    try:
        os.remove(LOG_PATH)
    except OSError:
        pass
    make_sandbox()
    proc, cdp = await launch_app()
    try:
        # 等 webview 首屏就绪（输入框出现）
        ready = False
        for _ in range(40):
            if await cdp.ev(JS_BOX):
                ready = True
                break
            await asyncio.sleep(0.5)
        if not check("webview 首屏就绪（输入框已渲染）", ready):
            return 1
        r1, msgs1 = await human_turn(cdp, proc, T1, False, "1")
        if r1 is None:
            return 1
        r2, msgs2 = await human_turn(cdp, proc, T2, True, "2")
        if r2 is None:
            return 1
        check("第 2 轮：助手把探针文件第一行读出来了（工具真跑通）",
              PROBE_LINE in (r2.get("text") or ""), (r2.get("text") or "")[:80])
        check("两轮回复都进了同一个会话视图",
              len(msgs2 or []) > len(msgs1 or []), f"{len(msgs1 or [])} → {len(msgs2 or [])}")
        check("桌面端进程仍存活（没崩）", proc.poll() is None)
        sess = check_db()
        await check_reopen_history(cdp, sess)
    finally:
        try:
            proc.terminate()
            proc.wait(timeout=10)
        except Exception:
            pass
        kill_sbx()
    log("")
    log("=========== 结果 ===========")
    if FAILS:
        log(f"FAIL {len(FAILS)} 项: " + "; ".join(FAILS))
        return len(FAILS)
    log("ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))

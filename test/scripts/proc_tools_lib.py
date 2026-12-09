# -*- coding: utf-8 -*-
# proc_tools_lib.py —— 子程序工具真 LLM 测试的基础设施层（沙箱 / CDP 驱动 / 落库读取 / 进程事实检查）。
# 从 verify_proc_tools.py 拆出（单文件 30KB 红线）；断言在 proc_tools_asserts.py，主流程在 verify_proc_tools.py。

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
SBX = os.path.join(ROOT, "tmp", "sbx_proc")
EXE = os.path.join(SBX, "memoc.exe")
WS = os.path.join(SBX, ".memoc", "workspace")
REG = os.path.join(SBX, ".memoc", "workspace", "registry.db")
LOGS = os.path.join(SBX, "logs")
CDP_PORT = 9337          # 专用端口：避开 9222(用户实例) / 9333-9336
RUN = time.strftime("%H%M%S")
SID_A = "proc-a-" + RUN          # 主会话：shell/proc_run/proc_status/proc_kill 全流程
SID_B = "proc-b-" + RUN          # 隔离会话：验证跨会话看不到/杀不掉
TOKEN = "PROCPROBE" + RUN

FAILS = []
INFO = []
EVID = []
COVERED = set()        # 实际断言过的维度（如 D3）
NOT_COVERED = set()    # 没覆盖到的维度
NOT_COVERED_WHY = {}   # 没覆盖的原因（末尾清单用）

# 全量维度表（用于报告覆盖率；D20 是收尾轮）
ALL_DIMS = ["D%d" % i for i in range(0, 22)]

APP_OUT = []
APP_PROC = [None]

if os.name == "nt":
    LONGRUN = "ping -t 127.0.0.1"
    LONGRUN_EXE = "ping.exe"
    SHELL_EXE = "cmd.exe"
    SHELL_ARGS = "/d /c \"%s\"" % LONGRUN
else:
    LONGRUN = "sleep 300"
    LONGRUN_EXE = "sleep"
    SHELL_EXE = "/bin/sh"
    SHELL_ARGS = "-c \"%s\"" % LONGRUN

def check(name, ok, detail="", llm=False):
    m = re.match(r"(D\d+)", name)
    if m:
        COVERED.add(m.group(1))
        NOT_COVERED.discard(m.group(1))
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


def evid(s):
    EVID.append(s)
    log("      " + s)

# ---------------- 沙箱生命周期 ----------------

def kill_sbx():
    # 只杀本沙箱路径下的进程（不按镜像名杀，避免误伤用户实例与并发测试）
    q = ("Get-Process memoc -ErrorAction SilentlyContinue | "
         "Where-Object { $_.Path -like '*sbx_proc*' } | ")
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
    log("==== 子程序工具真 LLM 多维度测试（隔离沙箱）====")
    kill_sbx()
    shutil.rmtree(SBX, ignore_errors=True)
    copy_exc = None
    for _ in range(4):
        try:
            shutil.copytree(SRC, SBX, ignore=shutil.ignore_patterns(
                "logs", "trash", ".trash", "*.log", "cefdata*"), dirs_exist_ok=True)
            copy_exc = None
            break
        except Exception as e:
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
        # 输出上限压到 1KB：验证「registry 配置 → AgentConfig → AgentContext → 工具」整条链真生效
        con.execute("INSERT INTO agent_config(keypath, keyname, val, createtime, lastupdate) "
                    "VALUES('agent.tool.proc','output_max_kb',?,?,?) "
                    "ON CONFLICT(keypath, keyname) DO UPDATE SET val=excluded.val",
                    ("1", now, now))
        con.commit()
    finally:
        con.close()
    log("  沙箱 = %s" % SBX)
    log("  registry: agent.tool.proc.output_max_kb = 1 (1KB，验证配置链端到端生效)")

# ---------------- CDP 驱动 ----------------

async def launch():
    import websockets
    outf = open(os.path.join(LOGS, "app_stdout.txt"), "wb")
    env = os.environ.copy()
    # 无 GPU 沙箱：让 CEF 走软件渲染（disable-gpu + use-gl=angle）。
    # 不设的话 GPU 子进程会反复崩（stdout 里刷 "GPU process exited unexpectedly"）。
    env["PROC_SOFTWARE_RENDER"] = "1"
    proc = subprocess.Popen([EXE], cwd=SBX, stdout=outf, stderr=subprocess.STDOUT, env=env)
    APP_OUT.append(outf)
    APP_PROC[0] = proc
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
            try:
                raw = await asyncio.wait_for(ws.recv(), timeout=30)
            except asyncio.TimeoutError:
                rc = APP_PROC[0].poll() if APP_PROC[0] else None
                raise RuntimeError("CDP 30s 无响应（app exit=%s）| expr=%.120s" % (rc, expr))
            m = json.loads(raw)
            if m.get("id") == n[0]:
                res = m.get("result") or {}
                if res.get("exceptionDetails"):
                    raise RuntimeError("JS 异常: %s | expr=%.160s"
                                       % (res["exceptionDetails"], expr))
                return res.get("result", {}).get("value")

    return proc, ws, ev
def call(cmd, content, extra, req, sid):
    esc = (content.replace("\\", "\\\\")
                  .replace("'", "\\'")
                  .replace("\r", "\\r")
                  .replace("\n", "\\n"))
    return "window.cppBridge('%s','%s','%s','%s','%s')" % (cmd, esc, extra, req, sid)


# ---------------- 库读取 ----------------

def q(db, sql, args=()):
    con = sqlite3.connect(db, timeout=30)
    try:
        return con.execute(sql, args).fetchall()
    finally:
        con.close()


def find_session_db(sid):
    for db in sorted(glob.glob(os.path.join(WS, "*", "*", "project.db"))):
        try:
            con = sqlite3.connect(db, timeout=30)
            r = con.execute("SELECT conv_id, project_id FROM conversationlist "
                            "WHERE conversationId=?", (sid,)).fetchone()
            con.close()
            if r:
                return db, r[0], r[1]
        except Exception:
            continue
    return None


def tool_calls(db, conv_id, names=None, min_id=0):
    """取该会话的工具调用行（真实落库字节）。

    min_id = 轮次水位线：只返回 id 更大的（= 本轮内新增的）。
    ⚠ 不带水位线就会拿到别的轮次的调用 —— 同一会话多轮都有同名工具。
    """
    sql = ("SELECT toolcall_id, tool_name, input, output, status, errormsg FROM toolcalls "
           "WHERE conv_id=? AND toolcall_id>? ")
    args = [conv_id, min_id]
    if names:
        sql += "AND tool_name IN (%s) " % ",".join("?" * len(names))
        args += list(names)
    sql += "ORDER BY toolcall_id"
    out = []
    for r in q(db, sql, tuple(args)):
        raw_args = {}
        try:
            raw_args = json.loads(r[2] or "{}")
        except Exception:
            pass
        out.append({"id": r[0], "name": r[1], "args": raw_args, "input": r[2] or "",
                    "output": r[3] or "", "status": r[4] or "", "err": r[5] or ""})
    return out


def mark_calls(db, conv_id):
    """当前会话已有工具调用的最大 id —— 作为下一轮断言的水位线。"""
    r = q(db, "SELECT MAX(toolcall_id) FROM toolcalls WHERE conv_id=?", (conv_id,))
    return (r[0][0] or 0) if r and r[0] else 0


def round_system_prompts(db, conv_id):
    """取该会话各轮的 system prompt 原文（验证 processlist 块是否注入）。"""
    return [r[0] or "" for r in q(db, "SELECT systemmsg FROM roundlist "
                                    "WHERE conv_id=? ORDER BY round_id", (conv_id,))]


def round_reply(db, token):
    """取某轮的助手回复原文（判断模型是不是「自述」了工具结果）。"""
    r = q(db, "SELECT result FROM messagelist WHERE message LIKE ? "
              "ORDER BY msg_id DESC LIMIT 1", ("%" + token + "%",))
    return (r[0][0] or "") if r else ""


def mark_uncovered(dim, why):
    """登记一个没覆盖到的维度（附原因），末尾汇总时显式列出。"""
    if dim in COVERED:
        return
    NOT_COVERED.add(dim)
    NOT_COVERED_WHY[dim] = why
    info("%s 该维度未覆盖" % dim, why)


def not_called(db, token, tool_name, label):
    """这轮没发起该工具调用 —— 记 INFO（未覆盖），不判失败。

    区分两种情况：
      模型自述已调用但落库无记录 → 模型自述调用但没实际发起（更可能是模型没发 tool_calls）
      模型压根没提                → 模型选择不用这个工具
    两种都不是工具坏了。
    """
    reply = round_reply(db, token) if token else ""
    if tool_name in reply:
        mark_uncovered(label, "模型自述已调用 %s，但落库无调用记录（未实际发起）" % tool_name)
    else:
        mark_uncovered(label, "模型这轮没发起 %s 调用" % tool_name)


def assert_tools_offered():
    """子程序工具必须真的被提供给模型（这条不受模型行为影响）。

    模型这轮发不发起调用是模型的事；但工具有没有进 tool 列表是产品的事。
    """
    need = {"shell", "proc_run", "proc_kill", "proc_status", "proc_list"}
    sets = []
    for p in glob.glob(os.path.join(LOGS, "llm_request_*.jsonl")):
        with open(p, "rb") as f:
            for line in f.read().decode("utf-8", "replace").splitlines():
                line = line.strip()
                if not line:
                    continue
                try:
                    d = json.loads(line)
                except Exception:
                    continue
                if d.get("tools") is None:
                    continue
                sets.append({(t.get("function") or {}).get("name")
                             for t in d["tools"]})
    if not sets:
        info("D0 没抓到 LLM 请求日志（跳过工具提供面断言）")
        return
    last = sets[-1]
    miss = sorted(n for n in need if n not in last)
    check("D0 子程序工具真的被提供给模型", not miss,
          ("缺: %s" % miss) if miss else "共 %d 个: %s" % (len(last), sorted(last)),
          llm=True)


def wait_round_done(db, token, timeout=300):
    t0 = time.time()
    while time.time() - t0 < timeout:
        r = q(db, "SELECT msg_id, message, result, runstatus FROM messagelist "
                  "WHERE message LIKE ? ORDER BY msg_id DESC LIMIT 1", ("%" + token + "%",))
        if r and r[0][3] == 2:
            return r[0]
        time.sleep(3)
    return None


async def send_wait(ev, db, prompt, token, req, sid, timeout=300):
    await ev(call("chat_start", prompt, "", req, sid))
    return await asyncio.to_thread(wait_round_done, db, token, timeout)
# ---------------- 进程事实检查（操作系统视角） ----------------

def pid_alive(pid):
    """Windows: 按 pid 查进程；POSIX: /proc/<pid> 是否存在。"""
    if not pid:
        return False
    if os.name == "nt":
        ps = ("$h=Get-Process -Id %d -ErrorAction SilentlyContinue; "
              "if($h){'ALIVE'}else{'DEAD'}" % pid)
        out = subprocess.run(["powershell", "-NoProfile", "-Command", ps],
                             capture_output=True, text=True).stdout.strip()
        return "ALIVE" in out
    return os.path.exists("/proc/%d" % pid)


def count_exe(name):
    """统计同名活进程数（用基线差值判断"我新起的那个有没有被清掉"）。"""
    if os.name == "nt":
        out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq " + name, "/NH"],
                             capture_output=True, text=True).stdout
        return len([l for l in out.splitlines() if name.lower() in l.lower()])
    n = 0
    for d in glob.glob("/proc/[0-9]*/comm"):
        try:
            with open(d, "rb") as f:
                if f.read().decode(errors="replace").strip() == name:
                    n += 1
        except Exception:
            pass
    return n


def pid_from_text(text):
    """从工具输出/错误文本里抠出 pid。"""
    m = re.search(r'"pid"\s*:\s*(\d+)', text or "")
    if m:
        return int(m.group(1))
    m = re.search(r'pid=(\d+)', text or "")
    if m:
        return int(m.group(1))
    return 0

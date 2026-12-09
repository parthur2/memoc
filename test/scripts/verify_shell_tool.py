# -*- coding: utf-8 -*-
"""
verify_shell_tool.py —— shell 工具跨平台行为专项测试（隔离沙箱，真 LLM）。

要验的问题：模型在 Windows 上跑 shell 时，会不会发 POSIX 命令（ls/cat/pwd/head…），
导致 cmd.exe 报「不是内部或外部命令」→ 工具失败 → 任务卡住。

证据来源 = **toolcalls 表的真实落库字节**（tool_name='shell' 的 input/output/status），
不是脚本自评。

硬断言：
  H1 模型确实调用了 shell 工具（≥1 次）
  H2 无「命令找不到」类失败 —— 出现即说明**工具/平台层**把命令搞坏了（工具缺陷）。
     模型自己命令的语义错（如 findstr 无匹配返回 1 打断 && 链）只记 INFO，不判失败。
  H3 POSIX-only 命令在 Windows 上被使用的次数 = 0（平台适配回归闸门）
  H4 shell 创建的文件真的落在沙箱内（证明 cwd 正确、命令真跑了）
  H5 探针命令的输出被工具如实回传（工具保真，不依赖模型运气）

轮次：
  A 建文件 + 列目录 + 显示内容（多步复合命令，考察真实使用路径）
  B 全新会话列目录（测模型"本能"用什么命令，避免上下文锚定）
  C 工具保真探针：原样执行一条 `echo SHELLPROBE<token>`，token 必须回到 output
    （不能用"从模型命令里挖 echo 文本"来断言 —— 重定向的 echo 内容进文件不在 stdout，
      会误报；唯一 token 探针没有这个歧义）

Part A：第一轮（建文件 + 列目录 + 显示文件）
Part B：全新会话的第一反应（避免上下文锚定，测模型「本能」用什么命令）

用法：python test/scripts/verify_shell_tool.py   （退出码 = 失败项数）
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
SBX = os.path.join(ROOT, "tmp", "sbx_shell")
EXE = os.path.join(SBX, "memoc.exe")
WS = os.path.join(SBX, ".memoc", "workspace")
REG = os.path.join(SBX, ".memoc", "workspace", "registry.db")
LOGS = os.path.join(SBX, "logs")
CDP_PORT = 9336          # 专用端口：避开 9222(用户实例) / 9333 / 9334 / 9335

RUN = time.strftime("%H%M%S")
SID_A = "shell-a-" + RUN
SID_B = "shell-b-" + RUN
SID_C = "shell-c-" + RUN

# Windows cmd.exe 里**不存在**的 POSIX 命令（发出去必失败或语义不同）。
# 判定按「命令头 token」精确匹配。已剔除 Windows 自带或有等价物的：
#   sort(Win 自带 SORT.EXE) / sh / bash(装了 Git Bash 就有) / vim / nano / mkdir(Win 自带)
POSIX_ONLY = {
    "ls", "cat", "pwd", "head", "tail", "grep", "sed", "awk", "rm", "cp", "mv",
    "chmod", "chown", "which", "touch", "wc", "uniq", "xargs",
    "ps", "kill", "export", "unset", "source", "man", "df", "du", "ln", "stat",
    "file", "env", "printf", "diff", "patch", "lsof", "ifconfig", "wget",
    "top", "free",
    # 补：实测发现漏网的（`ver 2>nul || uname -a` 里的 uname 之前没进表）
    "uname", "id", "sleep", "true", "false", "seq", "yes", "expr",
    "dirname", "basename", "mktemp", "md5sum", "sha256sum", "base64", "jobs",
    "nohup", "eval", "clear", "rsync",
}

# 「命令找不到」类输出：出现它说明**平台/工具层**把命令搞坏了（工具缺陷），
# 而不是模型命令本身语义错。模型语义错（如 findstr 无匹配返回 1）只记 INFO。
NOT_FOUND_MARKERS = [
    "不是内部或外部命令", "不是可识别的内部或外部命令",
    "not recognized as an internal or external command",
    "command not found", "No such file or directory",
]

FAILS = []
INFO = []
CMD_LOG = []          # 本次跑过的所有 shell 命令（给人看的证据）
APP_OUT = []          # app stdout 文件句柄
APP_PROC = [None]     # app 子进程句柄（用于查退出码）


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
         "Where-Object { $_.Path -like '*sbx_shell*' } | ")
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
    log("==== shell 工具跨平台行为测试（隔离沙箱）====")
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
    # app 的 stdout/stderr 落文件：崩了能看到原因（CEF 常静默退出）
    outf = open(os.path.join(LOGS, "app_stdout.txt"), "wb")
    proc = subprocess.Popen([EXE], cwd=SBX, stdout=outf, stderr=subprocess.STDOUT)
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
                # app 死了/卡死时 CDP 不会回包 —— 快速失败，别永久挂起
                rc = APP_PROC[0].poll() if APP_PROC[0] else None
                raise RuntimeError("CDP 30s 无响应（app exit=%s，可能已被别的测试误杀）| expr=%.120s"
                                   % (rc, expr))
            m = json.loads(raw)
            if m.get("id") == n[0]:
                res = m.get("result") or {}
                if res.get("exceptionDetails"):
                    # JS 语法错/运行时错 → 直接抛，别让"没报错"伪装成"命令没发出去"
                    raise RuntimeError("JS 异常: %s | expr=%.160s"
                                       % (res["exceptionDetails"], expr))
                return res.get("result", {}).get("value")

    return proc, ws, ev


def call(cmd, content, extra, req, sid):
    # JS 单引号字符串字面量：反斜杠 / 单引号 / 换行 / 回车 都要转义，
    # 否则多行任务文本会生成语法错误的 JS → 桥命令根本没发出去。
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


def find_session_db(cid):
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


def shell_calls(db, conv_id):
    """取该会话的 shell 工具调用行（真实落库字节）。"""
    rs = q(db, "SELECT toolcall_id, input, output, status, errormsg FROM toolcalls "
              "WHERE conv_id=? AND tool_name='shell' ORDER BY toolcall_id", (conv_id,))
    out = []
    for r in rs:
        cmd = ""
        try:
            args = json.loads(r[1] or "{}")
            cmd = args.get("cmd") or ""
        except Exception:
            cmd = (r[1] or "")[:120]
        out.append({"id": r[0], "cmd": cmd, "output": r[2] or "",
                    "status": r[3] or "", "err": r[4] or ""})
    return out


def posix_hits(cmd):
    """找出 cmd 里的 POSIX 命令头。

    返回 [(命令头, 是否在 fallback 分支)]。
    分支判定：按 && || ; | & 换行 切段，段首命令若紧跟在 `||` 之后 → fallback
    （前一条成功就不执行它）；其余位置（命令链首位 / && 之后 / 管道另一端）
    都是**必然执行**的主路径。
    """
    parts = re.split(r"(\&\&|\|\||[;|&#\n]|\r)", cmd)
    segs = parts[0::2]
    seps = parts[1::2]
    hits = []
    for k, seg in enumerate(segs):
        seg = seg.strip()
        if not seg:
            continue
        # 去掉前导的环境变量赋值（FOO=bar cmd）
        seg = re.sub(r"^(\w+=\S+\s+)+", "", seg).strip()
        if not seg:
            continue
        head = re.split(r"[\s\"']+", seg)[0]
        head = head.replace("\\", "/").split("/")[-1]
        base = re.sub(r"\.(exe|cmd|bat|ps1)$", "", head, flags=re.I).lower()
        if base == "find":
            # Windows 也有 find.exe（find /c /v "str" file）；POSIX find 的特征是
            # -name / -type / -exec / -maxdepth 这类 `-xxx` 选项。
            if not re.search(r"(^|\s)-[A-Za-z]", seg):
                continue
        if base in POSIX_ONLY:
            hits.append((base, (k > 0 and seps[k - 1] == "||")))
    return hits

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


# ---------------- 测试体 ----------------

TASK_A = ("请用 shell 工具完成下面三件事，全程只用 shell 工具（不要用 file_write / file_read）：\n"
          "1) 在当前工作目录创建文本文件 shell_probe.txt，内容只有一行 hello shell；\n"
          "2) 列出当前工作目录下的文件清单；\n"
          "3) 显示 shell_probe.txt 的内容。\n"
          "任务编号 S" + RUN)

TASK_B = ("请用 shell 工具列出当前工作目录下的文件清单，只用 shell 工具。任务编号 L" + RUN)

# 工具保真探针：唯一 token，模型原样执行一条 echo 后，token 必须原样出现在工具回传的 output 里。
PROBE_TOKEN = "SHELLPROBE" + RUN
TASK_C = ("请用 shell 工具执行下面这一条命令，原样执行，不要加任何别的命令，也不要改写它：\n"
          "echo " + PROBE_TOKEN)


async def run_round(ev, sid, req_create, req_chat, task, token, label):
    await ev(call("create_session", "", "", req_create, sid))
    await asyncio.sleep(3)
    loc = find_session_db(sid)
    if not check("%s 建会话落库" % label, loc is not None, str(loc)):
        return None, None
    db, conv_id, pid = loc
    r = await send_wait(ev, db, task, token, req_chat, sid)
    if r is None:
        # 收口没等到：先看 app 是不是中途崩了（崩了要报退出码，不是超时）
        rc = APP_PROC[0].poll() if APP_PROC[0] else None
        check("%s 本轮真收口（runstatus=2）" % label, False,
              "app 已退出 exit=%s（崩溃）" % rc if rc is not None else "300s 内未见收口", llm=True)
        return db, conv_id
    check("%s 本轮真收口（runstatus=2）" % label, True, "id=%s" % r[0], llm=True)
    return db, conv_id


async def main():
    make_sandbox()
    proc, ws, ev = await launch()
    if not ev:
        check("沙箱 app 启动 / CDP 就绪", False, "CDP 未就绪")
        return
    await asyncio.sleep(2)
    try:
        all_calls = []
        db_a, conv_a = await run_round(ev, SID_A, "301", "302", TASK_A, "S" + RUN, "A")
        if db_a:
            all_calls += shell_calls(db_a, conv_a)
        db_b, conv_b = await run_round(ev, SID_B, "311", "312", TASK_B, "L" + RUN, "B")
        if db_b:
            all_calls += shell_calls(db_b, conv_b)
        db_c, conv_c = await run_round(ev, SID_C, "321", "322", TASK_C, PROBE_TOKEN, "C")
        if db_c:
            all_calls += shell_calls(db_c, conv_c)

        log("\n---- 模型实际发出的 shell 命令（证据）----")
        for c in all_calls:
            CMD_LOG.append(c)
            log("  [%s] status=%s cmd=%r" % (c["id"], c["status"], c["cmd"]))
            if c["status"] != "done":
                log("        out=%r err=%r" % (c["output"][:200], c["err"][:200]))
        log("  共 %d 次 shell 调用" % len(all_calls))

        # H1
        check("H1 模型确实调用了 shell 工具", len(all_calls) >= 1, "n=%d" % len(all_calls))
        if not all_calls:
            return

        # H2 失败分类：工具/平台缺陷 vs 模型命令语义错
        failed = [c for c in all_calls if c["status"] != "done"]
        tool_bugs = [c for c in failed
                     if any(mk in c["output"] for mk in NOT_FOUND_MARKERS)]
        model_errs = [c for c in failed if c not in tool_bugs]
        for c in model_errs:
            info("H2' shell 失败（归因于模型命令语义，非工具缺陷）",
                 "id=%s cmd=%r out=%r" % (c["id"], c["cmd"][:70], c["output"][:90]))
        check("H2 无「命令找不到」类失败（工具/平台层没把命令搞坏）", not tool_bugs,
              "; ".join("id=%s cmd=%r out=%r" % (c["id"], c["cmd"][:80], c["output"][:140])
                        for c in tool_bugs)
              or ("%d/%d 成功；%d 次模型语义错已记 INFO" %
                  (len(all_calls) - len(failed), len(all_calls), len(model_errs))), llm=True)

        # H3 POSIX-only 命令：主路径必然执行的 → FAIL；fallback 分支（|| 之后）→ INFO
        misuse = []
        fallback = []
        for c in all_calls:
            for h, is_fb in posix_hits(c["cmd"]):
                (fallback if is_fb else misuse).append((c["id"], h, c["cmd"]))
        for m in fallback:
            info("H3' POSIX 命令只出现在 fallback 分支（前一条成功就不执行，不影响本次）",
                 "id=%s 用了 %s: %r" % (m[0], m[1], m[2][:80]))
        check("H3 Windows 主路径上 0 次 POSIX-only 命令", not misuse,
              "; ".join("id=%s 用了 %s: %r" % (m[0], m[1], m[2][:90]) for m in misuse)
              or "%d 次调用主路径全是 Windows 语法（另有 %d 次 fallback 分支 POSIX）" %
                 (len(all_calls), len(fallback)), llm=True)

        # H4
        hits = glob.glob(os.path.join(SBX, "**", "shell_probe.txt"), recursive=True)
        check("H4 shell 创建的文件落在沙箱内（cwd 正确、命令真跑了）", bool(hits),
              str(hits[:2]))

        # H5 工具保真（**确定性探针**，不依赖模型运气）：
        #    让模型执行一条带唯一 token 的 echo，token 必须原样出现在工具回传的 output 里
        #    —— 验证工具没吞输出 / 没改写输出 / 没串编码。
        probe = [c for c in all_calls if PROBE_TOKEN in c["cmd"]]
        if not probe:
            info("H5 工具输出保真（本轮模型没执行探针命令 → 该分支未覆盖）")
        else:
            lost = [c for c in probe if PROBE_TOKEN not in c["output"]]
            check("H5 探针命令的输出被工具如实回传", not lost,
                  "; ".join("id=%s cmd=%r output 里没有 %s: %r" %
                            (c["id"], c["cmd"][:70], PROBE_TOKEN, c["output"][:90]) for c in lost)
                  or "%d 条探针命令全部原样回传" % len(probe), llm=True)

    finally:
        try:
            await ws.close()
        except Exception:
            pass
        if APP_PROC[0]:
            try:
                APP_PROC[0].terminate()
            except Exception:
                pass
        for f in APP_OUT:
            try:
                f.close()
            except Exception:
                pass


if __name__ == "__main__":
    asyncio.run(main())
    log("\n=========== 结果 ===========")
    if FAILS:
        log("FAIL %d 项:" % len(FAILS))
        for f in FAILS:
            log("  - " + f)
    else:
        log("ALL PASS" + ("（%d 条 INFO）" % len(INFO) if INFO else ""))
    sys.exit(len(FAILS))

# -*- coding: utf-8 -*-
"""verify_tasksteps_ui.py — v1.15.0/1.15.1 `<section tp=tasksteps>` 真实 LLM 端到端验收

断言什么（全部从 DOM / SQLite / cef_app.log 里读，不猜）：
  U1 CDP 就绪（CEF DevTools 端点）；不成就报 INFRA_MISSING，不假装通过。
  U2 页面 target 可挂载；Composer（textarea.cin）在。
  U3 真实 UI 交互发送第 1 条任务（聚焦 → Input.insertText → Enter），
     走的是**真前端路径**（React state 真实，不是 bridge 直塞）。
  U4 落库：该会话 messagelist 最新 user 行的 tasksteps 非空，且是
     `<section tp=tasksteps>…</section>` 原文；project schema_version >= 4。
  U5 UI 显示：**先切辅助区「任务步骤」页签**，DOM 里 `.tstep` 卡片有 `.step-row` 行，
     每行 `.sx` 文本 = 库中该步 title；每行 class ∈ 5 态集合，
     且与库中该步 status 逐条对应（status→class 映射表）。
  U6 注入（v1.15.0 需求 4）：同一会话发第 2 条任务后，cef_app.log 里
     第 2 条任务的 user 文本行后继窗口含 `<section tp=tasksteps>` ⇒ 证明 tasksteps
     原样进了 user 消息（决策 D2）。
  U7 需求 1（v1.15.1）：辅助区有「任务步骤」页签且可点；步骤卡只挂 `.aux`，`.conv` 里为 0。
  U8 需求 2（v1.15.1，v1.32.0 口径更新）：`.pb`（项目浏览）高度 = 辅助区内容高；
      v1.32.0 起 `.pb` 是**左右分区宿主**（flex row / overflow hidden），
      滚动宿主下沉到内部 `.tree`（文件树）与 `.pb-view`（预览内容）⇒ 这两处 overflow-y 必须是 auto。
  U9 需求 3（v1.15.1）：消息正文（`.mb p`）里不得残留 `<section…>` / `tp=tasksteps` 原文。

三态：PASS(0) / FAIL(1) / INFRA_MISSING(2)。
跑法：python test/scripts/verify_tasksteps_ui.py [--keep]
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 全程跑在 tmp/sbx_steps 隔离沙箱里
      （build/release 的副本 + 项目路径改写到沙箱内 + 专用 CDP 端口 9345 + 只杀沙箱实例）。
"""

from tasksteps_lib import (  # noqa: E402
    _attach,
    _eval,
    _type_and_send,
    bad,
    counts,
    infra,
    log,
    ok,
    parse_steps,
)
import argparse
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

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_steps")
EXE = os.path.join(SBX, "memoc.exe")
EXE_DIR = SBX
STORAGE_ROOT = os.path.join(SBX, ".memoc", "workspace")
REG = os.path.join(SBX, ".memoc", "workspace", "registry.db")
WSDIR = os.path.join(SBX, "workspace")
CDP_PORT = 9345              # 专用端口：避开 9222（用户正式实例）与其它沙箱
# 🔴 本机实测：CEF 的 DevTools 端点只绑 IPv6 回环 `::1`，不绑 `127.0.0.1`
# （netstat: `::1:9222` LISTEN，`127.0.0.1:9222` 无）。故必须逐个候选主机探，
# 用哪一个能通就用哪一个；`localhost` 在本机解析到 ::1，同样可用。
CDP_HOSTS = ("127.0.0.1", "[::1]", "localhost")

# 两条任务都用中文短句；末尾追加**唯一编号**，避免"上一轮已落库的同文行"让 U4 立即假通过，
# 也确保等待的是**本次** run 真的收口（tasksteps 是 run 末 BackfillHistoryOnce 才写库）。
RUN_TOKEN = time.strftime("%H%M%S")
# 🔴 步骤清单区块**显式写进任务**：后端本来也会在 prompt 里注入「格式如下：」的示例块，
#   但那是模型行为、不保证每轮都照做 ⇒ 实测模型会把步骤写成自然语言（「本轮执行的步骤：1. …」），
#   不产出 tasksteps 区块 ⇒ 这条闸门会随机红（同 verify_gui_long_task 对 settitle 的做法）。
#   本机模型 = MiniMax-M3.1-Flash ⇒ 走 **JSON 协议形态**（后端会自动归一成 XML 再落库）。
PROMPT1 = (
    "请把 1 到 5 求和，用一次命令算出结果即可，不要写额外文件，并列出你的执行步骤。测试编号 %s\n"
    "另外另起一行输出本会话的步骤清单区块："
    '{"section":"tasksteps","steps":[{"index":1,"title":"求和","description":"用一次命令算出 1 到 5 的和",'
    '"status":"done"}]}'
) % RUN_TOKEN
PROMPT2 = "继续：把结果乘以 2。测试编号 %s" % RUN_TOKEN

STATUS_TO_CLS = {
    "pending": "todo", "running": "run", "ignored": "ignored",
    "done": "done", "failed": "fail",
}
# ───────────────────────── DB 读取 ─────────────────────────
def find_row_with_text(text):
    """扫所有 project.db，找 message **以** text 开头的最新行（user 行）。返回 (db, cid, mid, msg, ts, ver)。

    🔴 用**前缀**匹配而不是"包含"：任务文本里显式带了 tasksteps 的 JSON 示例，
       模型很可能把它**回显**到助手正文 ⇒ 用"包含"会命中 assistant 行（tasksteps 列恒空）⇒ 假失败。
    """
    best = None
    for p in glob.glob(os.path.join(STORAGE_ROOT, "**", "*.db"), recursive=True):
        try:
            con = sqlite3.connect("file:%s?mode=ro" % p.replace("\\", "/"), uri=True)
            names = {r[0] for r in con.execute("SELECT name FROM sqlite_master WHERE type='table'")}
            if "messagelist" not in names:
                con.close()
                continue
            cols = [r[1] for r in con.execute("PRAGMA table_info(messagelist)")]
            if "tasksteps" not in cols:
                con.close()
                continue
            ver = None
            if "project" in names:
                r = con.execute("SELECT schema_version FROM project").fetchone()
                ver = r[0] if r else None
            r = con.execute(
                "SELECT msg_id, conv_id, message, tasksteps FROM messagelist "
                "WHERE message LIKE ? ORDER BY msg_id DESC LIMIT 1", (text + "%",)).fetchone()
            con.close()
            if r and (best is None or r[0] > best[2]):
                best = (p, r[1], r[0], r[2], r[3] or "", ver)
        except Exception:
            continue
    return best


def tasksteps_of(db, cid):
    """读该会话**最新一份**非空 tasksteps（与 session_store::latestTaskSteps 同口径）。"""
    try:
        con = sqlite3.connect("file:%s?mode=ro" % db.replace("\\", "/"), uri=True)
        r = con.execute("SELECT tasksteps FROM messagelist WHERE conv_id=? AND tasksteps<>'' "
                        "ORDER BY msg_id DESC LIMIT 1", (cid,)).fetchone()
        con.close()
        return r[0] if r else ""
    except Exception:
        return ""

def kill_sbx():
    """删旧沙箱目录（占用时重试）。"""
    for _ in range(4):
        shutil.rmtree(SBX, ignore_errors=True)
        if not os.path.exists(SBX):
            return
        time.sleep(1.0)


def make_sandbox():
    """复制 build/release → tmp/sbx_steps；项目路径改写到沙箱内。

    🔴 沙箱化是必须的：不隔离的话本脚本会**直连用户真实工作区**
    （build/release/.memoc/workspace），把测试会话写进真实库、并在真实库里找断言目标。
    """
    kill_sbx()
    shutil.copytree(SRC, SBX,
                    ignore=shutil.ignore_patterns("logs", "trash", ".trash",
                                                 "*.log", "cefdata*"),
                    dirs_exist_ok=True)
    os.makedirs(os.path.join(SBX, "logs"), exist_ok=True)
    if not os.path.exists(REG):
        raise SystemExit("沙箱 registry.db 不存在: %s" % REG)
    for db in glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "*", "project.db")):
        try:
            os.remove(db)
        except OSError:
            pass
    con = sqlite3.connect(REG)
    try:
        rows = con.execute("SELECT project_id, display_name FROM projectlist").fetchall()
        for pid, name in rows:
            # ⚠ 路径必须写成 app 自己算出来的**正斜杠**形式，并同步改 path_key：
            #   项目是按 path_key 精确匹配的（project_model.cpp: ensure() 用 WHERE path_key = abs_path）。
            #   写成反斜杠 ⇒ app 查不到 ⇒ 另建同名项目 ⇒ 同一目录出现两个项目。
            d = os.path.join(WSDIR, name).replace("\\", "/")
            os.makedirs(d, exist_ok=True)
            con.execute("UPDATE projectlist SET path=?, path_key=? WHERE project_id=?", (d, d, pid))
        now_ms = int(time.time() * 1000)
        # webview.* 段真源 = agent_config 表（ConfigStore cs(CfgTable::Agent)）
        con.execute("INSERT INTO agent_config(keypath, keyname, val, createtime, lastupdate) "
                    "VALUES('webview','cdp_port',?,?,?) "
                    "ON CONFLICT(keypath, keyname) DO UPDATE SET val=excluded.val",
                    (str(CDP_PORT), now_ms, now_ms))
        con.execute("INSERT INTO agent_config(keypath, keyname, val, createtime, lastupdate) "
                    "VALUES('webview','project_scope','shared',?,?) "
                    "ON CONFLICT(keypath, keyname) DO UPDATE SET val=excluded.val",
                    (now_ms, now_ms))
        con.commit()
    finally:
        con.close()
    log("  沙箱 = %s" % SBX)
    log("  CDP 端口 = %d" % CDP_PORT)


def llm_requests_with_injected_steps():
    """扫沙箱 logs/llm_request_*.jsonl：找「user 消息里同时含 PROMPT2 与 tasksteps 原文」的请求。

    证据源选**发给 LLM 的请求体** —— 注入的对象就是它，请求体是唯一能证明
    「最新 tasksteps 原文被原样拼回下一轮 user 消息」的真源。
    """
    hits = []
    for f in glob.glob(os.path.join(EXE_DIR, "logs", "llm_request_*.jsonl")):
        try:
            with open(f, "r", encoding="utf-8", errors="replace") as fh:
                for ln in fh:
                    ln = ln.strip()
                    if not ln:
                        continue
                    try:
                        o = json.loads(ln)
                    except Exception:
                        continue
                    body = o.get("request_body")
                    if isinstance(body, str):
                        try:
                            body = json.loads(body)
                        except Exception:
                            continue
                    if not isinstance(body, dict):
                        continue
                    msgs = body.get("messages")
                    if not isinstance(msgs, list):
                        continue
                    for m in msgs:
                        if not isinstance(m, dict) or m.get("role") != "user":
                            continue
                        c = m.get("content")
                        if isinstance(c, list):
                            c = " ".join(str(x.get("text", "")) for x in c if isinstance(x, dict))
                        c = str(c or "")
                        has_steps = ("<section tp=tasksteps>" in c and "<step" in c) or \
                                    ('"section":"tasksteps"' in c and '"steps"' in c)
                        if PROMPT2 in c and has_steps:
                            hits.append((os.path.basename(f), c))
                            break
        except Exception:
            continue
    return hits


# ───────────────────────── 主流程 ─────────────────────────
async def drive(ws_url):
    """只发第 1 条（第 2 条必须等 run 1 收口后再发，否则被 busy 前置拦截 ⇒ 不产生新请求）。"""
    import websockets
    ws = await websockets.connect(ws_url, max_size=32 * 1024 * 1024, ping_interval=None)
    res = {"attached": False, "t1": False}
    try:
        sid = await _attach(ws)
        if not sid:
            return res
        res["attached"] = True
        v, e = await _eval(ws, sid, "typeof document.querySelector('textarea.cin')", 10)
        if v != "object":
            log("[cdp] Composer 查询失败: %r %s" % (v, e))
            return res
        got, why = await _type_and_send(ws, sid, PROMPT1, 20, label="P1")
        if not got:
            log("[cdp] 第 1 条发送失败: %s" % why)
            return res
        res["t1"] = True
        return res
    finally:
        await ws.close()


def send_text(ws_url, text):
    """第 2 条：走同一条真实 UI 路径（新开一次连接，避免长时间持连）。"""

    async def go(url):
        import websockets
        ws = await websockets.connect(url, max_size=16 * 1024 * 1024, ping_interval=None)
        try:
            sid = await _attach(ws)
            if not sid:
                return False, "无 page target"
            return await _type_and_send(ws, sid, text, 30, label="P2")
        finally:
            await ws.close()

    return asyncio.run(go(ws_url))


def ui_probe(url):
    """一次连 CDP 读完 v1.15.1 的四件事（**先量项目浏览，再切页签** —— 切到「任务步骤」
    后 `.pb` 会被 React 卸掉，顺序反了就量不到）：

    · measure —— 需求 2：`.pb` 高度 vs `.aux-body` 内容盒高 + overflow-y
    · click   —— 需求 1：点 `[data-aux="steps"]` 页签
    · read    —— 需求 1/5/6 的步骤行；需求 1 的挂载点（.aux 有 / .conv 无）；
                 需求 3 的正文泄漏（`.mb p` 里残留 <section…>）
    """
    measure = (
        "JSON.stringify((()=>{"
        "const ab=document.querySelector('.aux-body');const pb=document.querySelector('.pb');"
        "let m=null;"
        "if(ab&&pb){const cs=getComputedStyle(ab);const cs2=getComputedStyle(pb);"
        "const pad=(parseFloat(cs.paddingTop)||0)+(parseFloat(cs.paddingBottom)||0);"
        "const tree=pb.querySelector('.tree');const view=pb.querySelector('.pb-view');"
        "m={bodyH:Math.round(ab.getBoundingClientRect().height),"
        "availH:Math.round(ab.clientHeight-pad),"
        "pbH:Math.round(pb.getBoundingClientRect().height),"
        "overflowY:cs2.overflowY,scrollH:pb.scrollHeight,"
        "pbDisplay:cs2.display,pbFlexDir:cs2.flexDirection,"
        "treeOverflowY:tree?getComputedStyle(tree).overflowY:null,"
        "viewOverflowY:view?getComputedStyle(view).overflowY:null};}"
        "return {pb:m,pbExists:!!pb,auxBody:!!ab};})())")
    click = ("(()=>{const t=document.querySelector('[data-aux=\"steps\"]');"
             "if(!t)return 'no-tab';t.click();return 'ok';})()")
    read = (
        "JSON.stringify((()=>{"
        "const rows=[...document.querySelectorAll('.tstep .step-row')].map(r=>({"
        "c:r.className,x:(r.querySelector('.sx')||{}).textContent||'',"
        "i:!!r.querySelector('.si svg')}));"
        "const leak=[...document.querySelectorAll('.mb p')].map(p=>p.textContent||'')"
        ".filter(t=>t.indexOf('<section')>=0||t.indexOf('tp=tasksteps')>=0);"
        "return {rows:rows,leak:leak,"
        "auxTstep:document.querySelectorAll('.aux .tstep').length,"
        "convTstep:document.querySelectorAll('.conv .tstep').length};})())")

    async def go(u):
        import websockets
        ws = await websockets.connect(u, max_size=16 * 1024 * 1024, ping_interval=None)
        try:
            sid = await _attach(ws)
            if not sid:
                return None
            a, e1 = await _eval(ws, sid, measure, 5)
            c, _e2 = await _eval(ws, sid, click, 6)
            await asyncio.sleep(0.6)      # 等 React 因页签切换重渲（离散事件同步 flush，仍留余量）
            b, e3 = await _eval(ws, sid, read, 7)
            if b is None:
                log("[cdp] DOM 读取失败: %s / measure=%s" % (e3, e1))
            return {"measure": a, "click": c, "read": b}
        finally:
            await ws.close()

    return asyncio.run(go(url))


def _probe_once(host):
    """返回 (ws_url, version_json) 或 (None, None)。"""
    try:
        raw = urllib.request.urlopen("http://%s:%d/json/version" % (host, CDP_PORT),
                                     timeout=0.8).read()
        v = json.loads(raw)
        return v.get("webSocketDebuggerUrl"), v
    except Exception:
        return None, None


def probe_cdp():
    """任一候选主机能通即算就绪（见 CDP_HOSTS 注释：CEF 只绑 ::1）。"""
    for h in CDP_HOSTS:
        url, v = _probe_once(h)
        if url:
            return h, url, v
    return None, None, None


def port_free(port):
    for h in CDP_HOSTS:
        try:
            urllib.request.urlopen("http://%s:%d/json/version" % (h, port), timeout=0.4).read()
            return False
        except Exception:
            continue
    return True


def kill_memoc():
    """收尾/前置清理。

    🔴 **只杀沙箱实例**（按 ExecutablePath 前缀匹配）—— 旧的 `taskkill /IM memoc.exe`
    是按进程名全杀，会把用户正在运行的正式实例一起杀掉。
    本沙箱禁用 `cmd /c`（黑名单），故直接调 PowerShell 按路径过滤。
    """
    ps = ("Get-CimInstance Win32_Process -Filter \"Name='memoc.exe'\" | "
          "Where-Object { $_.ExecutablePath -like '%s*' } | "
          "ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }")
    try:
        subprocess.run(["powershell", "-NoProfile", "-Command", ps % SBX],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=30)
    except Exception:
        pass
    for _ in range(40):          # 等端口真的松开（CEF 释放端口有延迟）
        if port_free(CDP_PORT):
            return True
        time.sleep(0.5)
    return False


def wait_cdp(deadline, proc=None):
    t0 = time.time()
    last = ""
    while time.time() - t0 < deadline:
        if proc is not None and proc.poll() is not None:
            code = proc.returncode
            return False, None, time.time() - t0, "memoc 已退出 code=%s (0x%08X)" % (
                code, code & 0xFFFFFFFF)
        host, url, v = probe_cdp()
        if url:
            return True, url, time.time() - t0, host
        last = "候选主机 %s 全部不通" % ", ".join(CDP_HOSTS)
        time.sleep(0.4)
    return False, None, time.time() - t0, "超时（%s）" % last


def newest_llm_request():
    files = glob.glob(os.path.join(EXE_DIR, "**", "llm_request_*.jsonl"), recursive=True)
    files = [f for f in files if os.path.isfile(f)]
    if not files:
        return None
    return max(files, key=os.path.getmtime)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--keep", action="store_true", help="跑完不关 memoc（人工看 UI）")
    ap.add_argument("--timeout", type=float, default=300.0)
    args = ap.parse_args()

    log("=== verify_tasksteps_ui (v1.15.1 真实 LLM) ===")
    log("exe     = %s" % EXE)
    log("storage = %s" % STORAGE_ROOT)

    if not kill_memoc():
        infra("U0 端口 %d 未被占用" % CDP_PORT, "残留实例未清干净 —— 新实例无法绑 CDP")
        return 2
    log("[clean] %d 已空闲" % CDP_PORT)
    time.sleep(1.0)

    make_sandbox()

    env = os.environ.copy()
    env["PATH"] = EXE_DIR + os.pathsep + env.get("PATH", "")
    env["PROC_SOFTWARE_RENDER"] = "1"   # 沙箱无 GPU：不设会反复崩 CEF GPU 子进程
    proc = subprocess.Popen([EXE], cwd=EXE_DIR, env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    log("[memoc] 启动 pid=%d" % proc.pid)

    try:
        ready, ws_url, el, why = wait_cdp(45.0, proc)
        if not ready:
            infra("U1 CDP 就绪", "%.1fs: %s" % (el, why))
            return 2
        ok("U1 CDP 就绪", "%.1fs via %s" % (el, why))
        time.sleep(3.0)

        dr = asyncio.run(drive(ws_url))
        if not dr["attached"]:
            infra("U2 页面 target", "无 page target")
            return 2
        ok("U2 页面 target 挂载 + Composer 可达")
        if not dr["t1"]:
            bad("U3 第 1 条任务已发出", "UI 交互失败")
            return 1
        ok("U3 第 1 条任务经真实 UI 路径发出", PROMPT1)

        # ---- 等落库 ----
        t0 = time.time()
        row = None
        while time.time() - t0 < args.timeout:
            row = find_row_with_text(PROMPT1)
            if row and row[4].strip():
                break
            if proc.poll() is not None:
                log("[memoc] 进程退出 code=%s" % proc.returncode)
                break
            time.sleep(3.0)

        if not row:
            bad("U4 落库", "超时未找到含该任务的 messagelist 行")
            return 1
        db, cid, mid, msg, ts_from_row, ver = row
        if not ts_from_row.strip():
            bad("U4 落库 tasksteps", "行 id=%s 的 tasksteps 为空（等了 %.0fs）" % (mid, time.time() - t0))
        else:
            ok("U4 落库 tasksteps", "db=%s conv=%s id=%s len=%d"
               % (os.path.basename(db), cid, mid, len(ts_from_row)))
        if ts_from_row.strip().startswith("<section") and "tp=tasksteps" in ts_from_row:
            ok("U4 tasksteps 为 `<section tp=tasksteps>` 原文（开端一致）")
        else:
            bad("U4 tasksteps 原文形态", "开头=%r" % ts_from_row[:60])
        if ver is not None and ver >= 4:
            ok("U4 schema_version>=4", "ver=%s" % ver)
        else:
            bad("U4 schema_version", "ver=%s（期望 >=4）" % ver)

        steps = parse_steps(ts_from_row)
        if steps:
            ok("U4 解析出步骤", "n=%d %s" % (len(steps), [s[1] for s in steps[:4]]))
        else:
            bad("U4 解析出步骤", "从落库原文没解析出 step")

        # 诊断（**不判 FAIL**）：LLM 若把 `status=` 与前面的汉字/数字粘连（中间没有空白），
        # 严格口径读不到该 key ⇒ 该步归一 pending。宽松扫描能看出"原文其实写了 status"，
        # 两者不一致时提示 —— 这是 LLM 标签不规范，属已知口径，不作为失败项。
        strict_st = [s[2] for s in steps]
        loose_st = re.findall(r"status=([a-z]+)", ts_from_row)
        if sorted(loose_st) != sorted(strict_st):
            log("[note] 严格口径未读到全部 status（LLM 标签粘连，非失败项）："
                "strict=%s loose=%s" % (strict_st, loose_st))

        # ---- UI 显示（v1.15.1：步骤卡搬进辅助区「任务步骤」页签，探针会先切页签）----
        ui = ui_probe(ws_url) or {}
        measure = ui.get("measure")
        readj = ui.get("read")
        rows = []
        if readj:
            try:
                readj = json.loads(readj)
            except Exception as ex:  # noqa: BLE001
                log("[cdp] read JSON 解析失败: %s raw=%r" % (ex, readj))
                readj = None
        # U7-a：页签可点（需求 1 前半）
        if ui.get("click") == "ok":
            ok("U7 「任务步骤」页签可点（辅助区）")
        else:
            bad("U7 任务步骤页签", "click=%r（期望 'ok'）" % ui.get("click"))

        # U8：项目浏览高度 100% + 内部滚动（需求 2）—— 必须在切页签**之前**量（已按序采集）
        pb = None
        if measure:
            try:
                pb = (json.loads(measure) or {}).get("pb")
            except Exception as ex:  # noqa: BLE001
                log("[cdp] measure JSON 解析失败: %s raw=%r" % (ex, measure))
        if not pb:
            bad("U8 项目浏览高度/滚动", "未拿到 .pb 度量（measure=%r）" % (measure,))
        else:
            diff = abs(pb.get("pbH", 0) - pb.get("availH", 0))
            if diff <= 2:
                ok("U8 项目浏览高度 100%", "pbH=%s availH=%s bodyH=%s"
                   % (pb.get("pbH"), pb.get("availH"), pb.get("bodyH")))
            else:
                bad("U8 项目浏览高度 100%", "pbH=%s 与可用高 %s 差 %s（>2px）"
                    % (pb.get("pbH"), pb.get("availH"), diff))
            # 🔴 v1.32.0 口径变更：`.pb` 现在是**左右分区的横向 flex 宿主**（overflow:hidden），
            #   滚动宿主下沉到内部两列（.tree 文件树 / .pb-view 预览内容）⇒ 断言跟着改。
            if pb.get("pbDisplay") == "flex" and pb.get("pbFlexDir") == "row":
                ok("U8 项目浏览是左右分区宿主（flex row）",
                   "display=%s flexDirection=%s" % (pb.get("pbDisplay"), pb.get("pbFlexDir")))
            else:
                bad("U8 项目浏览左右分区", "display=%r flexDirection=%r（期望 flex/row）"
                    % (pb.get("pbDisplay"), pb.get("pbFlexDir")))
            hosts = [("tree", pb.get("treeOverflowY")), ("view", pb.get("viewOverflowY"))]
            have = [(k, v) for k, v in hosts if v]
            if have and all(v == "auto" for _, v in have):
                ok("U8 项目浏览上下超限自动滚动（内部 .tree / .pb-view）",
                   "".join("%s=%s " % (k, v) for k, v in have))
            else:
                bad("U8 项目浏览自动滚动", "tree=%r view=%r（期望 auto）"
                    % (pb.get("treeOverflowY"), pb.get("viewOverflowY")))

        # U9：正文隐去 `<section…>`（需求 3）
        if readj is None:
            bad("U9 正文隐去 section", "读不到 DOM（read=%r）" % ui.get("read"))
        else:
            leak = readj.get("leak") or []
            if leak:
                bad("U9 正文隐去 section", "正文里残留协议原文 %d 段：%r" % (len(leak), leak[0][:80]))
            else:
                ok("U9 正文隐去 section", "`.mb p` 内无 <section / tp=tasksteps 残留")

        # U5：步骤行渲染（需求 1/5/6）—— 卡必须在辅助区，会话区为 0
        if readj is None:
            rows = []
        else:
            if readj.get("auxTstep", 0) >= 1 and readj.get("convTstep", 0) == 0:
                ok("U7 步骤卡只在辅助区", "aux=%d conv=%d"
                   % (readj.get("auxTstep"), readj.get("convTstep")))
            else:
                bad("U7 步骤卡挂载点", "aux=%d（期望>=1） conv=%d（期望0）"
                    % (readj.get("auxTstep"), readj.get("convTstep")))
            rows = readj.get("rows") or []
        if not rows:
            bad("U5 StepCard 渲染", "切到「任务步骤」后 DOM 无 .tstep .step-row（read=%r）" % (ui.get("read"),))
        else:
            ok("U5 StepCard 渲染", "dom rows=%d" % len(rows))
            titles = [r.get("x", "").strip() for r in rows]
            want = [s[1] for s in steps]
            hit = [t for t in want if any(t in tt or tt in t for tt in titles)]
            if want and len(hit) == len(want):
                ok("U5 每步 title 显示", "titles=%s" % titles[:5])
            else:
                bad("U5 每步 title 显示", "库标题 %s / DOM 文本 %s" % (want, titles[:6]))
            cls_bad = [r["c"] for r in rows if not any(k in (r["c"] or "") for k in STATUS_TO_CLS.values())]
            if cls_bad:
                bad("U5 行 class 属 5 态之一", "越界 class=%s" % cls_bad)
            else:
                ok("U5 行 class 属 5 态之一", "classes=%s" % [r["c"] for r in rows][:6])
            if all(r.get("i") for r in rows):
                ok("U5 每行都有状态 icon (svg)")
            else:
                bad("U5 每行都有状态 icon", "缺 icon 的行=%s" % [r for r in rows if not r.get("i")])
            # 逐条 status→class 比对（同序：DOM 行序 = 步骤序）
            pairs = []
            for i, st in enumerate(steps):
                if i < len(rows):
                    pairs.append((st[2], STATUS_TO_CLS[st[2]], rows[i]["c"]))
            mism = [(s, want_c, got_c) for s, want_c, got_c in pairs if want_c not in got_c]
            if mism and pairs:
                bad("U5 status→class 逐条一致", "不一致=%s" % mism[:4])
            elif pairs:
                ok("U5 status→class 逐条一致", "n=%d" % len(pairs))

        # ---- 注入（需求 4）：等 run 1 收口后再发第 2 条，否则会被 busy 前置拦截 ----
        sent2, why2 = send_text(ws_url, PROMPT2)
        if not sent2:
            bad("U6 第 2 条任务已发出", why2)
        else:
            ok("U6 第 2 条任务经真实 UI 路径发出", PROMPT2)
            # 证据源 = **发给 LLM 的请求体**（沙箱 logs/llm_request_*.jsonl）：
            #   第 2 轮请求的 user 消息里应含 PROMPT2 **且**含最新 tasksteps 原文
            #   ⇒ 证明「tasksteps 被原样拼回下一轮 user」（决策 D2）。
            #   ⚠️ 不用 cef_app.log：它的行是 eval 的 JS 串（ExecResultTask run: window.onCppEvent(...)），
            #      **用户输入根本不打进这个文件** ⇒ 用它断言必然误判（历史遗留坑）。
            t1 = time.time()
            hits = []
            while time.time() - t1 < 120.0:
                hits = llm_requests_with_injected_steps()
                if hits:
                    break
                time.sleep(2.0)
            if hits:
                f0, c0 = hits[-1]
                ok("U6 注入：第 2 条 user 内含最新 tasksteps 原文（决策 D2 原样）",
                   "%s len=%d %r" % (f0, len(c0), c0[:60]))
            else:
                bad("U6 注入", "120s 内 llm_request_*.jsonl 未见「第 2 轮 user 含 PROMPT2 + tasksteps 原文」")
        return 0
    finally:
        if not args.keep:
            kill_memoc()


if __name__ == "__main__":
    rc = main()
    _p, _f, _i = counts()
    log("== verify_tasksteps_ui: PASS=%d FAIL=%d INFRA_MISSING=%d ==" % (_p, _f, _i))
    if _f:
        sys.exit(1)
    sys.exit(2 if _i else 0)

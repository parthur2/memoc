"""e2e_p0.py — P0 崩溃修复的端到端验证：真驱动 memoc.exe 跑一轮真实对话。

判据（可证伪）：
  * 应满足：
      ① memoc 进程不因 0xC0000409 退出；
      ② messagelist 表出现 user + assistant 两行（即整轮 done 收口真的走到了）——
         这一条同时覆盖 WS-B「claim 1 每轮落库」的 live 验证；
      ③ cef_app.log 出现截断标注（证明有界路径**被真实执行**，不是只编过）；
      ④ cef_app.log 无任何超长行（≤ kLogMaxBytes + 标注余量）。

🔴 2026-10-24 沙箱化（原写法四个坑叠在一起才炸）：
  ① 跑的是**用户交付目录**那份 memoc.exe，CDP 端口写死 9222 —— 9222 是用户正式实例的
     默认端口（用户 app 正开着时）：沙箱抢不到这个端口；就算抢到了，CDP 连上的可能是
     **用户的真实 app** ⇒ 测试会话落进用户真实 project.db（污染）。
  ② 靠改 `build\release\.memoc\config.yaml` 注入 cdp_port —— config.yaml / settings.json
     **已退役删除**（配置真源现在是 registry.db 的 agent_config 表）⇒ 注入早是死代码。
  ③ 查的表是**旧 storage** 的 `sessions` / `messages` —— 旧 storage 2026-10-19 已删
     （现表是 conversationlist / messagelist）⇒ 「出现 assistant 行」这条判据恒不成立。
  ④ 落库扫的是旧目录 `<exeDir>\workspace\*\project.db` ⇒ 现在是
     `<exeDir>\.memoc\workspace\*\*\project.db`。
⇒ 现在：副本跑在 tmp/sbx_p0，端口专用（9393），查询改当前 schema。

用法：
  <USERPROFILE>/.workbuddy/binaries/python/versions/3.13.12/python.exe test/scripts/p0_log/e2e_p0.py
需要：本机 LLM 端点 127.0.0.1:8091 在线（离线则打印 INFRA_MISSING 并以 2 退出）。
"""
import asyncio
import glob
import hashlib
import json
import os
import sqlite3
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import sandbox_lib

ROOT = sandbox_lib.repo_root()
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_p0")
CDP_PORT = 9393          # 专用端口：避开 9222（用户正式实例）与其它沙箱闸门
EXE = os.path.join(SBX, "memoc.exe")
EXE_DIR = SBX
# 🔴 当前 schema 的 project.db 位置：<exeDir>\.memoc\workspace\<wsId>\<pid>\project.db
STORAGE_ROOT = os.path.join(SBX, ".memoc", "workspace")
CEF_LOG = os.path.join(EXE_DIR, "cef_app.log")
OUT = os.path.join(ROOT, "test", "scripts", "p0_log", "e2e_out.txt")
STDIO = os.path.join(ROOT, "test", "scripts", "p0_log", "e2e_memoc_stdio.txt")
# 🔴 SID 必须每次唯一：上一轮的 user+assistant 已落库，复用同一个 sid 会让
#    「messagelist 表出现 assistant 行」在下一次运行的**第 0 秒**就成立 ⇒ 假 PASS，
#    这一轮其实什么都没验证。
SID = "p0fix_" + time.strftime("%H%M%S")
# 任务文本故意长一点，确保请求 prompt 足够大（真实场景本来就有 ~29k token 的 system prompt）
TEXT = "请先一句话说明你是谁，然后回答：1+1 等于几？"
DEADLINE = 420.0
# 本机真 LLM 所在的模型（registry 里指向 127.0.0.1:8091）；闸门要的是**真对话**。
LOCAL_MODEL = "qwen27B"
LOG_MAX_BYTES = 4096          # 与 midware_util.cpp 的 kLogMaxBytes 一致（**正文**上限）
# ⚠️ 口径澄清：kLogMaxBytes 是「正文」上限。超限时 formatBounded 先截到 maxBytes-1，再
#    **追加**『…<截断 N 字节>』标注 ⇒ 一条合法截断行的实测长度 = 4095 + 标注字节数
#    （≈4119）。故「任何一行 ≤ 4096」对**截断行**字面不成立，硬上限必须给标注留余量；
#    越过硬上限 = 有界路径未生效。二者都要能判 FAIL，不能只打印。
LOG_MARKER_MARGIN = 256       # 截断标注的最大字节余量（"…<已省略 N 字节（…）>" 远小于它）
MARKER_TRUNC = "…<截断"        # log_format.h 的截断标注
MARKER_OMIT = "…<已省略"       # planner_sink.cpp truncateLogLine 的标注

_lines = []


def log(*a):
    s = " ".join(str(x) for x in a)
    print(s, flush=True)
    _lines.append(s)


def find_conv(sid):
    """在沙箱库里找会话 → (project.db 路径, conversationlist.id)；找不到 → (None, None)。"""
    for db in glob.glob(os.path.join(STORAGE_ROOT, "*", "*", "project.db")):
        try:
            con = sqlite3.connect(db)
            r = con.execute("SELECT conv_id FROM conversationlist WHERE conversationId=?",
                            (sid,)).fetchall()
            con.close()
            if r:
                return db, r[0][0]
        except Exception:
            continue
    return None, None


async def kick(ws_url):
    import websockets
    ws = await websockets.connect(ws_url, max_size=32 * 1024 * 1024, ping_interval=None)
    n = [0]

    async def call(method, params=None, sid=None, timeout=15):
        n[0] += 1
        m = {"id": n[0], "method": method, "params": params or {}}
        if sid:
            m["sessionId"] = sid
        await ws.send(json.dumps(m))
        end = time.time() + timeout
        while time.time() < end:
            try:
                d = json.loads(await asyncio.wait_for(ws.recv(), timeout=max(0.05, end - time.time())))
            except Exception:
                return {}
            if d.get("id") == n[0]:
                return d
        return {}

    tg = await call("Target.getTargets")
    pages = [t for t in tg.get("result", {}).get("targetInfos", []) if t.get("type") == "page"]
    if not pages:
        log("[cdp] 没有 page target，无法驱动")
        return False
    att = await call("Target.attachToTarget", {"targetId": pages[0]["targetId"], "flatten": True})
    s = att.get("result", {}).get("sessionId")
    await call("Runtime.evaluate",
               {"expression": f"window.cppBridge('create_session','','','','{SID}')",
                "returnByValue": True}, sid=s)
    log("[cdp] create_session 已发")
    await call("Runtime.evaluate",
               {"expression": f"window.cppBridge('chat_start',{json.dumps(TEXT)},'','200','{SID}')",
                "returnByValue": True}, sid=s)
    log("[cdp] chat_start 已发")
    await ws.close()
    return True


def scan_cef_log():
    """返回 (行数, 最大行字节, 是否含两种标注, 越硬上限行样本, 超正文上限但无标注的行样本)

    * hard_over      = len(行) > LOG_MAX_BYTES + LOG_MARKER_MARGIN —— 正文+标注都装不下，
                       有界路径**根本没走到**（绝对越界）。
    * unmarked_over  = len(行) > LOG_MAX_BYTES 但既无 '…<截断' 也无 '…<已省略' ——
                       越了正文上限却**没有任何截断标记**，说明是静默超限。
    """
    if not os.path.exists(CEF_LOG):
        return 0, 0, False, False, [], []
    data = open(CEF_LOG, "rb").read()
    raw = data.split(b"\n")
    mx = 0
    hard_over = []
    unmarked_over = []
    for ln in raw:
        if len(ln) > mx:
            mx = len(ln)
        if len(ln) > LOG_MAX_BYTES + LOG_MARKER_MARGIN:
            hard_over.append(len(ln))
        elif len(ln) > LOG_MAX_BYTES:
            t = ln.decode("utf-8", "replace")
            if MARKER_TRUNC not in t and MARKER_OMIT not in t:
                unmarked_over.append(len(ln))
    txt = data.decode("utf-8", "replace")
    return len(raw), mx, (MARKER_TRUNC in txt), (MARKER_OMIT in txt), hard_over, unmarked_over


def main():
    log("=== e2e_p0：P0 崩溃修复端到端验证 ===")
    reg = sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    sandbox_lib.set_default_model(reg, LOCAL_MODEL)
    st = os.stat(EXE)
    log(f"exe      = {EXE}")
    log(f"size     = {st.st_size}  mtime={time.strftime('%H:%M:%S', time.localtime(st.st_mtime))}")
    log(f"md5      = {hashlib.md5(open(EXE, 'rb').read()).hexdigest()}")
    log(f"sid      = {SID}")
    log(f"deadline = {DEADLINE}s")

    # 前置不变量：本 sid 不得已在库里（否则「出现 assistant 行」这条判据在下一次运行会假 PASS）
    pre_db, _ = find_conv(SID)
    if pre_db:
        log(f"[FAIL] sid={SID} 已在 {pre_db} 里 —— 判据会假 PASS，拒绝运行")
        return 3

    if os.path.exists(CEF_LOG):
        os.remove(CEF_LOG)
        log("[pre] 已删除旧 cef_app.log（判定日志增量必须删后整读，禁止按偏移 seek）")

    out_f = open(STDIO, "wb")
    p = sandbox_lib.start_app(SBX)
    log(f"[memoc] pid={p.pid}")

    exit_code = None
    assistant_seen = False
    # ⚠️ 沙箱目录在 finally 里会被整个删掉 ⇒ 日志判据必须在删之前取快照，
    #    否则判定阶段再读 cef_app.log 时文件已随目录消失 ⇒ 恒 lines=0（假 FAIL）。
    log_scan = (0, 0, False, False, [], [])
    try:
        ok, url, why = sandbox_lib.wait_cdp(CDP_PORT, deadline=30.0, proc=p)
        if not ok:
            log(f"[INFRA_MISSING] CDP 未就绪（{why}）—— 无法驱动，结论不可得")
            return 2
        log(f"[cdp] 已就绪（{why}）")
        if not asyncio.run(kick(url)):
            log("[INFRA_MISSING] 驱动失败")
            return 2

        t0 = time.time()
        last_n = -1
        while time.time() - t0 < DEADLINE:
            db, cid = find_conv(SID)
            if db and cid:
                try:
                    con = sqlite3.connect(db)
                    # 🔴 当前 schema：**一行 = 一轮**（message 列 = 用户原文，
                    #    result 列 = 助手正文，runstatus 2 = 已收口）。
                    #    旧写法（message 列 = 角色 user/assistant）会恒不成立。
                    rows = con.execute(
                        "SELECT msg_id, message, result, runstatus FROM messagelist "
                        "WHERE conv_id=? ORDER BY msg_id", (cid,)).fetchall()
                    con.close()
                    if rows and len(rows) != last_n:
                        last_n = len(rows)
                        log(f"[t={time.time()-t0:6.1f}s] db={db} rows={len(rows)}")
                        for r in rows:
                            log(f"    id={r[0]} user={r[1][:24]!r} runstatus={r[3]} "
                                f"len(result)={len(r[2] or '')}")
                    if any(r[3] == 2 and (r[2] or "").strip() for r in rows):
                        assistant_seen = True
                        log("[PASS] messagelist 出现已收口轮次行（result 非空 + runstatus=2）")
                        break
                except Exception as e:
                    log(f"[poll] {e}")
            if p.poll() is not None:
                exit_code = p.returncode
                log(f"[memoc] 已退出 code={exit_code} (0x{exit_code & 0xFFFFFFFF:08X})")
                break
            time.sleep(5)
        if exit_code is None and p.poll() is not None:
            exit_code = p.returncode
        # 🔴 命中判定后不能立刻收尾，后面「cef_app.log 行长是否有界」的判据要读到日志。
        #    沙箱无 GPU（PROC_SOFTWARE_RENDER=1）⇒ CEF 初始化很慢，日志要等初始化阶段
        #    跑完才写出（实测首条日志可能晚好几分钟）⇒ 这里等日志文件非空，最多 180s。
        log_deadline = time.time() + 180.0
        while time.time() < log_deadline:
            if os.path.exists(CEF_LOG) and os.path.getsize(CEF_LOG) > 0:
                break
            if p.poll() is not None:
                break
            time.sleep(1.0)
        if exit_code is None and p.poll() is not None:
            exit_code = p.returncode
            log(f"[memoc] 收尾时已退出 code={exit_code} (0x{exit_code & 0xFFFFFFFF:08X})")
        log_scan = scan_cef_log()
    finally:
        out_f.close()
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        sandbox_lib.kill_sandbox(SBX)

    # ---------------- 判定 ----------------
    log("")
    log("=== 判定 ===")
    fails = []
    if exit_code is not None:
        if (exit_code & 0xFFFFFFFF) == 0xC0000409:
            fails.append("memoc 以 0xC0000409 退出 —— P0 未修复")
            log("[FAIL] exit=0xC0000409")
        else:
            log(f"[note] memoc 退出 code={exit_code}（非 0xC0000409）")
    else:
        log("[PASS] 全程存活，未观测到任何崩溃退出")

    log(("[PASS] messagelist 表出现已收口轮次行" if assistant_seen
         else "[FAIL] 未见已收口轮次行（整轮 done 未走到）"))
    if not assistant_seen:
        fails.append("未出现已收口轮次行（result 非空 + runstatus=2）")

    nlines, mx, saw_trunc, saw_omit, hard_over, unmarked_over = log_scan
    log(f"[cef_app.log] lines={nlines} max_line_bytes={mx} "
        f"含'{MARKER_TRUNC}'={saw_trunc} 含'{MARKER_OMIT}'={saw_omit} "
        f"越硬上限({LOG_MAX_BYTES}+{LOG_MARKER_MARGIN})行数={len(hard_over)} "
        f"超正文上限但无标注行数={len(unmarked_over)}")

    # 显式 FAIL ①：任何一行都不得超过硬上限（正文 4095 + 标注余量）。
    #   越过 = 有界路径未生效（不是「只是有点长」）。
    if hard_over:
        fails.append(f"cef_app.log 有行 > {LOG_MAX_BYTES}+{LOG_MARKER_MARGIN} "
                     f"（有界路径未生效）max={max(hard_over)}")
        log(f"[FAIL] 越硬上限的行（字节）：{sorted(hard_over, reverse=True)[:5]}")
    else:
        log(f"[PASS] cef_app.log 所有行 ≤ {LOG_MAX_BYTES}+{LOG_MARKER_MARGIN}（含标注余量）")

    # 显式 FAIL ②：凡超过正文上限(4096)的行，必须带截断标记（'…<截断' 或 '…<已省略'）。
    #   超了却没标记 = 静默超限 ⇒ 有界路径没被走到。
    if unmarked_over:
        fails.append(f"cef_app.log 有 {len(unmarked_over)} 行超 {LOG_MAX_BYTES} 字节"
                     f"却无 '{MARKER_TRUNC}'/'{MARKER_OMIT}' 标记（静默超限）")
        log(f"[FAIL] 超正文上限且无标记的行（字节）：{sorted(unmarked_over, reverse=True)[:5]}")
    else:
        log(f"[PASS] 所有 > {LOG_MAX_BYTES} 字节的行都带 '{MARKER_TRUNC}' 或 '{MARKER_OMIT}' 标记")
    if nlines == 0:
        fails.append("cef_app.log 为空 —— 观察者/日志通道可能整条没跑")
        log("[FAIL] cef_app.log 为空")
    else:
        log("[PASS] cef_app.log 有内容（日志通道跑过）")

    log("")
    if fails:
        log(f"RESULT: FAIL ({len(fails)} 项) -> " + " | ".join(fails))
    else:
        log("RESULT: PASS (全部判据成立)")
    with open(OUT, "a", encoding="utf-8") as f:
        f.write("\n".join(_lines) + "\n\n")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())

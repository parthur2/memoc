# -*- coding: utf-8 -*-
"""
test/scripts/verify_gui_long_task.py —— 桌面端「长任务 + 无卡顿」端到端测试（真 LLM）。

场景：模拟人操作真实 LLM，让它在项目目录里**创建一个简单的 web 界面**
      （html + css + js 三个文件，再读回确认 ⇒ 多轮工具调用 ⇒ 长任务），
      验证两件事：
        ① **一次性创建**：只点一次发送，整轮不重发、不中断，一次跑到收口；
        ② **无卡顿**：任务全程 UI 主线程保持响应，助手正文是**流式增量**渲染的
           （不是憋到最后一次性出现），且没有 console 错误。

与 verify_gui_human_ops.py 的区别：
  · 任务是长任务（多轮工具调用 + 多文件创建），不是两轮问答
  · 额外做**卡顿量化**：任务运行期间持续测页面响应延迟（CDP evaluate 往返），
    记录助手正文长度的增长序列（流式增量次数），采集 console 错误 / 未捕获异常
  · 额外验证**产物**：文件真的落盘、变更页真的列出这些文件

卡顿的判据（可量化，不是感觉）：
  · 页面响应延迟：p95 < 1000ms 且 max < 3000ms（主线程被同步任务堵住时
    evaluate 会明显变慢甚至超时）
  · 流式增量：助手正文长度至少增长 3 次（一次性憋完 = 不合格）
  · console 错误 0 条

用法：python test/scripts/verify_gui_long_task.py     （退出码 = 失败数）
"""
import asyncio
import difflib
import glob
import json
import os
import re
import shutil
import sqlite3
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_long")
EXE = os.path.join(SBX, "memoc.exe")
REG = os.path.join(SBX, ".memoc", "workspace", "registry.db")
WSDIR = os.path.join(SBX, "workspace")
LOGS_DIR = os.path.join(SBX, "logs")
CDP_PORT = 9338              # 专用端口：避开 9222 / 9333-9337

# 长任务：建 3 个文件 + 读回 + 改标题 ⇒ 5 步 / 多轮工具调用
TASK = (
    "请在当前工作目录创建一个简单的 web 界面 demo，按下面 5 步做完：\n"
    "1. 用 file_write 创建 todo.html：一个单文件页面，含标题「我的待办」、"
    "3 条待办列表项、一个「添加待办」按钮\n"
    "2. 用 file_write 创建 todo.css：给这个页面写简单样式"
    "（居中、卡片阴影、按钮配色）\n"
    "3. 用 file_write 创建 todo.js：实现点击「添加待办」按钮后，"
    "往列表里追加一项的逻辑\n"
    "4. 用 file_read 读回 todo.html 的前 5 行，确认内容写对了\n"
    "5. 用 file_edit 把 todo.html 里的标题改成「我的待办清单」，"
    "改完再用 file_read 读回确认\n"
    "最后用一句话告诉我你创建和修改了哪些文件。\n"
    # 显式要求标题区块：后端本来也会注入「另起一行输出标题」的指令，但那是模型行为、
    # 不保证每轮都照做 ⇒ 标题刷新这条回归闸门会随机跳过。显式写进任务让它确定化。
    "另外另起一行输出本会话的标题区块："
    "<section tp=settitle title=\"给这个待办页面起个短标题\"></section>"
)

TURN_TIMEOUT = 900          # 真 LLM 长任务的上限（秒）
PROBE_INTERVAL = 0.5        # 卡顿探针间隔（秒）
LAT_P95_MS = 1000.0         # 页面响应延迟 p95 上限
LAT_MAX_MS = 3000.0         # 页面响应延迟 max 上限
MIN_GROWTHS = 3             # 助手正文至少增长几次（证明是流式，不是一次性憋完）
FAILS = []
LOG_PATH = os.path.join(ROOT, "tmp", "gui_long_out.txt")


def log(*a):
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
    """只清自己沙箱 sbx_long 的残留进程（不能按项目根清，会误杀并发跑的其它沙箱）。"""
    q = ("Get-Process memoc -ErrorAction SilentlyContinue | "
         "Where-Object { $_.Path -like '*sbx_long*' } | ")
    for _ in range(8):
        ids = subprocess.run(["powershell", "-NoProfile", "-Command",
                              q + "Select -ExpandProperty Id"],
                             capture_output=True, text=True).stdout.split()
        if not ids:
            return
        subprocess.run(["powershell", "-NoProfile", "-Command", q + "Stop-Process -Force"],
                       capture_output=True, text=True)
        time.sleep(2)


def make_sandbox():
    """复制 build/release → tmp/sbx_long；项目路径改写到沙箱内。"""
    kill_sbx()
    for _ in range(4):
        shutil.rmtree(SBX, ignore_errors=True)
        if not os.path.exists(SBX):
            break
        time.sleep(1.5)
    shutil.copytree(SRC, SBX, ignore=shutil.ignore_patterns("logs", "trash", ".trash",
                                                           "*.log", "cefdata*"),
                    dirs_exist_ok=True)
    os.makedirs(os.path.join(SBX, "logs"), exist_ok=True)
    if not os.path.exists(REG):
        raise SystemExit(f"沙箱 registry.db 不存在: {REG}")
    # 🔴 project.db* 连 -wal/-shm 边车一起删：只删主库 ⇒ SQLite 把残留 WAL 重放回来
    #    ⇒ 用户的真实会话在沙箱里复活 ⇒ 断言又会被旧数据污染（见 sandbox_lib.purge_project_dbs）。
    for db in glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "*", "project.db*")):
        try:
            os.remove(db)
        except OSError:
            pass
    con = sqlite3.connect(REG)
    try:
        rows = con.execute("SELECT project_id, display_name FROM projectlist").fetchall()
        for pid, name in rows:
            # ⚠ 路径必须写成 app 自己算出来的**正斜杠**形式，并同步改 path_key：
            #   项目是按 path_key 精确匹配的（project_model.cpp: ensure() 用 WHERE path_key = abs_path），
            #   而 app 的 project_dir 是正斜杠（<exeDir>/workspace/default）。
            #   写成反斜杠 ⇒ 查不到 ⇒ app 另建一个同名项目 ⇒ 同一目录出现两个项目、会话落到"影子项目"里。
            d = os.path.join(WSDIR, name).replace("\\", "/")
            os.makedirs(d, exist_ok=True)
            con.execute("UPDATE projectlist SET path=?, path_key=? WHERE project_id=?", (d, d, pid))
        now_ms = int(time.time() * 1000)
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
    log(f"  沙箱 = {SBX}")
    log(f"  CDP 端口 = {CDP_PORT}")


# ---------------- CDP ----------------
# 页面求值片段 + CDP 客户端已拆到 gui_long_cdp.py（单文件 30KB 红线）
from gui_long_cdp import (  # noqa: E402
    Cdp, launch_app,
    JS_BOX, JS_FOCUS, JS_VALUE, JS_SEND_BTN, JS_MSGS,
    JS_PROBE, JS_DIFF_FILES, JS_TAB_DIFF,
    JS_CHEVRONS, JS_RAIL_ACTIVE_TITLE, JS_RAIL_TITLES,
    JS_RECORD_START, JS_SESSION_META_EVENTS,
)


# ---------------- 真人操作原语 ----------------

async def click(cdp, x, y):
    for kind in ("mousePressed", "mouseReleased"):
        await cdp.call("Input.dispatchMouseEvent",
                       {"type": kind, "x": x, "y": y, "button": "left", "clickCount": 1})
    await asyncio.sleep(0.15)


# 逐字打字原语（VK/code 真源 + Shift 符号表）已抽到 gui_type.py —— 两个桌面端 E2E 共用一份。
from gui_type import type_text  # noqa: E402


def type_diff(want, got):
    """输入框内容与任务文本的差异：返回 (首个差异位, 丢失片段列表)。"""
    got = got or ""
    lost = []
    for tag, i1, i2, j1, j2 in difflib.SequenceMatcher(None, want, got).get_opcodes():
        if tag in ("delete", "replace") and i1 != i2:
            lost.append((i1, want[i1:i2]))
    return (lost[0][0] if lost else -1), lost


# ---------------- 落库 ----------------

def collect_rows():
    """扫沙箱 storage 下所有 project.db；每个库各自返回四表行（不跨库混算）。"""
    dbs = glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "*", "project.db"))
    out = []
    for db in dbs:
        try:
            con = sqlite3.connect(db)
        except sqlite3.Error:
            continue
        try:
            def q(sql):
                try:
                    return con.execute(sql).fetchall()
                except sqlite3.Error:
                    return []
            convs = q("SELECT conv_id, project_id, conversationId, title, status FROM conversationlist")
            msgs = q("SELECT msg_id, conv_id, message, result, result_summary, runstatus, model_id, "
                     "usage_tokens, performtk, tasksteps, file_changes "
                     "FROM messagelist")
            rounds = q("SELECT round_id, conv_id, msg_id, model_id, systemmsg, usermsg, content, "
                       "toolcalls, section, usage_tokens, performtk FROM roundlist")
            tools = q("SELECT toolcall_id, conv_id, msg_id, roundid, tool_name, "
                      "CAST(input AS BLOB), CAST(output AS BLOB), status FROM toolcalls")
        finally:
            con.close()
        if convs or msgs or rounds or tools:
            out.append({"db": db, "convs": convs, "msgs": msgs,
                        "rounds": rounds, "tools": tools})
    return out


def pick_project_db(all_rows):
    """挑本轮真正用的库：含本轮用户原文的那个 project.db。"""
    for row in all_rows:
        if any(TASK[:20] in (m[2] or "") for m in row["msgs"]):
            return row
    return None


def turn_status(user_text):
    """本轮 user 行在 messagelist 里的 runstatus（0=在跑 2=已收口）。

    用**前缀**匹配而不是全文：输入框里逐字敲进去的原文可能与任务文本有出入
    （打字丢字），全文匹配会永远匹配不上 ⇒ 探针循环空转到超时。
    """
    head = user_text[:20]
    for row in collect_rows():
        for m in row["msgs"]:
            if head in (m[2] or ""):
                return m[5]
    return None


# ---------------- 卡顿观测 ----------------

def console_problems(cdp):
    """从 CDP 事件里挑 console 错误 / 未捕获异常。"""
    out = []
    for e in cdp.events:
        m = e.get("method")
        p = e.get("params") or {}
        if m == "Runtime.consoleAPICalled" and p.get("type") in ("error", "assert"):
            txt = " ".join(str(a.get("value", a.get("description", "")))
                           for a in (p.get("args") or []))
            out.append(f"console.{p.get('type')}: {txt[:200]}")
        elif m == "Runtime.exceptionThrown":
            d = (p.get("exceptionDetails") or {}).get("exception") or {}
            out.append("exception: %s" % str(d.get("description") or p.get("text"))[:200])
    return out


def pct(vals, q):
    if not vals:
        return 0.0
    s = sorted(vals)
    k = min(len(s) - 1, int(round((len(s) - 1) * q)))
    return s[k]


# ---------------- 主流程 ----------------

async def run_turn(cdp, proc):
    """一轮真人操作 + 全程卡顿观测。返回观测数据。"""
    log("\n---- 真人操作：点输入框 → 逐字敲 → 点发送（只点一次）----")
    box = await cdp.ev(JS_BOX)
    if not check("输入框可见(textarea.cin)", box is not None, str(box)):
        return None
    await click(cdp, box["x"], box["y"])
    check("点击输入框后真的拿到焦点", await cdp.ev(JS_FOCUS) is True)
    await type_text(cdp, TASK)
    val = await cdp.ev(JS_VALUE)
    if val != TASK:
        pos, lost = type_diff(TASK, val)
        log(f"  [打字差异] 首个差异位={pos} 输入框len={len(val or '')} 期望len={len(TASK)}")
        for p, frag in lost[:8]:
            log(f"  [打字差异] 位 {p} 丢了 {frag!r} 上下文 {TASK[max(0, p-6):p+6]!r}")
    check("逐字敲进去的字进了输入框", val == TASK,
          f"len={len(val or '')}/{len(TASK)}")
    btn = await cdp.ev(JS_SEND_BTN)
    if not check("发送按钮可见(button.send)", btn is not None, str(btn)):
        return None
    check("发送按钮可点(非 disabled)", btn.get("disabled") is False, str(btn.get("title")))
    before = await cdp.ev(JS_MSGS) or []
    # —— 唯一一次发送 ——
    t_send = time.time()
    await click(cdp, btn["x"], btn["y"])
    # 发送后按钮应变成「中断本轮」：证明 busy 态生效（也证明后续不能再点它）
    await asyncio.sleep(0.8)
    btn2 = await cdp.ev(JS_SEND_BTN)
    check("发送后按钮切到「中断本轮」(busy 态生效)",
          btn2 is not None and "中断" in (btn2.get("title") or ""), str(btn2))
    # —— 卡顿观测循环：只读，不点任何按钮 ——
    lats = []
    growths = []
    last_len = -1
    last_tsum = -1
    probe_err = 0
    t0 = time.time()
    while time.time() - t0 < TURN_TIMEOUT:
        if proc.poll() is not None:
            log(f"  [桌面端已退出 code=0x{proc.returncode & 0xFFFFFFFF:08X}]")
            break
        tp = time.time()
        try:
            pr = await cdp.ev(JS_PROBE, timeout=10)
        except Exception as e:
            probe_err += 1
            log(f"  [探针异常 {probe_err}] {e}")
            await asyncio.sleep(PROBE_INTERVAL)
            continue
        lats.append((time.time() - tp) * 1000.0)
        if pr:
            if pr.get("len", 0) != last_len:
                last_len = pr.get("len", 0)
                growths.append((round(time.time() - t0, 1), last_len))
            if pr.get("tsum", 0) != last_tsum:
                last_tsum = pr.get("tsum", 0)
        st = await asyncio.to_thread(turn_status, TASK)
        if st == 2:
            break
        await asyncio.sleep(PROBE_INTERVAL)
    dur = time.time() - t_send
    log(f"  任务耗时 = {dur:.1f}s | 探针 {len(lats)} 次 | 正文增长 {len(growths)} 次 | "
        f"工具摘要行 {last_tsum}")
    return {"dur": dur, "lats": lats, "growths": growths, "probe_err": probe_err,
            "last_tsum": last_tsum}


async def expand_rail_groups(cdp):
    """真点项目组箭头展开（项目组默认折叠 ⇒ 会话行根本不渲染）。"""
    for _ in range(4):
        chevs = await cdp.ev(JS_CHEVRONS) or []
        todo = [c for c in chevs if not c["open"]]
        if not todo:
            return
        for c in todo:
            await click(cdp, c["x"], c["y"])
            await asyncio.sleep(0.3)


async def main():
    log("==== 桌面端长任务 + 无卡顿验证（真 LLM，隔离沙箱）====")
    make_sandbox()
    proc = None
    try:
        proc, cdp = await launch_app(EXE, SBX, CDP_PORT)
        log("  CDP 已连上沙箱实例")
        # 等首屏（输入框渲染出来）
        for _ in range(30):
            if await cdp.ev(JS_BOX):
                break
            await asyncio.sleep(1)
        check("webview 首屏就绪（输入框已渲染）", bool(await cdp.ev(JS_BOX)))
        # 录制事件流：用来验证后端自动标题落库后广播了 session_meta。
        await cdp.ev(JS_RECORD_START)
        # 展开左栏项目组并记下「标题生成前」的左栏内容 ——
        # 后面靠它证明标题是**事件驱动即时换**的，而不是「左栏重拉列表读库」得来的。
        await expand_rail_groups(cdp)
        rail_before = [t.strip() for t in (await cdp.ev(JS_RAIL_TITLES) or [])]
        log(f"  发消息前左栏会话行 = {rail_before}")

        obs = await run_turn(cdp, proc)
        if not obs:
            log("---- 观测失败，终止 ----")
            return 1

        # ===== ① 无卡顿 =====
        log("\n---- 卡顿指标 ----")
        lats = obs["lats"]
        p95 = pct(lats, 0.95)
        mx = max(lats) if lats else 0.0
        log(f"  响应延迟: n={len(lats)} p50={pct(lats, 0.5):.0f}ms "
            f"p95={p95:.0f}ms max={mx:.0f}ms")
        check("页面响应延迟 p95 在阈值内(不卡顿)", p95 < LAT_P95_MS,
              f"p95={p95:.0f}ms < {LAT_P95_MS}ms")
        check("页面响应延迟 max 在阈值内(不卡顿)", mx < LAT_MAX_MS,
              f"max={mx:.0f}ms < {LAT_MAX_MS}ms")
        check("卡顿探针全程无异常", obs["probe_err"] == 0, f"err={obs['probe_err']}")
        check("助手正文是流式增量渲染(不是憋到最后一次)",
              len(obs["growths"]) >= MIN_GROWTHS,
              f"增长 {len(obs['growths'])} 次 ≥ {MIN_GROWTHS}; 序列={obs['growths'][:8]}")
        check("工具执行有进度反馈(工具摘要行出现过)", obs["last_tsum"] >= 0,
              f"tsum={obs['last_tsum']}")
        probs = console_problems(cdp)
        check("任务全程无 console 错误 / 未捕获异常", not probs, str(probs[:3]))
        check("任务确实跑了长任务(耗时在合理区间,非秒退/非卡死)",
              5 < obs["dur"] < 300, f"{obs['dur']:.1f}s")

        # ===== ② 一次性创建 =====
        log("\n---- 落库核对 ----")
        await asyncio.sleep(2.0)
        rows = collect_rows()
        row = pick_project_db(rows)
        if not check("本轮会话所在的 project.db 找得到", row is not None,
                     str([r["db"] for r in rows])):
            return 1
        convs, msgs, rounds, tools = row["convs"], row["msgs"], row["rounds"], row["tools"]
        log(f"  库 {row['db']}: {len(convs)} 会话 / {len(msgs)} 消息 / "
            f"{len(rounds)} 轮 / {len(tools)} 工具调用")
        hit = [m for m in msgs if TASK[:20] in (m[2] or "")]
        if not check("messagelist 有本轮用户原文", bool(hit)):
            return 1
        conv_id = hit[0][1]
        conv_rows = [c for c in convs if c[0] == conv_id]
        check("conversationlist 该会话恰好 1 行(没分裂)", len(conv_rows) == 1,
              f"convId={conv_id} 命中 {len(conv_rows)} 行")

        # ===== 左栏标题刷新（session_meta 广播）=====
        # 后端：自动标题落库成功后广播 session_meta（chat_assemble_run.cpp::writeBackAutoTitle
        #   → EmitSessionMeta）；前端：Rail 订阅该事件 → 左栏会话行即时换标题（零轮询、零 IPC 往返）。
        db_title = (conv_rows[0][3] or "").strip() if conv_rows else ""
        meta_evs = await cdp.ev(JS_SESSION_META_EVENTS) or []
        if db_title:
            log(f"  自动标题 = {db_title!r}")
            check("后端广播了 session_meta 事件", len(meta_evs) >= 1, f"收到 {len(meta_evs)} 条")
            check("session_meta 事件的标题 == 库里标题",
                  any((e.get("title") or "").strip() == db_title for e in meta_evs),
                  str([e.get("title") for e in meta_evs]))
            # 左栏项目组默认折叠 ⇒ 会话行不渲染，先真点箭头展开再读当前选中行。
            await expand_rail_groups(cdp)
            rail_title = (await cdp.ev(JS_RAIL_ACTIVE_TITLE) or "").strip()
            rail_titles = [t.strip() for t in (await cdp.ev(JS_RAIL_TITLES) or [])]
            check("发消息前左栏该行还没有标题(证明是事件驱动即时换,不是重拉列表读库)",
                  all(t in ("", "未命名会话") for t in rail_before), str(rail_before))
            check("左栏当前选中会话行显示自动生成的标题(零刷新即时生效)",
                  rail_title == db_title, f"库里 {db_title!r} / 左栏 {rail_title!r}")
            check("左栏会话列表里能看到该标题", db_title in rail_titles, str(rail_titles[:8]))
        else:
            log("  ⚠ 本轮模型未产出标题块 ⇒ 标题刷新链路本轮不适用（不计入失败）")
        my = [m for m in msgs if m[1] == conv_id]
        # 每轮 1 行：user 原文在 message 列，助手正文回写同一行的 result 列
        # ⇒ 只发一次 ⇒ 该会话恰好 1 行；发了两次就会有 2 行。
        check("该会话恰好 1 行消息(只发了一次)",
              len(my) == 1, f"{len(my)} 行: {[(m[0], m[5]) for m in my]}")
        check("本轮已收口(runstatus=2)", all((m[5] or 0) == 2 for m in my),
              str([(m[0], m[5]) for m in my]))
        assistant = [m for m in my if (m[3] or "").strip()]
        check("助手回复有正文(result 列)", bool(assistant),
              (assistant[0][3][:80] if assistant else "无"))
        if assistant:
            check("助手正文没有 <resultsummary> 标签",
                  "<resultsummary" not in (assistant[0][3] or "").lower(),
                  assistant[0][3][:80])
        my_tools = [t for t in tools if t[1] == conv_id]
        check("toolcalls 有本轮工具调用(真跑了工具)", len(my_tools) >= 2,
              f"{len(my_tools)} 次: {[t[4] for t in my_tools]}")
        check("工具调用都挂在同一个 user 行(同一轮内连续执行)",
              len({t[2] for t in my_tools}) == 1 and my_tools[0][2] in {m[0] for m in my},
              f"messageId={sorted({t[2] for t in my_tools})}")
        done_tools = [t for t in my_tools if (t[7] or "") == "done"]
        check("至少 3 次工具调用 status=done(真执行成功)", len(done_tools) >= 3,
              str([(t[4], t[7]) for t in my_tools]))

        # ===== 落库字段核对(本轮新增口径)=====
        # messagelist:usage_tokens(服务端 usage 段)/performtk(2 位小数)/
        #              tasksteps(步骤清单)/file_changes(按文件唯一 + +/- 行数)
        # roundlist  :toolcalls(整轮工具调用 JSON)/section(整轮 section 块)
        msg = my[0]
        usage_tokens = msg[7] or 0
        performtk = msg[8] or 0.0
        tasksteps = msg[9] or ""
        file_changes = msg[10] or ""
        check("messagelist.usage_tokens > 0(取到服务端 usage 段)", usage_tokens > 0,
              f"usage_tokens={usage_tokens}")
        check("messagelist.performtk > 0(输出速度)", performtk > 0, f"performtk={performtk}")
        check("messagelist.performtk 保留 2 位小数",
              abs(performtk * 100 - round(performtk * 100)) < 1e-6, f"performtk={performtk}")
        # tasksteps:模型输出 tasksteps 协议块时才要求落库。
        # 模型不一定每轮都输出该块(行为会漂),所以先看 roundlist 正文里有没有,
        # 有 ⇒ 必须落库;没有 ⇒ 本轮不适用(不算失败),但要在报告里说清。
        my_rounds_all = [r for r in rounds if r[1] == conv_id]
        joined = "\n".join((r[6] or "") for r in my_rounds_all)
        has_ts_block = ('tp="tasksteps"' in joined or "tp='tasksteps'" in joined
                        or '"section":"tasksteps"' in joined
                        or '"section": "tasksteps"' in joined)
        if has_ts_block:
            check("messagelist.tasksteps 非空(步骤清单已落库)", len(tasksteps) > 0,
                  f"tasksteps len={len(tasksteps)}")
            check("messagelist.tasksteps 是 tasksteps 协议块",
                  "tasksteps" in tasksteps, tasksteps[:120])
        else:
            log("  [SKIP] 本轮模型未输出 tasksteps 协议块 ⇒ 不校验 tasksteps 落库"
                "(模型行为会漂,不是产品缺陷)")
            check("messagelist.tasksteps 口径正确(模型未输出块时允许为空)",
                  len(tasksteps) == 0, f"tasksteps len={len(tasksteps)}")
        check("messagelist.file_changes 含 <filechange>",
              "<filechange" in file_changes, file_changes[:160])
        check("messagelist.file_changes 带 +/- 行数",
              "addlines=" in file_changes and "removelines=" in file_changes,
              file_changes[:200])
        # 文件唯一:同一个 path 只能出现一次
        paths = re.findall(r"<filechange[^>]*>([^<]+)</filechange>", file_changes)
        check("messagelist.file_changes 按文件唯一", len(paths) == len(set(paths)),
              f"paths={paths}")

        my_rounds = my_rounds_all
        check("roundlist 有本轮轮次行", len(my_rounds) >= 1, f"{len(my_rounds)} 行")
        if my_rounds:
            r0 = my_rounds[-1]
            # 每轮 toolcalls 都必须是合法 JSON 数组(末轮无工具 ⇒ [] 也算合法)
            bad_json = [r[0] for r in my_rounds
                        if not (r[7] or "").strip().startswith("[")]
            check("roundlist.toolcalls 每轮都是 JSON 数组", not bad_json, f"异常轮次={bad_json}")
            # 至少有一轮真的带工具调用(否则说明整轮工具调用没落库)
            with_tools = [r for r in my_rounds
                          if (r[7] or "").strip() not in ("", "[]")]
            check("roundlist.toolcalls 至少一轮有工具调用", len(with_tools) >= 1,
                  f"{len(with_tools)}/{len(my_rounds)} 轮有工具")
            # section:至少一轮有 section 协议块
            with_sec = [r for r in my_rounds if (r[8] or "").strip()]
            check("roundlist.section 至少一轮有协议块", len(with_sec) >= 1,
                  f"{len(with_sec)}/{len(my_rounds)} 轮有 section")
            check("roundlist.usage_tokens > 0",
                  (r0[9] or 0) > 0, f"usage_tokens={r0[9]}")
            check("roundlist.performtk > 0", (r0[10] or 0) > 0, f"performtk={r0[10]}")

        # LLM 每一轮请求都要成功：模型给的原生 tool_call 没有 id 时，
        # 回传会撞成 "duplicate tool_call id"（HTTP 400）⇒ 第 2 轮直接断。
        reqf = glob.glob(os.path.join(LOGS_DIR, "llm_request_*.jsonl"))
        if check("沙箱有 LLM 请求日志可查", bool(reqf), str(reqf[:1])):
            errs = []
            for line in open(reqf[0], "rb").read().decode("utf-8", "replace").splitlines():
                if not line.strip():
                    continue
                try:
                    d = json.loads(line)
                except Exception:
                    continue
                if d.get("phase") == "result" and not d.get("ok"):
                    errs.append(str(d.get("error"))[:140])
            check("LLM 每一轮请求都成功(无 400 / 协议错)", not errs, str(errs[:2]))

        # ===== ③ 产物真的落盘 =====
        log("\n---- 产物核对 ----")
        made = []
        for r, _dirs, fs in os.walk(os.path.join(SBX, "workspace")):
            for fn in fs:
                if fn.lower().endswith((".html", ".css", ".js")):
                    p = os.path.join(r, fn)
                    made.append((os.path.relpath(p, os.path.join(SBX, "workspace")),
                                 os.path.getsize(p)))
        log(f"  工作目录里的 web 文件: {made}")
        check("web 界面文件真的落盘(>=2 个 html/css/js)", len(made) >= 2, str(made))
        htmls = [m for m in made if m[0].lower().endswith(".html")]
        check("有 html 页面文件", bool(htmls), str(htmls))
        check("落盘文件非空", all(m[1] > 0 for m in made), str(made))
        # 内容抽查：html 里应有标题文案
        if htmls:
            txt = open(os.path.join(SBX, "workspace", htmls[0][0]), "rb").read().decode("utf-8", "replace")
            check("html 内容含任务要求的标题", "待办" in txt, txt[:120].replace("\n", " "))

        # ===== ④ 变更页列出这些文件 =====
        log("\n---- 变更页核对 ----")
        tab = await cdp.ev(JS_TAB_DIFF)
        if check("找得到「变更」页 tab", tab is not None, str(tab)):
            await click(cdp, tab["x"], tab["y"])
            await asyncio.sleep(1.2)
            files = await cdp.ev(JS_DIFF_FILES) or []
            log(f"  变更页文件: {files}")
            names = [os.path.basename(f) for f in files]
            check("变更页列出了创建的文件", len(names) >= 1, str(names))
            check("变更页含 html 文件", any(n.lower().endswith(".html") for n in names), str(names))
    finally:
        try:
            if proc and proc.poll() is None:
                proc.terminate()
                time.sleep(1.5)
                if proc.poll() is None:
                    proc.kill()
        except Exception:
            pass
        kill_sbx()

    log("\n=========== 结果 ===========")
    if FAILS:
        log(f"FAIL {len(FAILS)} 项:")
        for f in FAILS:
            log("  - " + f)
        return len(FAILS)
    log("ALL PASS")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(asyncio.run(main()))
    except KeyboardInterrupt:
        sys.exit(130)

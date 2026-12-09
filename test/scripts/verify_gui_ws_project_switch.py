# -*- coding: utf-8 -*-
"""
test/scripts/verify_gui_ws_project_switch.py —— 桌面端「多工作空间 / 多项目 / 未指定项目 互切」端到端测试（真 LLM）。

要验的 6 件事：
  ① 左栏**没有**叫「default」的项目组（default 与「未指定项目」语义重复已消除）
  ② 未指定项目（pid=0）的会话落 <root>/<wsId>/0/project.db，且**不**往 projectlist 注册新行
  ③ 切工作区：未指定项目按工作区分库（A 区的会话不会出现在 B 区，反之亦然）
  ④ 注册项目的会话落 <root>/<wsId>/<pid>/project.db，project_id 正确
  ⑤ 多个 LLM 会话**并发**期间切工作区 / 切项目：两个会话各自落对库，不交叉、不重复建行
  ⑥ 全程无 console 错误 / 未捕获异常

用法：python test/scripts/verify_gui_ws_project_switch.py   （退出码 = 失败数）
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

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_switch")
EXE = os.path.join(SBX, "memoc.exe")
REG = os.path.join(SBX, ".memoc", "workspace", "registry.db")
WSDIR = os.path.join(SBX, "workspace")
CDP_PORT = 9340              # 专用端口：避开 9222 / 9333-9340

WS_MAIN, WS_ALT = 1, 2
WS_NAME_MAIN, WS_NAME_ALT = "默认", "第二区"
P_ALPHA, P_BETA, P_GAMMA = 101, 102, 103
INBOX_NAME = "未指定项目"

TURN_TIMEOUT = 300           # 单轮真 LLM 上限（秒）
FAILS = []
STATE = {}                     # 跨阶段传递的观测值（会话数等）
LOG_PATH = os.path.join(ROOT, "tmp", "gui_switch_out.txt")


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
    """只清自己沙箱 sbx_switch 的残留进程（不能按项目根清，会误杀并发跑的其它沙箱）。"""
    q = ("Get-Process memoc -ErrorAction SilentlyContinue | "
         "Where-Object { $_.Path -like '*sbx_switch*' } | ")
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
    """复制 build/release → tmp/sbx_switch，并把 registry 重建成受控的 2 工作区 / 3 项目。"""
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
    for db in glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "*", "project.db")):
        try:
            os.remove(db)
        except OSError:
            pass
    con = sqlite3.connect(REG)
    try:
        reset_registry(con)
        con.commit()
    finally:
        con.close()
    log(f"  沙箱 = {SBX}")
    log(f"  CDP 端口 = {CDP_PORT}")


def reset_registry(con):
    """清空工作区/项目，重建受控布局（ws1: alpha/beta，ws2: gamma）。"""
    con.execute("DELETE FROM projectlist")
    con.execute("DELETE FROM workspaces")
    now = int(time.time() * 1000)
    for wid, wname in ((WS_MAIN, WS_NAME_MAIN), (WS_ALT, WS_NAME_ALT)):
        con.execute("INSERT INTO workspaces (workspace_id, name, sort_order, created_at, "
                    "last_open_at) VALUES (?,?,?,?,?)", (wid, wname, wid, now, now))
    for pid, wid, pname in ((P_ALPHA, WS_MAIN, "alpha"),
                            (P_BETA, WS_MAIN, "beta"),
                            (P_GAMMA, WS_ALT, "gamma")):
        # ⚠ 路径必须写成 app 自己算出来的**正斜杠**形式：项目按 path_key 精确匹配
        #   （project_model.cpp::ensure 用 WHERE path_key = abs_path），反斜杠 ⇒ 查不到 ⇒ 影子项目。
        d = os.path.join(WSDIR, pname).replace("\\", "/")
        os.makedirs(d, exist_ok=True)
        con.execute("INSERT INTO projectlist (project_id, workspace_id, path, path_key, "
                    "display_name, root_dir, session_count, created_at, last_open_at, missing) "
                    "VALUES (?,?,?,?,?,?,0,?,?,0)",
                    (pid, wid, d, d, pname, str(pid), now, now))
    for keypath, keyname, val in (("webview", "cdp_port", str(CDP_PORT)),
                                  ("webview", "project_scope", "shared")):
        con.execute("INSERT INTO agent_config(keypath, keyname, val, createtime, lastupdate) "
                    "VALUES(?,?,?,?,?) ON CONFLICT(keypath, keyname) DO UPDATE SET val=excluded.val",
                    (keypath, keyname, val, now, now))


# ---------------- CDP 页面片段 ----------------

from gui_long_cdp import Cdp, launch_app, JS_BOX, JS_FOCUS, JS_VALUE, JS_SEND_BTN  # noqa: E402
from gui_type import type_text  # noqa: E402

JS_GROUPS = """(() => {
    return Array.from(document.querySelectorAll('.z-prj-group')).map((g) => {
        const nm = g.querySelector('.z-prj-nm');
        const cnt = g.querySelector('.z-prj-n');
        return { name: nm ? (nm.textContent || '').trim() : '',
                 count: cnt ? (cnt.textContent || '').trim() : '',
                 inbox: g.classList.contains('inbox') };
    });
})()"""

JS_CHEVRONS = """(() => {
    return Array.from(document.querySelectorAll('.z-cx')).map((b) => {
        const r = b.getBoundingClientRect();
        return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
                 open: b.classList.contains('open') };
    });
})()"""

JS_WS_BTN = """(() => {
    const b = document.querySelector('.z-ws');
    if (!b) return null;
    const r = b.getBoundingClientRect();
    return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) };
})()"""


def js_group_row(name):
    """项目行（.z-prj）的坐标 —— hover 控件要先 hover 宿主才出现。"""
    return """(() => {
      const want = %s;
      for (const g of document.querySelectorAll('.z-prj-group')) {
        const nm = g.querySelector('.z-prj-nm');
        if (!nm || (nm.textContent || '').trim() !== want) continue;
        const row = g.querySelector('.z-prj');
        if (!row) continue;
        const r = row.getBoundingClientRect();
        if (r.width <= 0 || r.height <= 0) return null;
        return { x: Math.round(r.left + 40), y: Math.round(r.top + r.height / 2) };
      }
      return null;
    })()""" % json.dumps(name, ensure_ascii=False)


def js_group_plus(name):
    """项目组里「＋ 开新会话」按钮的坐标（hover 后才 display:flex）。"""
    return """(() => {
      const want = %s;
      for (const g of document.querySelectorAll('.z-prj-group')) {
        const nm = g.querySelector('.z-prj-nm');
        if (!nm || (nm.textContent || '').trim() !== want) continue;
        for (const b of g.querySelectorAll('.z-prj-acts button')) {
          const al = b.getAttribute('aria-label') || '';
          if (al.indexOf('开新会话') < 0) continue;
          const r = b.getBoundingClientRect();
          if (r.width <= 0 || r.height <= 0) return { hidden: true };
          return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) };
        }
      }
      return null;
    })()""" % json.dumps(name, ensure_ascii=False)


def js_ws_pick(name):
    """工作区下拉里某个工作区的「选中」按钮坐标。"""
    return """(() => {
      const want = %s;
      for (const b of document.querySelectorAll('.z-ws-pick')) {
        const t = b.querySelector('b');
        if (!t || (t.textContent || '').trim() !== want) continue;
        const r = b.getBoundingClientRect();
        if (r.width <= 0 || r.height <= 0) return null;
        return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) };
      }
      return null;
    })()""" % json.dumps(name, ensure_ascii=False)


def js_session_row(title_prefix):
    """会话行（.z-it）的坐标（标题前缀匹配）。"""
    return """(() => {
      const want = %s;
      for (const e of document.querySelectorAll('.z-it')) {
        const nm = e.querySelector('.z-it-nm');
        if (!nm) continue;
        if ((nm.textContent || '').trim().indexOf(want) !== 0) continue;
        const r = e.getBoundingClientRect();
        if (r.width <= 0 || r.height <= 0) return null;
        return { x: Math.round(r.left + 60), y: Math.round(r.top + r.height / 2) };
      }
      return null;
    })()""" % json.dumps(title_prefix, ensure_ascii=False)


# ---------------- 真人操作原语 ----------------

async def click(cdp, x, y):
    for kind in ("mousePressed", "mouseReleased"):
        await cdp.call("Input.dispatchMouseEvent",
                       {"type": kind, "x": x, "y": y, "button": "left", "clickCount": 1})
    await asyncio.sleep(0.2)


async def hover(cdp, x, y):
    await cdp.call("Input.dispatchMouseEvent", {"type": "mouseMoved", "x": x, "y": y})
    await asyncio.sleep(0.2)


def turn_prompt(marker):
    """本轮的用户消息文本。

    🔴 必须以 marker 开头（落库按 user 消息**前缀**定位本轮）。
       正文写明确约束，否则模型会自作主张展开任务 ——
       实测 "SW-B1 reply OK only" 让模型以为在做评测，自顾自跑了 19 轮、
       页面一直流式输出 ⇒ 后续 CDP evaluate 直接超时崩掉整条闸门。
    """
    return (marker + "：这是一句占位标记，请只回复「收到」两个字，"
                   "不要调用任何工具、不要读写文件、不要展开任何任务。")


async def ev_retry(cdp, expr, tries=3, timeout=60):
    """CDP evaluate：页面忙（长流式输出）时会超时 —— 重试几次，别直接崩。"""
    last = None
    for i in range(tries):
        try:
            return await cdp.ev(expr, timeout=timeout)
        except Exception as e:      # noqa: BLE001
            last = e
            log("  [ev_retry] 第 %d 次超时（页面忙？），重试" % (i + 1))
            await asyncio.sleep(1.5)
    raise last


async def hover_click(cdp, js_host, js_btn, label):
    """hover 宿主让按钮显形 → 真点按钮。返回是否点到了。"""
    host = await ev_retry(cdp, js_host)
    if not host:
        log(f"  [hover_click] 找不到宿主 {label}")
        return False
    await hover(cdp, host["x"], host["y"])
    btn = await ev_retry(cdp, js_btn)
    if not btn or btn.get("hidden"):
        log(f"  [hover_click] 按钮没显形 {label}")
        return False
    await click(cdp, btn["x"], btn["y"])
    return True


async def expand_groups(cdp):
    """真点所有项目组箭头展开（默认折叠 ⇒ 会话行不渲染）。"""
    for _ in range(5):
        chevs = await cdp.ev(JS_CHEVRONS) or []
        todo = [c for c in chevs if not c["open"]]
        if not todo:
            return
        for c in todo:
            await click(cdp, c["x"], c["y"])


async def switch_workspace(cdp, name):
    """点 .z-ws 开下拉 → 点对应工作区。"""
    btn = await cdp.ev(JS_WS_BTN)
    if not btn:
        return False
    await click(cdp, btn["x"], btn["y"])
    await asyncio.sleep(0.4)
    pick = await cdp.ev(js_ws_pick(name))
    if not pick:
        log(f"  [切工作区] 下拉里没有 {name}")
        return False
    await click(cdp, pick["x"], pick["y"])
    await asyncio.sleep(1.0)
    return True


# ---------------- 落库 ----------------

def project_dbs():
    """沙箱里所有项目库（含 <ws>/0/project.db 的未指定项目库）。"""
    return sorted(glob.glob(os.path.join(SBX, ".memoc", "workspace", "*", "*", "project.db")))


def db_rel(db):
    return os.path.relpath(db, os.path.join(SBX, ".memoc", "workspace")).replace("\\", "/")


def find_msg(marker):
    """按用户消息前缀找一条消息：返回 {db, msg_id, conv, runstatus} 或 None。"""
    for db in project_dbs():
        try:
            con = sqlite3.connect(db)
        except sqlite3.Error:
            continue
        try:
            rows = con.execute("SELECT msg_id, conv_id, runstatus FROM messagelist "
                               "WHERE message LIKE ?", (marker + "%",)).fetchall()
        except sqlite3.Error:
            rows = []
        finally:
            con.close()
        for r in rows:
            return {"db": db, "msg_id": r[0], "conv": r[1], "runstatus": r[2]}
    return None


def default_session_db():
    """首屏默认会话（空标题 + status=0）所在库；找不到返回空串。"""
    for db in project_dbs():
        try:
            con = sqlite3.connect(db)
        except sqlite3.Error:
            continue
        try:
            r = con.execute("SELECT conv_id FROM conversationlist WHERE title='' AND status=0 "
                            "ORDER BY conv_id LIMIT 1").fetchone()
        except sqlite3.Error:
            r = None
        finally:
            con.close()
        if r:
            return db_rel(db)
    return ""


def db_of(marker):
    """某条消息所在的库（找不到返回空串）。"""
    hit = find_msg(marker)
    return hit["db"] if hit else ""


def conv_row(db, conv):
    """conversationlist 里某会话（按 conversationlist.id）的 project_id / cid / 标题。"""
    try:
        con = sqlite3.connect(db)
    except sqlite3.Error:
        return None
    try:
        r = con.execute("SELECT conv_id, project_id, conversationId, title FROM conversationlist "
                        "WHERE conv_id=?", (conv,)).fetchone()
    except sqlite3.Error:
        r = None
    finally:
        con.close()
    return r


def msg_count(db, conv):
    """该会话的消息行数（>1 说明同一会话被建了两行）。"""
    try:
        con = sqlite3.connect(db)
    except sqlite3.Error:
        return -1
    try:
        return con.execute("SELECT COUNT(*) FROM messagelist WHERE conv_id=?", (conv,)).fetchone()[0]
    except sqlite3.Error:
        return -1
    finally:
        con.close()


def projectlist_rows():
    """registry 里的注册项目（pid / 显示名 / 工作区）。"""
    try:
        con = sqlite3.connect(REG)
    except sqlite3.Error:
        return []
    try:
        return con.execute("SELECT project_id, workspace_id, display_name FROM projectlist "
                           "ORDER BY project_id").fetchall()
    except sqlite3.Error:
        return []
    finally:
        con.close()


def wait_turn(marker, timeout=TURN_TIMEOUT):
    """等某条消息收口（runstatus==2）。返回那条消息的落库信息。"""
    t0 = time.time()
    seen = None
    while time.time() - t0 < timeout:
        hit = find_msg(marker)
        if hit:
            seen = hit
            if hit["runstatus"] == 2:
                return hit
        time.sleep(1.0)
    return seen


# ---------------- 主流程 ----------------

async def send_text(cdp, text):
    """点输入框 → 逐字敲 → 点发送（返回是否真的发出去了）。"""
    box = await cdp.ev(JS_BOX)
    if not box:
        return False
    await click(cdp, box["x"], box["y"])
    if not await cdp.ev(JS_FOCUS):
        log("  [发送] 输入框没拿到焦点")
        return False
    await type_text(cdp, text)
    val = await cdp.ev(JS_VALUE)
    if val != text:
        log(f"  [发送] 打字不全：len={len(val or '')}/{len(text)}")
        return False
    btn = await cdp.ev(JS_SEND_BTN)
    if not btn or btn.get("disabled"):
        log(f"  [发送] 发送按钮不可点 {btn}")
        return False
    await click(cdp, btn["x"], btn["y"])
    await asyncio.sleep(0.8)
    return True


async def new_session_in(cdp, group_name):
    """在某个项目组（含「未指定项目」）里点 ＋ 建新会话。"""
    ok = await hover_click(cdp, js_group_row(group_name), js_group_plus(group_name),
                           group_name)
    await asyncio.sleep(1.2)
    return ok


async def phase0_groups(cdp):
    log("\n---- 阶段 0：左栏结构（不该再有 default 项目组）----")
    groups = await cdp.ev(JS_GROUPS) or []
    names = [g["name"] for g in groups]
    log(f"  左栏项目组 = {names}")
    check("左栏项目组 = alpha / beta / 未指定项目",
          sorted(names) == sorted(["alpha", "beta", INBOX_NAME]), str(names))
    check("左栏没有叫 default 的项目组", "default" not in [n.lower() for n in names], str(names))
    rows = projectlist_rows()
    log(f"  registry.projectlist = {rows}")
    check("registry 里没有 display_name='default' 的注册项目",
          not any(r[2] == "default" for r in rows), str(rows))
    check("registry 里只有 3 个注册项目（未指定项目不注册）", len(rows) == 3, str(rows))


async def inbox_count(cdp):
    """「未指定项目」组的会话数（读 DOM 上的「N 会话」）。"""
    groups = await cdp.ev(JS_GROUPS) or []
    box = next((g for g in groups if g.get("inbox")), None)
    if not box:
        return None
    head = (box.get("count") or "").strip()
    return int(head.split()[0]) if head and head.split()[0].isdigit() else None


async def phase1_inbox_main(cdp):
    log("\n---- 阶段 1：未指定项目（主工作区）落 pid=0 ----")
    ok = await new_session_in(cdp, INBOX_NAME)
    check("能在「未指定项目」组里建新会话", ok)
    marker = "SW-A1"
    check("消息真的发出去了", await send_text(cdp, turn_prompt(marker)))
    hit = wait_turn(marker)
    if not check("未指定项目会话有落库", hit is not None):
        return
    log(f"  落库 = {db_rel(hit['db'])} conv={hit['conv']} runstatus={hit['runstatus']}")
    check("未指定项目会话落 <ws1>/0/project.db",
          db_rel(hit["db"]) == f"{WS_MAIN}/0/project.db", db_rel(hit["db"]))
    row = conv_row(hit["db"], hit["conv"])
    check("该会话 project_id == 0（未指定项目）", row and row[1] == 0, str(row))
    check("该会话只有 1 行消息（没分裂）", msg_count(hit["db"], hit["conv"]) == 1,
          str(msg_count(hit["db"], hit["conv"])))
    check("未指定项目没往 projectlist 注册新行", len(projectlist_rows()) == 3,
          str(projectlist_rows()))
    check("没有生成 <ws>/default/ 旧目录",
          not os.path.exists(os.path.join(SBX, ".memoc", "workspace", str(WS_MAIN), "default")))
    # 首屏默认会话（空标题、status=0）也必须落在未指定项目里 —— 旧实现正是它
    # ensureProject() 插出一行 display_name="default" 的注册项目。
    check("首屏默认会话落 <ws1>/0/project.db（不再自成 default 项目）",
          default_session_db() == f"{WS_MAIN}/0/project.db", default_session_db())
    STATE["ws1_inbox"] = await inbox_count(cdp)
    log(f"  主工作区未指定项目会话数 = {STATE['ws1_inbox']}")


async def phase2_switch_ws(cdp):
    log("\n---- 阶段 2：切到第二个工作区（未指定项目按工作区分库）----")
    check("能切到第二个工作区", await switch_workspace(cdp, WS_NAME_ALT))
    await expand_groups(cdp)
    groups = await cdp.ev(JS_GROUPS) or []
    names = [g["name"] for g in groups]
    log(f"  第二工作区左栏 = {names}")
    check("第二工作区左栏 = gamma / 未指定项目",
          sorted(names) == sorted(["gamma", INBOX_NAME]), str(names))
    check("主工作区的 alpha/beta 不再出现",
          "alpha" not in names and "beta" not in names, str(names))
    ok = await new_session_in(cdp, INBOX_NAME)
    check("能在第二工作区的「未指定项目」里建新会话", ok)
    marker = "SW-A2"
    check("消息真的发出去了", await send_text(cdp, turn_prompt(marker)))
    hit = wait_turn(marker)
    if not check("第二工作区的未指定项目会话有落库", hit is not None):
        return
    log(f"  落库 = {db_rel(hit['db'])} conv={hit['conv']}")
    check("第二工作区的会话落 <ws2>/0/project.db",
          db_rel(hit["db"]) == f"{WS_ALT}/0/project.db", db_rel(hit["db"]))
    row = conv_row(hit["db"], hit["conv"])
    check("第二工作区的会话 project_id == 0", row and row[1] == 0, str(row))
    check("两个工作区的未指定项目库是分开的两个文件",
          os.path.exists(os.path.join(SBX, ".memoc", "workspace", str(WS_MAIN), "0", "project.db"))
          and os.path.exists(os.path.join(SBX, ".memoc", "workspace", str(WS_ALT), "0", "project.db")))
    # 第二工作区的注册项目 gamma：库必须落 <ws2>/<pid>/（不是 ws1）
    ok = await new_session_in(cdp, "gamma")
    check("能在 gamma 项目里建新会话", ok)
    gdb = os.path.join(SBX, ".memoc", "workspace", str(WS_ALT), str(P_GAMMA), "project.db")
    check("第二工作区项目的会话落 <ws2>/<pid>/project.db", os.path.exists(gdb),
          " 期望 " + db_rel(gdb))


async def phase3_back_to_main(cdp):
    log("\n---- 阶段 3：切回主工作区（会话不串）----")
    check("能切回主工作区", await switch_workspace(cdp, WS_NAME_MAIN))
    await expand_groups(cdp)
    groups = await cdp.ev(JS_GROUPS) or []
    names = [g["name"] for g in groups]
    log(f"  切回后左栏 = {names}")
    check("左栏回到 alpha / beta / 未指定项目",
          sorted(names) == sorted(["alpha", "beta", INBOX_NAME]), str(names))
    inbox = next((g for g in groups if g["inbox"]), None)
    now = await inbox_count(cdp)
    log(f"  切回后未指定项目会话数 = {now}（切走前 {STATE.get('ws1_inbox')}）")
    check("切回主工作区后未指定项目会话数没变（第二工作区的没串过来）",
          now is not None and now == STATE.get("ws1_inbox"),
          f"{now} vs {STATE.get('ws1_inbox')}")
    check("切回主工作区后左栏未指定项目组有会话", bool(now), str(inbox))
    main_db = os.path.join(SBX, ".memoc", "workspace", str(WS_MAIN), "0", "project.db")
    alt_db = os.path.join(SBX, ".memoc", "workspace", str(WS_ALT), "0", "project.db")
    check("第二工作区的会话没写进主工作区的库", db_of("SW-A2") == alt_db, db_rel(db_of("SW-A2")))
    check("主工作区的会话还在自己的库里", db_of("SW-A1") == main_db, db_rel(db_of("SW-A1")))


async def phase4_projects(cdp):
    log("\n---- 阶段 4：注册项目（alpha / beta）的会话落各自的库 ----")
    for name, pid, marker in (("alpha", P_ALPHA, "SW-B1"), ("beta", P_BETA, "SW-B2")):
        ok = await new_session_in(cdp, name)
        check(f"能在 {name} 项目里建新会话", ok)
        check(f"{name} 的消息真的发出去了", await send_text(cdp, turn_prompt(marker)))
        hit = wait_turn(marker)
        if not check(f"{name} 的会话有落库", hit is not None):
            continue
        log(f"  {name} 落库 = {db_rel(hit['db'])} conv={hit['conv']}")
        check(f"{name} 的会话落 <ws1>/<pid>/project.db",
              db_rel(hit["db"]) == f"{WS_MAIN}/{pid}/project.db", db_rel(hit["db"]))
        row = conv_row(hit["db"], hit["conv"])
        check(f"{name} 的会话 project_id == {pid}", row and row[1] == pid, str(row))


async def phase5_concurrent(cdp):
    log("\n---- 阶段 5：多会话并发期间切工作区 / 切项目 ----")
    # ① 主工作区「未指定项目」里起一个会话（长一点，让它跑着）
    ok = await new_session_in(cdp, INBOX_NAME)
    check("能建未指定项目的新会话（并发用）", ok)
    m1 = "SW-C1"
    check("并发会话 1 发出去了",
          await send_text(cdp, m1 + "：请用 shell 执行一条命令把 1 到 100 写入 count.txt，"
                                   "只做这一件事，不要展开其它任务。"))
    await asyncio.sleep(1.5)
    # ② 立刻切到 beta 项目，起第二个会话 —— 两个同时在跑
    ok = await new_session_in(cdp, "beta")
    check("能建 beta 的新会话（并发用）", ok)
    m2 = "SW-C2"
    check("并发会话 2 发出去了",
          await send_text(cdp, m2 + "：请用 shell 执行一条命令把 1 到 100 写入 count2.txt，"
                                   "只做这一件事，不要展开其它任务。"))
    await asyncio.sleep(1.5)
    # ③ 两个都在跑的时候：切工作区 → 切回来 → 点 alpha → 点回 beta
    log("  [并发中] 切到第二工作区")
    await switch_workspace(cdp, WS_NAME_ALT)
    await expand_groups(cdp)
    log("  [并发中] 切回主工作区")
    await switch_workspace(cdp, WS_NAME_MAIN)
    await expand_groups(cdp)
    log("  [并发中] 点 alpha 项目的会话行")
    row = await cdp.ev(js_session_row("SW-B1"))
    if row:
        await click(cdp, row["x"], row["y"])
    await asyncio.sleep(1.0)
    log("  [并发中] 点回 beta 项目的会话行")
    await expand_groups(cdp)
    row = await cdp.ev(js_session_row("SW-C2"))
    if row:
        await click(cdp, row["x"], row["y"])
    await asyncio.sleep(1.0)
    # ④ 等两个都收口
    hit1 = wait_turn(m1)
    hit2 = wait_turn(m2)
    check("并发会话 1 收口", hit1 is not None and hit1["runstatus"] == 2, str(hit1))
    check("并发会话 2 收口", hit2 is not None and hit2["runstatus"] == 2, str(hit2))
    if hit1:
        check("并发会话 1 仍落 <ws1>/0/project.db",
              db_rel(hit1["db"]) == f"{WS_MAIN}/0/project.db", db_rel(hit1["db"]))
        row = conv_row(hit1["db"], hit1["conv"])
        check("并发会话 1 project_id == 0", row and row[1] == 0, str(row))
    if hit2:
        check("并发会话 2 仍落 <ws1>/<beta_pid>/project.db",
              db_rel(hit2["db"]) == f"{WS_MAIN}/{P_BETA}/project.db", db_rel(hit2["db"]))
        row = conv_row(hit2["db"], hit2["conv"])
        check("并发会话 2 project_id == beta", row and row[1] == P_BETA, str(row))
    # ⑤ 没有交叉：两个会话的消息没跑到同一个库里
    if hit1 and hit2:
        check("两个并发会话落在不同的库（没交叉）", hit1["db"] != hit2["db"],
              f"{db_rel(hit1['db'])} vs {db_rel(hit2['db'])}")
        check("并发会话 1 只有 1 行消息（没重复建行）",
              msg_count(hit1["db"], hit1["conv"]) == 1, str(msg_count(hit1["db"], hit1["conv"])))
        check("并发会话 2 只有 1 行消息（没重复建行）",
              msg_count(hit2["db"], hit2["conv"]) == 1, str(msg_count(hit2["db"], hit2["conv"])))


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


async def main():
    log("==== 多工作空间 / 多项目 / 未指定项目 互切验证（真 LLM，隔离沙箱）====")
    make_sandbox()
    proc = None
    try:
        proc, cdp = await launch_app(EXE, SBX, CDP_PORT)
        log("  CDP 已连上沙箱实例")
        for _ in range(30):
            if await cdp.ev(JS_BOX):
                break
            await asyncio.sleep(1)
        check("webview 首屏就绪（输入框已渲染）", bool(await cdp.ev(JS_BOX)))
        await expand_groups(cdp)
        await phase0_groups(cdp)
        await phase1_inbox_main(cdp)
        await phase2_switch_ws(cdp)
        await phase3_back_to_main(cdp)
        await phase4_projects(cdp)
        await phase5_concurrent(cdp)
        probs = console_problems(cdp)
        check("全程无 console 错误 / 未捕获异常", not probs, str(probs[:3]))
        log(f"\n  沙箱里最终的项目库：{[db_rel(d) for d in project_dbs()]}")
    finally:
        if proc is not None:
            try:
                proc.terminate()
                proc.wait(timeout=10)
            except Exception:
                pass
    log(f"\n==== 失败 {len(FAILS)} 项 ====")
    for f in FAILS:
        log("  FAIL " + f)
    return len(FAILS)


if __name__ == "__main__":
    try:
        sys.exit(asyncio.run(main()))
    except KeyboardInterrupt:
        sys.exit(130)

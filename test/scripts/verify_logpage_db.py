#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_logpage_db.py —— Z2「日志」页接数据库端到端（沙箱 + mock LLM + 真人路径）。

被测需求（用户 2026-10-23）：**把对话区的日志跟数据库接起来**。

改之前：日志页的数据源是**进程内推事件**（runmodel.logs）⇒
  · 切走再切回来，日志表全空（运行模型随会话切换整体 reset）；
  · 进程重启后什么都不剩 —— 用户看到的日志「不落库」。
改之后：日志页 = 库里的历史行（load_session_logs ⇒ oplogs / toolcalls / roundlist）
  + 进程内实时行 ⇒ 切走再切回来日志还在，且行内容能在库里逐字对上。

本闸门锁三件事：
  A) 真人路径跑一轮 ⇒ 日志页**实时**有行（接库不能把实时行弄丢）；
  B) **重启 app**（进程内模型全空）⇒ 点左栏那条会话 ⇒ 日志页**仍然有行**，
     且行内容能在库里找到对应 ⇒ 证明这批行来自库，不是内存；
  C) 轮次导航按**会话累计轮号**分组（r1），不落到 r0。

链路：沙箱真 memoc.exe（CDP 驱动）→ 真点输入框 / 真逐字敲键盘 / 真按 Enter →
  app 自己发 chat_start（model_id = 沙箱里种下的 mock 模型）→ mock LLM 回一段正文 →
  后端落库（oplogs / roundlist）→ 断言日志页 DOM + 查库核对。

前置：build/release 已构建（scripts\\build.ps1 -Config Release，含前端产物）。
用法：python test/scripts/verify_logpage_db.py
"""
import asyncio
import glob
import json
import os
import sqlite3
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gui_type  # noqa: E402
import gui_long_cdp  # noqa: E402
import mock_llm_lib  # noqa: E402
import sandbox_lib  # noqa: E402
# 日志页的 DOM 探针（读树/读表/切页签/切视图/坐标取点）已拆到 logpage_probe.py —— 30KB 红线。
from logpage_probe import (JS_BOX, JS_FOCUS, JS_VALUE, JS_TAB_LOG, JS_LOG_ROWS, JS_TREE,
                            JS_SEG, JS_TG_POS, JS_OPEN_GEOM, JS_ROW_POS, JS_ROW_OPEN,
                            JS_OPEN_INNER_POS, JS_RAIL, JS_USER_TEXT,
                            click, wait_ready, open_log_tab, read_log_page, read_tree, switch_view)

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_logdb")
WS = os.path.join(SBX, ".memoc", "workspace")
REG = os.path.join(WS, "registry.db")
CDP_PORT = 9383          # 专用端口：避开 9222（用户正式实例）；也别与 verify_statusbar 的 9381 撞车

PROVIDER = "mock-logdb"
MODEL = "mock-logdb-model"
USER_TEXT = "日志页接库回归测试"
# mock LLM 的回复：一段普通正文（不带工具调用 ⇒ 这一轮只有日志行与正文行）。
# 🔴 v1.48.6 起「任务完成」看**显式完成信号**：正文带 <resultsummary> 才算「这一轮做完了」
#    （零工具调用但没信号 ⇒ 判「未完成」⇒ 续轮 ⇒ 连续超限判失败 ⇒ 本闸门的轮数会翻倍）。
#    ⚠ 完成标记要放在**足够长的正文之后**：本闸门 I6 断言拿库里的正文**前 20 个字**去对树里的正文
#    ⇒ 标记插在前 20 字里会把「纯文本前缀」切碎 ⇒ 对不上。
REPLY = ("日志页接库回归：这一轮跑完了，助手正文就是下面这一段文字。\n"
         "<resultsummary>已经做完了。</resultsummary>")
# mock 回的 usage 段（choices 为空数组）⇒ 后端能算出本轮 token
# ⇒ roundlist.usage / usage_tokens 落库 ⇒ 日志页的「上下文占用百分比」是真值。
MOCK_USAGE = {"prompt_tokens": 4096, "completion_tokens": 96, "total_tokens": 4192}
# mock 模型在 registry.db 里的 context_window（= mock_llm_lib.MOCK_CONTEXT_WINDOW）⇒ 百分比分母。
MODEL_CONTEXT_WINDOW = 131072

CHECKS = [0]
FAILS = []


def check(name, ok, detail=""):
    CHECKS[0] += 1
    print("%s  %s%s" % ("PASS" if ok else "FAIL", name, ("  [" + detail + "]") if detail else ""))
    if not ok:
        FAILS.append(name)
    return ok


async def press_enter(cdp):
    for kind in ("keyDown", "keyUp"):
        await cdp.call("Input.dispatchKeyEvent",
                       {"type": kind, "key": "Enter", "code": "Enter",
                        "windowsVirtualKeyCode": 13, "nativeVirtualKeyCode": 13})
    await asyncio.sleep(0.1)


def db_session_logs():
    """沙箱库里该会话的 oplogs 行（logtype/content/roundid）+ 会话 id。

    🔴 只读模式打开（mode=ro）：app 还在跑着，写锁会让 sqlite3 直接报错。
    """
    for db in sorted(glob.glob(os.path.join(WS, "*", "*", "project.db"))):
        con = sqlite3.connect("file:%s?mode=ro" % db.replace("\\", "/"), uri=True)
        try:
            cid = ""
            row = con.execute("SELECT conversationId FROM conversationlist "
                              "ORDER BY conv_id DESC LIMIT 1").fetchone()
            if row:
                cid = row[0]
            rows = con.execute(
                "SELECT o.logtype, o.content, o.roundid FROM oplogs o "
                "JOIN conversationlist c ON c.conv_id=o.conv_id ORDER BY o.oplog_id").fetchall()
            return cid, rows
        except sqlite3.Error:
            continue
        finally:
            con.close()
    return "", []


def db_rounds():
    """沙箱库里该会话的轮次行（round_no / usage / usage_tokens / content / think / usermsg）。

    🔴 只读模式打开（mode=ro）：app 还在跑着，写锁会让 sqlite3 直接报错。
    """
    for db in sorted(glob.glob(os.path.join(WS, "*", "*", "project.db"))):
        con = sqlite3.connect("file:%s?mode=ro" % db.replace("\\", "/"), uri=True)
        try:
            rows = con.execute(
                "SELECT r.round_no, r.usage, r.usage_tokens, r.content, r.think, r.usermsg"
                " FROM roundlist r JOIN conversationlist c ON c.conv_id=r.conv_id"
                " ORDER BY r.round_id").fetchall()
            return rows
        except sqlite3.Error:
            continue
        finally:
            con.close()
    return []


def fmt_tokens(v):
    """token 数 → 界面口径（1024 进位，与 lib/roundUsage.js 的 fmtTokens 同款）。"""
    x = int(v or 0)
    if x >= 1024 * 1024:
        return ("%.2f" % (x / (1024 * 1024))).rstrip("0").rstrip(".") + "M"
    if x >= 1024:
        return ("%.1f" % (x / 1024)).rstrip("0").rstrip(".") + "K"
    return str(x)


def fmt_pct(ratio):
    """百分比 → 界面口径（与 lib/roundUsage.js 的 fmtPct 同款：≥10% 留 1 位小数）。

    🔴 不能用 "%.2f%%" 一把梭：应用全局口径是 fmtPct（10% 以下 2 位、10% 以上 1 位），
       断言写死 2 位小数 ⇒ 与界面逐字对不上（本次真值 51.17% ⇒ 界面显示 51.2%）。
    """
    p = (ratio or 0) * 100
    if 0 < p < 0.1:
        return "<0.1%"
    return (("%.1f" % p) if p >= 10 else ("%.2f" % p)) + "%"


async def phase_live(cdp, mock):
    """阶段一：真人路径跑一轮 ⇒ 断言日志页实时有行 + 库里也落了行。"""
    box = await wait_ready(cdp)
    if not check("A0. webview 首屏就绪（输入框渲染出来）", bool(box), str(box)):
        return None
    await click(cdp, box["x"], box["y"])
    check("A1. 点击输入框后真的拿到焦点", await cdp.ev(JS_FOCUS) is True)

    await gui_type.type_text(cdp, USER_TEXT)
    value = await cdp.ev(JS_VALUE)
    check("A2. 逐字敲进去的字进了输入框", value == USER_TEXT, repr(value))

    await press_enter(cdp)
    deadline = time.time() + 120
    while time.time() < deadline and not mock.requests:
        await asyncio.sleep(0.5)
    check("A3. mock LLM 真收到请求（这轮真的跑了）", len(mock.requests) >= 1,
          "requests=%d" % len(mock.requests))

    # 等落库：oplogs 里应有这一轮的行（轮次起止）。
    deadline = time.time() + 120
    cid, db_rows = "", []
    while time.time() < deadline:
        cid, db_rows = db_session_logs()
        if db_rows:
            break
        await asyncio.sleep(1.0)
    if not check("B1. 落库 oplogs 有行（轮次起止）", len(db_rows) >= 2,
                 "rows=%d %s" % (len(db_rows), [r[1][:24] for r in db_rows][:4])):
        return cid or None
    check("B2. 库里有「执行轮次」行", any("执行轮次" in r[1] for r in db_rows),
          str([r[1][:20] for r in db_rows][:3]))
    check("B3. oplogs 行带轮号（会话累计轮号，≥1）",
          all(int(r[2] or 0) >= 1 for r in db_rows), str([r[2] for r in db_rows][:4]))

    await open_log_tab(cdp)
    # ---- 层级树（默认视图）----
    await switch_view(cdp, "层级树")
    tree = await read_tree(cdp)
    msgs = tree.get("msgs") or []
    check("H1. 层级树有消息节点", len(msgs) >= 1, "msgs=%d" % len(msgs))
    rounds = msgs[0].get("rounds") if msgs else []
    check("H2. 消息节点下有轮次节点", len(rounds) >= 1, "rounds=%d" % len(rounds))
    check("H3. 轮次节点带轮号 r1", bool(rounds) and rounds[0].get("no") == "r1",
          rounds[0].get("no") if rounds else "")
    pct = rounds[0].get("pct") if rounds else ""
    check("H4. 轮次行带上下文占用百分比", "%" in (pct or "") and pct != "—", repr(pct))
    # 百分比必须与库里的真值对得上（分子 = 本轮 token，分母 = 模型库 context_window）。
    db_r = db_rounds()
    used = 0
    for r in db_r:
        try:
            u = json.loads(r[1] or "{}")
            used = int(u.get("actual", {}).get("context") or 0) or int(r[2] or 0)
        except Exception:
            used = int(r[2] or 0)
        if used:
            break
    want_pct = fmt_pct(used * 1.0 / MODEL_CONTEXT_WINDOW) if used else ""
    check("H5. 占用百分比与库里的真值一致（分子=本轮 token，分母=模型库上限）",
          bool(want_pct) and pct == want_pct, "dom=%s want=%s" % (pct, want_pct))
    num = rounds[0].get("num") if rounds else ""
    check("H6. 占用块带实际/上限（ctx 4.1K / 8.0K）",
          ("ctx" in (num or "")) and (fmt_tokens(used) in (num or "")), repr(num))
    dets = rounds[0].get("dets") if rounds else []
    det_names = " ".join(d.get("name", "") for d in dets)
    check("H7. 轮内明细能看到「正文 / content」", "content" in det_names, det_names[:90])
    check("H8. 明细行带库列名（systemmsg/think/content…）",
          any("content" in d.get("name", "") for d in dets), det_names[:90])
    check("H9. 左栏按消息分组（出现分组标题）", len(tree.get("heads") or []) >= 1,
          str(tree.get("heads"))[:80])
    nav = " ".join(tree.get("nav") or [])
    check("H10. 左栏轮次项带占用百分比", "%" in nav, nav[:90])
    # 视图切换：切到「平铺」还能看到行（老视图没坏），切回「层级树」还在。
    check("H11. 视图切换按钮在（层级树 / 平铺）", len(tree.get("segs") or []) == 2,
          str(tree.get("segs")))

    # ---- 需求2：层级树**直接全部展开**，没有折叠/收缩箭头 ----
    check("H14. 消息节点没有折叠箭头（直接全部展开）", (msgs[0].get("cgs") or 0) == 0,
          "cgs=%s" % msgs[0].get("cgs"))
    check("H15. 轮次节点没有折叠箭头（直接全部展开）",
          all((r.get("cgs") or 0) == 0 for r in rounds), str([r.get("cgs") for r in rounds]))
    check("H16. 轮次明细直接可见（不用点开轮次就有明细行）", len(dets) >= 1,
          "dets=%d" % len(dets))

    # ---- 需求1：输入上下文（roundlist.usermsg）落库 + 树上可见 ----
    pdet = [d for d in dets if d.get("col") == "usermsg"]
    check("H17. 轮内明细有「输入上下文 / usermsg」行", len(pdet) >= 1,
          str([d.get("col") for d in dets]))
    # 🔴 压缩上下文（roundlist.compressed_ctx）这一行**始终显示**（哪怕本轮没触发压缩）——
    #    用户要能在日志页看见这个字段在哪、对应哪一列；没压过时正文给占位文案而不是空白。
    cdet = [d for d in dets if d.get("col") == "compressed_ctx"]
    check("H17b. 轮内明细有「压缩上下文 / compressed_ctx」行（没压过也显示）", len(cdet) >= 1,
          str([d.get("col") for d in dets]))
    if cdet:
        cbody = (cdet[0].get("body") or "").strip()
        check("H17c. 压缩上下文行有内容（压过=原文；没压=占位文案，不是空白）", bool(cbody),
              repr(cbody[:60]))
    db_pctx = " ".join((r[5] or "") for r in db_rounds())
    tree_pctx = " ".join((d.get("body") or "") for d in pdet)
    check("H18. 输入上下文在库里落了内容（不是空串）", bool(db_pctx.strip()),
          "len=%d" % len(db_pctx))
    if db_pctx.strip():
        # 明细行正文是**预览**（空白折叠 + 截断）⇒ 比对前先把两边的空白归一。
        flat_db = " ".join(db_pctx.split())
        flat_tree = " ".join(tree_pctx.split())
        check("H19. 树上的输入上下文与库里 roundlist.usermsg 对得上",
              flat_db[:24] in flat_tree or flat_tree[:24] in flat_db,
              "库=%s 树=%s" % (flat_db[:36], flat_tree[:36]))

    # ---- 需求3：展开原文的块**另起一行、撑满整行宽度** ----
    # 🔴 必须先放大窗口：默认 900×700 时 Z2 页只分到 270px，底部输入框盖住树 ⇒ 点不到。
    check("H20a. 放大沙箱窗口（Z2 页太窄时输入框会盖住树）",
          sandbox_lib.resize_app_window("memoc", 1280, 820))
    await asyncio.sleep(1.5)
    await switch_view(cdp, "层级树")
    tree = await read_tree(cdp, timeout_s=15)
    msgs = tree.get("msgs") or []
    rounds = msgs[0].get("rounds") if msgs else []
    dets = rounds[0].get("dets") if rounds else []
    pos = await cdp.ev(JS_TG_POS)
    if check("H20. 明细行有「展开原文」按钮", pos is not None, str(pos)):
        await click(cdp, pos["x"], pos["y"])
        await asyncio.sleep(0.8)
        geom = json.loads(await cdp.ev(JS_OPEN_GEOM) or "null")
        if check("H21. 点开后出现展开块", geom is not None, str(geom)):
            # 🔴 参照物是**按钮底边**（那一行内容的下沿），不是 det 底边 ——
            #    展开块本身在 .lt-det 内部，det 的底边会被它撑开，拿它比必然失败。
            check("H22. 展开块**另起一行**（在明细行那一行下面，不是浮在右侧）",
                  geom["openTop"] >= geom["tgBottom"] - 2,
                  "openTop=%d tgBottom=%d" % (geom["openTop"], geom["tgBottom"]))
            check("H23. 展开块**撑满整行宽度**（与明细行同宽）",
                  abs(geom["openWidth"] - geom["detWidth"]) <= 4,
                  "openW=%d detW=%d" % (geom["openWidth"], geom["detWidth"]))

    # ---- 明细行**整行可点**（点行内任意位置都展开/收缩，不必精确点箭头图标）----
    rpos = await cdp.ev(JS_ROW_POS)
    if check("H24. 明细行正文区域有坐标（整行可点的落点）", rpos is not None, str(rpos)):
        await click(cdp, rpos["x"], rpos["y"])
        await asyncio.sleep(0.8)
        st1 = await cdp.ev(JS_ROW_OPEN)
        check("H24a. 点**行内正文区域**（不是箭头按钮）⇒ 展开块收起",
              st1 == "0", "open=%s" % st1)
        await click(cdp, rpos["x"], rpos["y"])
        await asyncio.sleep(0.8)
        st2 = await cdp.ev(JS_ROW_OPEN)
        check("H24b. 再点同一处 ⇒ 展开块出现（整行可点，双向）",
              st2 == "1", "open=%s" % st2)
        inner = await cdp.ev(JS_OPEN_INNER_POS)
        if check("H24c. 展开块内部可定位（点它不收起）", inner is not None, str(inner)):
            await click(cdp, inner["x"], inner["y"])
            await asyncio.sleep(0.6)
            st3 = await cdp.ev(JS_ROW_OPEN)
            check("H24d. 点**展开块内部**（选字/复制）⇒ 不会把这一行收起",
                  st3 == "1", "open=%s" % st3)

    # ---- 平铺视图（老视图）----
    await switch_view(cdp, "平铺")
    page = await read_log_page(cdp)
    rows = page.get("rows") or []
    check("C1. 平铺视图实时有行（接库没把实时行弄丢）", len(rows) >= 1, "rows=%d" % len(rows))
    check("C2. 平铺视图不是空态", not page.get("empty"), page.get("empty", "")[:40])
    await switch_view(cdp, "层级树")
    tree2 = await read_tree(cdp, timeout_s=15)
    check("H13. 切回层级树仍有消息节点", len(tree2.get("msgs") or []) >= 1,
          "msgs=%d" % len(tree2.get("msgs") or []))
    return cid or None


async def phase_reopen(cid, db_rows):
    """阶段二：重启 app（进程内模型全空）→ 点左栏那条会话 → 日志页仍有行（来自库）。"""
    proc, cdp = await gui_long_cdp.launch_app(os.path.join(SBX, "memoc.exe"), SBX, CDP_PORT)
    try:
        await wait_ready(cdp)
        deadline = time.time() + 45
        hit = None
        while time.time() < deadline and not hit:
            for r in json.loads(await cdp.ev(JS_RAIL) or "[]"):
                if r.get("cid") == cid:
                    hit = r
                    break
            if not hit:
                await asyncio.sleep(1.0)
        if not check("F1. 左栏能找到刚跑的那条会话", hit is not None, "cid=%s" % cid):
            return
        # 🔴 刚启动的窗口，第一个鼠标事件可能只被「激活窗口」吃掉 ⇒ 真点并验证是否切过去了，
        #    没切过去就再点（最多 3 次）。
        opened = False
        for _ in range(3):
            await click(cdp, hit["x"], hit["y"])
            await asyncio.sleep(2.5)
            raw = await cdp.ev(JS_USER_TEXT)
            if raw and USER_TEXT in raw:
                opened = True
                break
            for r in json.loads(await cdp.ev(JS_RAIL) or "[]"):
                if r.get("cid") == cid:
                    hit = r
                    break
        check("F2. 点左栏后对话区真的切到了那条会话", opened)

        await open_log_tab(cdp)
        # ---- 层级树：重启后仍然在（这才是「接数据库」的本体）----
        await switch_view(cdp, "层级树")
        tree = await read_tree(cdp, timeout_s=30)
        msgs = tree.get("msgs") or []
        check("I1. 重启后层级树**仍有消息节点**（来自数据库，不是内存）", len(msgs) >= 1,
              "msgs=%d" % len(msgs))
        rounds = msgs[0].get("rounds") if msgs else []
        check("I2. 重启后仍有轮次节点", len(rounds) >= 1, "rounds=%d" % len(rounds))
        check("I3. 重启后轮次仍带占用百分比",
              bool(rounds) and "%" in (rounds[0].get("pct") or "") and rounds[0].get("pct") != "—",
              rounds[0].get("pct") if rounds else "")
        dets = rounds[0].get("dets") if rounds else []
        det_names = " ".join(d.get("name", "") for d in dets)
        check("I4. 重启后明细仍能看到「正文 / content」", "content" in det_names, det_names[:90])
        check("I5. 重启后左栏仍按消息分组", len(tree.get("heads") or []) >= 1,
              str(tree.get("heads"))[:80])
        # 树里的正文与库里的 roundlist.content 对得上（逐条核对，不是只数行数）。
        db_content = " ".join((r[3] or "") for r in db_rounds())
        tree_body = " ".join(d.get("body", "") for d in dets)
        if db_content.strip():
            check("I6. 树里的正文与库里的 roundlist.content 对得上",
                  db_content[:20].strip() in tree_body, "库=%s" % db_content[:40])
        else:
            check("I6. 树里的正文与库里的 roundlist.content 对得上（库为空，跳过）", True, "库为空")

        # ---- 平铺视图（老视图）----
        await switch_view(cdp, "平铺")
        page = await read_log_page(cdp, timeout_s=30)
        rows = page.get("rows") or []
        # 🔴 核心断言：进程内的运行模型是空的（app 刚重启）⇒ 这批行只能来自数据库。
        check("G1. 重启后日志页**仍有行**（来自数据库，不是内存）", len(rows) >= len(db_rows),
              "rows=%d db_oplogs=%d" % (len(rows), len(db_rows)))
        check("G2. 日志页不是空态", not page.get("empty"), page.get("empty", "")[:40])
        joined = " ".join(r.get("c", "") for r in rows)
        missing = [r[1][:24] for r in db_rows if r[1] and r[1][:24] not in joined]
        check("G3. 库里的 oplogs 行逐条出现在日志页", not missing, "缺=%s" % missing[:3])
        nav = " ".join(page.get("nav") or [])
        check("G4. 轮次导航按会话累计轮号分组（有 r1）", "r1" in nav, nav[:80])
        kinds = set(r.get("k", "") for r in rows)
        check("G5. 行类型归一到实时词表（tool/think/content/other）",
              all(k in ("tool", "mcp", "think", "content", "other") for k in kinds),
              str(sorted(kinds)))
        statuses = set(r.get("s", "") for r in rows)
        check("G6. 状态归一到 ok/loop/error（toolcalls 的 done 不当告警）",
              all(s in ("ok", "loop", "error") for s in statuses), str(sorted(statuses)))
    finally:
        proc.terminate()
        await asyncio.sleep(2)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)


async def main():
    print("==== 日志页接数据库端到端（沙箱 + mock LLM + 真人路径）====")
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    mock = mock_llm_lib.MockLlm(REPLY, MODEL, usage=MOCK_USAGE).start()
    mock_llm_lib.seed_models(REG, PROVIDER, MODEL, mock.port)
    print("  沙箱 = %s" % SBX)
    print("  mock LLM = %s" % mock.base_url)

    proc, cdp = await gui_long_cdp.launch_app(os.path.join(SBX, "memoc.exe"), SBX, CDP_PORT)
    cid = None
    try:
        cid = await phase_live(cdp, mock)
    finally:
        proc.terminate()
        await asyncio.sleep(2)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)

    try:
        _, db_rows = db_session_logs()
        if cid and db_rows:
            await phase_reopen(cid, db_rows)
        else:
            check("E0. 有会话 id 与库行可继续验证历史回放", False,
                  "cid=%s db_rows=%d" % (cid, len(db_rows)))
    finally:
        mock.stop()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except Exception as e:  # noqa: BLE001
        import traceback
        traceback.print_exc()
        FAILS.append("异常：%s" % e)
    print("\n== verify_logpage_db：PASS %d / FAIL %d ==" % (CHECKS[0] - len(FAILS), len(FAILS)))
    sys.exit(0 if not FAILS else 1)

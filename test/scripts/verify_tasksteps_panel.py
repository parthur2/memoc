#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_tasksteps_panel.py —— 「任务步骤」面板端到端（沙箱 + mock LLM + 真人路径）。

被测缺陷（用户 2026-10-21 报障：**任务步骤面板显示的是工具调用流水，不是 LLM 自报的步骤**）：

  面板（辅助区「任务步骤」页签）应当显示 **messagelist.tasksteps** —— 即 LLM 每轮自报的
  `<section tp=tasksteps>` 步骤清单（标题 + 5 态状态）。实测它显示的却是一行一个工具名
  （web_search / web_search …），也就是「工具调用列表」。

  根因不在后端：后端落库与回包都对（真实库实测 messagelist.tasksteps 有 344 字节，
  load_session_history 顶层也带回来了），**前端根本没把 tasksteps 灌进运行模型**：
  `useAppActions.js` 的 onOpenSession 有两条路径 ——
    · 慢路径（本地没有该会话，首次打开）：从历史回包顺带取 tasksteps；
    · 快路径（内存里已有该会话条目）：**没取**。
  而应用启动时 list_sessions 已把会话塞进内存 ⇒ 点左栏**必走快路径** ⇒ 面板永远拿不到
  tasksteps ⇒ StepFeed 只好回落到渲染 tool 事件（= 工具调用流水）。

  本闸门锁两件事：
    ① 面板显示的是 tasksteps 步骤（标题 + 状态），**不是**工具流水；
    ② 重开会话（历史回放，走的正是那条快路径）后面板**仍然**显示 tasksteps。

链路：沙箱里的真 memoc.exe（CDP 驱动）→ **真点输入框 / 真逐字敲键盘 / 真按 Enter** →
  app 自己发 chat_start（model_id = 沙箱里种下的 mock 模型）→ mock LLM 回一段**带
  `<section tp=tasksteps>` 的正文** → 后端解析并落库 → 断言面板 DOM。

断言：
  A) 真人路径：输入框真拿到焦点、敲进去的字真在输入框里、mock LLM 真收到请求
  B) 落库：messagelist.tasksteps 非空，且是 `<section tp=tasksteps>` 原文
  C) 实时面板：2 个 .step-row；行文本 = 步骤 title；行 class = 状态映射；pill = 已完成 N / M
  D) 面板里**没有**工具流水（行文本不出现工具名）—— 用户要的语义
  E) 运行模型态 tasksteps 非空（React fiber 读真实 props，不从 DOM 反推）
  F) 重开会话（重启 app → 点左栏那条）后，历史回放**同口径**（同样 2 行、同样 title）

前置：build/release 已构建（scripts\\build.ps1 -Config Release，含前端产物）。
用法：python test/scripts/verify_tasksteps_panel.py
"""
import asyncio
import glob
import json
import os
import sqlite3
import sys
import time
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gui_type  # noqa: E402
import mock_llm_lib  # noqa: E402
import sandbox_lib  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_tsteps")
WS = os.path.join(SBX, ".memoc", "workspace")
REG = os.path.join(WS, "registry.db")
CDP_PORT = 9374

PROVIDER = "mock-tsteps"
MODEL = "mock-tsteps-model"
USER_TEXT = "任务步骤面板回归测试"

# mock LLM 的唯一回复：正文 + 一份 tasksteps 步骤清单（XML 协议形态）。
# 步骤 1 = done、步骤 2 = running ⇒ 面板应显示两个不同状态的图标，且 pill = 已完成 1 / 2 步。
T1 = "检索合肥天气数据源"
T2 = "抓取实时与逐日预报"
REPLY = (
    "本轮正文：已经拿到合肥的天气数据了。\n"
    "<section tp=tasksteps>"
    "<step index=1 title=%s description=用 web_search 找权威天气站 status=done></step>"
    "<step index=2 title=%s description=直连 wttr.in 取实时 JSON status=running></step>"
    "</section>"
) % (T1, T2)

FAILS = []
CHECKS = [0]


def check(name, ok, detail=""):
    CHECKS[0] += 1
    print("%s  %s%s" % ("PASS" if ok else "FAIL", name, ("  [" + detail + "]") if detail else ""))
    if not ok:
        FAILS.append(name)
    return ok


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
                    raise RuntimeError("%s 失败: %s" % (method, msg["error"]))
                return msg.get("result", {})

    async def ev(self, expr):
        r = await self.call("Runtime.evaluate",
                            {"expression": expr, "returnByValue": True, "awaitPromise": True})
        res = r.get("result", {})
        if res.get("subtype") == "error" or "exceptionDetails" in r:
            raise RuntimeError("页面表达式异常: %s" % json.dumps(r, ensure_ascii=False)[:200])
        return res.get("value")


JS_BOX = """(() => {
  const el = document.querySelector('textarea.cin');
  if (!el) return null;
  const r = el.getBoundingClientRect();
  return {x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
          w: r.width, h: r.height};
})()"""

JS_FOCUS = """(() => {
  const el = document.querySelector('textarea.cin');
  if (!el) return false;
  return document.activeElement === el;
})()"""

JS_VALUE = """(() => {
  const el = document.querySelector('textarea.cin');
  return el ? el.value : null;
})()"""

# 切到辅助区「任务步骤」页签（.aux-bar 上的 data-aux="steps"）。
JS_CLICK_TAB = """(() => {
  const t = document.querySelector('[data-aux="steps"]');
  if (!t) return 'no-tab';
  t.click();
  return 'ok';
})()"""

# 读「任务步骤」面板：行文本 / 行 class（状态）/ 头部 pill / 空态文案。
JS_PANEL = """(() => {
  const rows = Array.from(document.querySelectorAll('.tstep .step-row')).map((r) => ({
    cls: r.className,
    x: (r.querySelector('.sx') || {}).textContent || '',
    hd: (r.querySelector('.hd') || {}).textContent || '',
    icon: !!r.querySelector('.si svg'),
  }));
  const pill = (document.querySelector('.tstep .pill') || {}).textContent || '';
  const empty = (document.querySelector('.steps-pane .rempty') || {}).textContent || '';
  return JSON.stringify({rows: rows, pill: pill.trim(), empty: empty.trim()});
})()"""

# 运行模型态里的 tasksteps（React fiber 读真实 props，不从 DOM 反推）。
JS_MODEL = """(() => {
  const el = document.querySelector('.aux') || document.querySelector('.steps-pane');
  if (!el) return JSON.stringify({err: 'no .aux'});
  const key = Object.keys(el).find((k) => k.startsWith('__reactFiber$')
    || k.startsWith('__reactInternalInstance$'));
  let fiber = key ? el[key] : null;
  for (let d = 0; fiber && d < 40; d++) {
    const p = fiber.memoizedProps;
    if (p && typeof p === 'object' && typeof p.tasksteps === 'string') {
      return JSON.stringify({len: p.tasksteps.length, head: p.tasksteps.slice(0, 80)});
    }
    fiber = fiber.return;
  }
  return JSON.stringify({err: 'no tasksteps prop'});
})()"""

# 左栏会话行：按 React props 里的 conversation_id 认人（标题可能为空）。
JS_RAIL = """(() => {
  const out = [];
  document.querySelectorAll('.z-it').forEach((e) => {
    const key = Object.keys(e).find((k) => k.startsWith('__reactFiber$')
      || k.startsWith('__reactInternalInstance$'));
    let cid = '', fiber = key ? e[key] : null;
    for (let d = 0; fiber && d < 12; d++) {
      const p = fiber.memoizedProps;
      if (p && p.s && p.s.conversation_id) { cid = p.s.conversation_id; break; }
      fiber = fiber.return;
    }
    const r = e.getBoundingClientRect();
    out.push({cid: cid, title: e.getAttribute('title') || '',
              x: r.left + r.width / 2, y: r.top + r.height / 2});
  });
  return JSON.stringify(out);
})()"""

JS_USER_TEXT = """(() => {
  const rows = Array.from(document.querySelectorAll('.conv .msg .mav.u'));
  return rows.map((e) => ((e.parentElement || {}).innerText || '')).join('|');
})()"""


async def click(cdp, x, y):
    for kind in ("mousePressed", "mouseReleased"):
        await cdp.call("Input.dispatchMouseEvent",
                       {"type": kind, "x": x, "y": y, "button": "left", "clickCount": 1})
    await asyncio.sleep(0.2)


async def press_enter(cdp):
    for kind in ("keyDown", "keyUp"):
        await cdp.call("Input.dispatchKeyEvent",
                       {"type": kind, "key": "Enter", "code": "Enter",
                        "windowsVirtualKeyCode": 13, "nativeVirtualKeyCode": 13})
    await asyncio.sleep(0.1)


async def launch():
    import websockets
    proc = sandbox_lib.start_app(SBX)
    host = None
    for _ in range(45):
        host, _ = sandbox_lib.probe_cdp(CDP_PORT)
        if host:
            break
        time.sleep(1)
    if not host:
        proc.terminate()
        return proc, None, None
    data = json.loads(urllib.request.urlopen(
        "http://%s:%d/json/list" % (host, CDP_PORT), timeout=5).read())
    page = next(t for t in data
                if t.get("type") == "page" and "devtools" not in (t.get("url") or ""))
    ws = await websockets.connect(page["webSocketDebuggerUrl"], max_size=64 * 1024 * 1024,
                                  ping_interval=None)
    await ws.send(json.dumps({"id": 1, "method": "Target.attachToTarget",
                              "params": {"targetId": page["id"], "flatten": True}}))
    sid = None
    while True:
        msg = json.loads(await ws.recv())
        if msg.get("id") == 1:
            sid = msg["result"]["sessionId"]
            break
    return proc, Cdp(ws), ws


async def wait_ready(cdp, timeout_s=60):
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        box = await cdp.ev(JS_BOX)
        if box and box.get("w", 0) > 0:
            return box
        await asyncio.sleep(1.0)
    return None


async def read_panel(cdp, timeout_s=20):
    """切到「任务步骤」页签并读面板内容（切页签后要等 React 重渲）。"""
    deadline = time.time() + timeout_s
    last = {"rows": [], "pill": "", "empty": ""}
    while time.time() < deadline:
        await cdp.ev(JS_CLICK_TAB)
        await asyncio.sleep(0.8)
        raw = await cdp.ev(JS_PANEL)
        last = json.loads(raw) if raw else last
        if last.get("rows") or last.get("empty"):
            return last
    return last


def db_tasksteps():
    """沙箱库里最新一份非空 tasksteps（与后端 latestTaskSteps 同口径）+ 会话 id。"""
    ts, cid = "", ""
    for db in sorted(glob.glob(os.path.join(WS, "*", "*", "project.db"))):
        con = sqlite3.connect("file:%s?mode=ro" % db.replace("\\", "/"), uri=True)
        try:
            r = con.execute("SELECT tasksteps FROM messagelist WHERE tasksteps<>'' "
                            "ORDER BY msg_id DESC LIMIT 1").fetchone()
            if r and not ts:
                ts = r[0] or ""
            row = con.execute("SELECT conversationId FROM conversationlist "
                              "ORDER BY conv_id DESC LIMIT 1").fetchone()
            if row and not cid:
                cid = row[0]
        except sqlite3.Error:
            pass
        finally:
            con.close()
    return ts, cid


def assert_panel(tag, panel):
    """面板断言：显示的是 tasksteps 步骤（标题 + 状态），**不是**工具流水。"""
    rows = panel.get("rows") or []
    if not check("%s 面板有 2 行步骤" % tag, len(rows) == 2,
                 "rows=%d %s" % (len(rows), [r.get("x") for r in rows])):
        return
    texts = [r["x"] for r in rows]
    check("%s 行 1 = 步骤标题「%s」" % (tag, T1), texts[0] == T1, texts[0])
    check("%s 行 2 = 步骤标题「%s」" % (tag, T2), texts[1] == T2, texts[1])
    check("%s 行 class = 状态映射（done / run）" % tag,
          "done" in rows[0]["cls"] and "run" in rows[1]["cls"],
          "%s | %s" % (rows[0]["cls"], rows[1]["cls"]))
    check("%s 每行都有状态图标" % tag, all(r.get("icon") for r in rows))
    check("%s 头部 pill = 已完成 1 / 2 步" % tag,
          "1" in panel.get("pill", "") and "2" in panel.get("pill", ""), panel.get("pill", ""))
    # 用户要的语义：面板显示的是步骤清单，不是工具调用流水。
    joined = " ".join(texts)
    check("%s 面板里没有工具流水（不出现 web_search / shell）" % tag,
          "web_search" not in joined and "shell" not in joined, joined[:120])
    check("%s 面板里没有空态提示（说明确实渲染了步骤卡）" % tag, not panel.get("empty"),
          panel.get("empty", "")[:60])


async def phase_live(cdp, mock):
    """阶段一：真人路径跑一轮 → 断言实时面板。"""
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

    # 等落库（tasksteps 在 run 收口时写进 messagelist.tasksteps）。
    deadline = time.time() + 120
    ts = ""
    while time.time() < deadline:
        ts, _ = db_tasksteps()
        if ts:
            break
        await asyncio.sleep(1.0)
    if not check("B1. 落库 messagelist.tasksteps 非空", bool(ts), "len=%d" % len(ts)):
        return None
    check("B2. 落库内容是 <section tp=tasksteps> 原文",
          "<section tp=tasksteps>" in ts and T1 in ts and T2 in ts, ts[:120])

    panel = await read_panel(cdp)
    assert_panel("C", panel)

    # 🔴 轮询而不是读一次：草稿会话物化成真会话时 sid 变化会**重置运行模型**
    #    （runmodel 在 sid 变化时 reset）⇒ 读 fiber 正好落在那个窗口里会读到空串
    #    ⇒ 表现为「E1 偶发红」（实测同闸门重跑即过）。这里等它稳定下来。
    model = {}
    deadline = time.time() + 20
    while time.time() < deadline:
        model = json.loads(await cdp.ev(JS_MODEL) or "{}")
        if model.get("len", 0) > 0:
            break
        await asyncio.sleep(0.8)
    check("E1. 运行模型态 tasksteps 非空（fiber 读真实 props）",
          model.get("len", 0) > 0, json.dumps(model, ensure_ascii=False)[:120])
    _, cid = db_tasksteps()
    return cid


async def phase_reopen(cid):
    """阶段二：重启 app（同一沙箱库）→ 点左栏那条会话 → 断言历史回放的面板。"""
    proc, cdp, ws = await launch()
    if not cdp:
        check("F0. 重启 app / CDP 就绪", False)
        return
    try:
        await wait_ready(cdp)
        deadline = time.time() + 45
        hit = None
        while time.time() < deadline and not hit:
            rows = json.loads(await cdp.ev(JS_RAIL) or "[]")
            for r in rows:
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
            rows = json.loads(await cdp.ev(JS_RAIL) or "[]")
            for r in rows:
                if r.get("cid") == cid:
                    hit = r
                    break
        check("F2. 点左栏后对话区真的切到了那条会话", opened)
        panel = await read_panel(cdp)
        assert_panel("G", panel)
    finally:
        await ws.close()
        proc.terminate()
        await asyncio.sleep(2)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)


async def main():
    print("==== 任务步骤面板端到端（沙箱 + mock LLM + 真人路径）====")
    # 🔴 v1.48.6 起「任务完成」看**显式完成信号**：步骤清单**全部** done 才算完成。
    #    本闸门刻意要的是「模型还在干活」的中途状态（步骤 2 = running ⇒ pill = 已完成 1/2 步）
    #    ⇒ 在新口径下那正是「未完成」⇒ 会被续轮 ⇒ 收口失败 ⇒ 历史回放那一段的前提就没了。
    #    ⇒ 本闸门不测完成判定 ⇒ 沙箱把 completion_signal 置 0（走旧口径：零工具调用即完成）。
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT, extra_config=[
        ("agent.round", "completion_signal", "0"),
    ])
    mock = mock_llm_lib.MockLlm(REPLY, MODEL).start()
    mock_llm_lib.seed_models(REG, PROVIDER, MODEL, mock.port)
    print("  沙箱 = %s" % SBX)
    print("  mock LLM = %s" % mock.base_url)

    proc, cdp, ws = await launch()
    if not cdp:
        check("沙箱 app 启动 / CDP 就绪", False)
        mock.stop()
        return
    print("  CDP 就绪")
    try:
        cid = await phase_live(cdp, mock)
    finally:
        await ws.close()
        proc.terminate()
        await asyncio.sleep(2)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)

    try:
        if cid:
            await phase_reopen(cid)
    finally:
        mock.stop()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except Exception as e:  # noqa: BLE001
        import traceback
        traceback.print_exc()
        FAILS.append("异常：%s" % e)
    print("\n== verify_tasksteps_panel：PASS %d / FAIL %d ==" % (CHECKS[0] - len(FAILS), len(FAILS)))
    sys.exit(0 if not FAILS else 1)

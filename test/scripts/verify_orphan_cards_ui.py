# -*- coding: utf-8 -*-
"""verify_orphan_cards_ui.py —— 「工具卡掉进『更早轮次』块」的真机闸门（沙箱自造缺陷状态）。

被测缺陷（用户 2026-10-25 报障）：

  「图片里面的更早轮次以下的内容还是出现了，已经很多次了……每次异常的时候，
    roundlist 里面的内容跟显示的内容就不一样。关掉重开软件也是一样的问题。」

🔴 根因链（用**真实库**复算出来的，不是猜的）：

  ① `roundlist` 的轮次行是在**轮末**才建的（RoundEnvelope 事件 = 一轮跑完才发），
     而 `toolcalls` 的工具行在**轮内**就落（工具一执行完就写）
     ⇒ **轮中途被打断**（关软件 / 收口被判失败）时，该轮有工具行却没有轮次行。
     真实库实测（convId=57）：工具行 r7 落在 +585985ms，而 r7 的轮次行落在 +585992ms
     —— 工具行**比轮次行早 7ms**（同一轮，工具先落、轮末才补轮次行）。
  ② 前端把「轮号没被任何消息轮块覆盖」的工具卡**一律**判成「孤儿」，
     堆进对话末尾的「更早轮次」块 —— 而它其实是**当前这条消息的执行轮**。
  ③ 于是：轮次行的缺失（①）+ 误分类（②）= 工具卡整片掉到「更早轮次」，
     且 roundlist（有 26 轮）与界面（只显示有轮次行的那些轮）对不上。

  ⇒ 修法（前端自愈，不改后端契约）：
     「轮块缺失」的工具卡**就地补一个轮块**（带轮号），**不进「更早轮次」块**；
     「更早轮次」块只装**真正的更早轮次**（轮号小于已加载轮块的最小轮号）。

🔴 为什么**自己造缺陷状态**而不是去用户真实库里找：
  真实库里那种「有工具行、缺轮次行」的会话是**偶发**的（轮被打断才出现），
  等它出现再验 ⇒ 闸门大多数时候是 SKIP ⇒ 等于没有闸门。
  本脚本改为：沙箱里用 mock LLM 真跑出一段多轮工具会话（真实落库），
  再**手工删掉中间那一轮的 roundlist 行** ⇒ 精确复现缺陷①的最终状态
  （该轮有工具行、没有轮次行），且**可复现、不依赖用户数据**。

断言（全部从 DOM / SQLite 读，不猜）：
  A. 真机跑出多轮工具会话（真实落库：roundlist N 行 + toolcalls M 行）。
  B. 删掉中间某轮（有工具行）的 roundlist 行 ⇒ 该轮只剩工具行。
  C. 重开该会话 ⇒ **「更早轮次」块里没有工具卡**（修前这里会堆那几张卡）。
  D. 对话区里每张工具卡都在**某个带轮号标签的轮块**里（没有游离的卡）。
  E. 界面上的工具卡数 == 库里的工具行数（显示与库一致）。
  F. 被删掉轮次行的那一轮，界面上**有一块带它轮号的轮块**（就地补块生效）。

跑法：python test/scripts/verify_orphan_cards_ui.py
约束：不修改 src/ 下任何代码；全程跑在 tmp/sbx_orphan 隔离沙箱
      （build/release 的副本 + 专用 CDP 端口 9399），**不碰用户真实工作区**。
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
import mock_llm_lib  # noqa: E402
import sandbox_lib  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_orphan")
# 🔴 沙箱里项目库的**真实位置** = <沙箱>/.memoc/workspace/<根>/<project_id>/project.db
#   （<沙箱>/workspace/<id>/project.db 是**交付目录里带过来的旧库**，app 根本没写它 ——
#    早期按它找库 ⇒ 读到 2025-10 的老数据 ⇒ 闸门恒假红）。
WS = os.path.join(SBX, ".memoc", "workspace")
REG = os.path.join(WS, "registry.db")
CDP_PORT = 9399

PROVIDER = "mock-orphan"
MODEL = "mock-orphan-model"
USER_TEXT = "孤儿工具卡回归测试"

# mock LLM 的三轮回复：r1/r2 各带一次工具调用（r3 无工具）。
R1 = "第一轮正文：先执行一条命令。"
R2 = "第二轮正文：再执行一条命令。"
# 🔴 v1.48.6 起「任务完成」看**显式完成信号**：末轮（没有工具调用的那轮）必须带 <resultsummary>，
#    否则判「未完成」⇒ 续轮 ⇒ 轮数变多 ⇒ 本闸门「删掉一轮 roundlist 行」的复刻前提就变了。
R3 = "第三轮正文：结论已经明确。\n<resultsummary>已经做完了。</resultsummary>"

FAILS = []
CHECKS = [0]


def check(name, ok, detail=""):
    CHECKS[0] += 1
    print("%s  %s%s" % ("PASS" if ok else "FAIL", name, ("  [" + detail + "]") if detail else ""))
    if not ok:
        FAILS.append(name)
    return ok


def tool_call(name, params):
    inner = "".join("<parameter=%s>%s</parameter>" % (k, v) for k, v in params.items())
    return "<tool_call><function=%s>%s</function></tool_call>" % (name, inner)


REPLIES = [
    R1 + "\n" + tool_call("shell", {"cmd": "echo memoc-oc-1"}),
    R2 + "\n" + tool_call("shell", {"cmd": "echo memoc-oc-2"}),
    R3,
]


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


# 对话区：每张工具卡落在哪个块、块的标签、是不是「更早轮次」块。
JS_CARDS = """(() => {
  const cards = [];
  document.querySelectorAll('.conv .tc').forEach((el) => {
    const blk = el.closest('.rblk');
    const no = blk ? blk.querySelector('.rblk-no') : null;
    const nm = el.querySelector('.tc-head-name');
    const sm = el.querySelector('.tc-head-summary');
    cards.push({
      name: nm ? (nm.innerText || '') : '',
      summary: sm ? (sm.innerText || '') : '',
      extra: !!(blk && blk.classList.contains('rblk-extra')),
      round: no ? (no.innerText || '').trim() : '',
      inBlock: !!blk,
    });
  });
  return JSON.stringify(cards);
})()"""

# 对话区里全部轮块的标签（区分「更早轮次」块）。
JS_BLOCKS = """(() => {
  const out = [];
  document.querySelectorAll('.conv .rblk').forEach((b) => {
    const no = b.querySelector('.rblk-no');
    out.push({
      no: no ? (no.innerText || '').trim() : '',
      extra: b.classList.contains('rblk-extra'),
      cards: b.querySelectorAll('.tc').length,
    });
  });
  return JSON.stringify(out);
})()"""

# 左栏会话行：从 React fiber 里取 conversation_id（标题可能为空 ⇒ 不能按标题认人）。
JS_RAIL = """(() => JSON.stringify(Array.from(document.querySelectorAll('.z-it')).map((e, i) => {
  const r = e.getBoundingClientRect();
  const key = Object.keys(e).find((k) => k.startsWith('__reactFiber$')
    || k.startsWith('__reactInternalInstance$'));
  let cid = '';
  let fiber = key ? e[key] : null;
  for (let d = 0; fiber && d < 12; d++) {
    const p = fiber.memoizedProps;
    if (p && p.s && p.s.conversation_id) { cid = p.s.conversation_id; break; }
    fiber = fiber.return;
  }
  return {i: i, cid: cid, title: e.getAttribute('title') || '',
          x: r.left + r.width / 2, y: r.top + r.height / 2};
})))()"""

# 对话区里有没有出现「更早轮次」块（.rblk-extra）。
JS_EXTRA = """(() => {
  const out = [];
  document.querySelectorAll('.conv .rblk-extra').forEach((b) => {
    out.push({cards: b.querySelectorAll('.tc').length,
              text: (b.innerText || '').replace(/\\s+/g, ' ').slice(0, 80)});
  });
  return JSON.stringify(out);
})()"""

JS_BOX = """(() => {
  const el = document.querySelector('textarea.cin');
  if (!el) return null;
  const r = el.getBoundingClientRect();
  return {x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
          w: r.width, h: r.height};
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
    import urllib.request
    import websockets
    proc = sandbox_lib.start_app(SBX)
    host = None
    for _ in range(60):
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
    return proc, Cdp(ws), ws


async def wait_ready(cdp, timeout_s=60):
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        box = await cdp.ev(JS_BOX)
        if box and box.get("w", 0) > 0:
            return box
        await asyncio.sleep(1.0)
    return None


async def wait_rail(cdp, cid, timeout_s=60):
    deadline = time.time() + timeout_s
    rows = []
    while time.time() < deadline:
        rows = json.loads(await cdp.ev(JS_RAIL) or "[]")
        for r in rows:
            if cid and r.get("cid") == cid:
                return r
        await asyncio.sleep(1.0)
    return None


async def wait_cards(cdp, want, timeout_s=90):
    deadline = time.time() + timeout_s
    last = []
    while time.time() < deadline:
        last = json.loads(await cdp.ev(JS_CARDS) or "[]")
        if len(last) >= want:
            return last
        await asyncio.sleep(1.0)
    return last


def sandbox_dbs():
    return sorted(glob.glob(os.path.join(WS, "*", "*", "project.db")))


def db_rows(conv_row_id):
    """沙箱库里某会话的 roundlist / toolcalls（按 id 升序）。app 关闭后调用。"""
    for db in sandbox_dbs():
        con = sqlite3.connect(db)
        try:
            rounds = con.execute(
                "SELECT round_no FROM roundlist WHERE conv_id=? ORDER BY round_id",
                (conv_row_id,)).fetchall()
            tools = con.execute(
                "SELECT toolcall_id, roundid, tool_name FROM toolcalls WHERE conv_id=? ORDER BY toolcall_id",
                (conv_row_id,)).fetchall()
            if rounds or tools:
                return rounds, tools
        except sqlite3.Error:
            continue
        finally:
            con.close()
    return [], []


def find_conv_row(conv_id):
    """conversationId（UUID）→ conversationlist.id（整数）。app 关闭后调用。"""
    for db in sandbox_dbs():
        con = sqlite3.connect(db)
        try:
            row = con.execute("SELECT conv_id FROM conversationlist WHERE conversationId=?",
                              (conv_id,)).fetchone()
            if row:
                return row[0]
        except sqlite3.Error:
            continue
        finally:
            con.close()
    return None


def synth_defect(conv_row_id):
    """删掉中间某轮（有工具行）的 roundlist 行 ⇒ 该轮只剩工具行（复现缺陷①）。

    必须删**中间**那轮：删最后一条 ⇒ 该轮号 > 已加载轮块的最大轮号 ⇒
    新旧两种口径都判 missing ⇒ 测不出「就地补块 vs 丢进更早轮次」的差别。
    返回被删的轮号；没有可删的行 ⇒ None。
    """
    for db in sandbox_dbs():
        con = sqlite3.connect(db)
        try:
            rows = con.execute(
                "SELECT round_id, round_no FROM roundlist WHERE conv_id=? ORDER BY round_id",
                (conv_row_id,)).fetchall()
            if len(rows) < 2:
                continue
            for rid, rno in rows[:-1]:
                n_tool = con.execute(
                    "SELECT COUNT(*) FROM toolcalls WHERE conv_id=? AND roundid=?",
                    (conv_row_id, rno)).fetchone()[0]
                if n_tool <= 0:
                    continue
                con.execute("DELETE FROM roundlist WHERE round_id=?", (rid,))
                con.commit()
                print("[合成] 删掉 roundlist id=%s（轮号 r%s，该轮 %d 条工具行）"
                      % (rid, rno, n_tool))
                return rno
        except sqlite3.Error as ex:
            print("[合成] 跳过 %s: %s" % (db, ex))
            continue
        finally:
            con.close()
    return None


async def phase_live(cdp, llm):
    """阶段一：真人路径跑一轮多轮工具任务 → 真实落库。"""
    box = await wait_ready(cdp)
    if not check("A0. webview 首屏就绪", bool(box), str(box)):
        return None
    await click(cdp, box["x"], box["y"])
    await gui_type.type_text(cdp, USER_TEXT)
    await press_enter(cdp)
    deadline = time.time() + 120
    while time.time() < deadline and len(llm.requests) < 3:
        time.sleep(0.5)
    check("A1. mock LLM 真收到 3 次请求（这轮真是多轮任务）", len(llm.requests) >= 3,
          "requests=%d" % len(llm.requests))
    cards = await wait_cards(cdp, 2, timeout_s=120)
    check("A2. 对话区渲染出 2 张工具卡", len(cards) >= 2, "cards=%d" % len(cards))
    # 🔴 不在这里读库取会话 ID：app 还在跑 ⇒ 数据在 SQLite 的 WAL 里没 checkpoint，
    #    只读连接看不到 ⇒ 拿到空值。改成**关掉 app 之后**再从库取（见 main）。
    return len(cards)


def newest_conv_uuid():
    """库里工具行最多的那条会话的 conversationId（= 刚跑出来的那条）。

    🔴 必须在 app **关闭之后**调用：app 在跑时数据在 WAL 里没 checkpoint，
    只读连接读不到 ⇒ 拿到空值（实测踩过：闸门在这里就返回空了）。
    """
    best = ("", 0)
    for db in sandbox_dbs():
        con = sqlite3.connect(db)
        try:
            for cid, cuuid, n in con.execute(
                    "SELECT c.conv_id, c.conversationId, COUNT(t.toolcall_id) AS n FROM conversationlist c"
                    "  JOIN toolcalls t ON t.conv_id=c.conv_id GROUP BY c.conv_id"
                    " ORDER BY n DESC, c.conv_id DESC").fetchall():
                if n > best[1]:
                    best = (cuuid, n)
        except sqlite3.Error:
            continue
        finally:
            con.close()
    return best[0]


async def phase_reopen(cdp, conv, deleted_round, n_tools):
    """阶段二：重启 app → 点左栏那条会话 → 断言历史回放的 DOM。"""
    hit = await wait_rail(cdp, conv)
    if not check("B1. 左栏能找到刚跑的那条会话", hit is not None, "cid=%s" % conv[:8]):
        return
    opened = False
    for _ in range(3):
        hit = await wait_rail(cdp, conv, timeout_s=10) or hit
        await click(cdp, hit["x"], hit["y"])
        await asyncio.sleep(3.0)
        raw = await cdp.ev(JS_USER_TEXT)
        if raw and USER_TEXT in raw:
            opened = True
            break
    if not check("B2. 点左栏后对话区真的切到了那条会话", opened):
        return

    cards = await wait_cards(cdp, 1, timeout_s=60)
    extras = json.loads(await cdp.ev(JS_EXTRA) or "[]")
    extra_cards = sum(int(e.get("cards") or 0) for e in extras)

    # 🔴 核心断言：「更早轮次」块里**不许**有工具卡（修前这里会堆那几张缺轮次行的卡）。
    ok_b = check("C. 「更早轮次」块里没有工具卡（缺轮次行的卡就地补了轮块）",
                 extra_cards == 0, "extra 块=%d 卡=%d" % (len(extras), extra_cards))
    if not ok_b:
        print("       extra 块内容: %s" % [e.get("text") for e in extras])
    check("C2. 没有「更早轮次」孤儿块", len(extras) == 0, "块数=%d" % len(extras))

    # 每张卡都在某个带轮号标签的轮块里（没有游离的卡）。
    free = [c for c in cards if not c["inBlock"]]
    check("D. 每张工具卡都在轮块里", not free,
          "游离=%d %s" % (len(free), [(c["name"], c["round"]) for c in free]))
    check("D2. 每张卡的轮块都有轮号标签",
          bool(cards) and all(c["round"] for c in cards),
          str([(c["name"], c["round"]) for c in cards]))
    check("D3. 没有任何卡掉进「更早轮次」块", not any(c["extra"] for c in cards),
          str([(c["name"], c["round"]) for c in cards if c["extra"]]))

    # 显示与库一致：界面工具卡数 == 库里的工具行数。
    check("E. 界面工具卡数 == 库里的工具行数（显示与库一致）",
          len(cards) == n_tools, "界面=%d 库=%d" % (len(cards), n_tools))

    # 被合成出来的那一轮 ⇒ 界面上有一块带它轮号的轮块（就地补块生效）。
    blocks = json.loads(await cdp.ev(JS_BLOCKS) or "[]")
    labels = [b["no"] for b in blocks if not b["extra"]]
    want_label = "r%d" % deleted_round
    check("F. 被合成的轮次就地补出了带轮号的轮块（%s）" % want_label,
          want_label in labels, "轮块标签=%s" % labels)
    on_want = [c for c in cards if c["round"] == want_label]
    check("F2. 该轮的工具卡挂在补出来的轮块里", len(on_want) > 0,
          str([(c["name"], c["round"]) for c in cards]))


EXPECT_TOOLS = 2


async def main():
    print("==== verify_orphan_cards_ui（沙箱 + mock 多轮 LLM + 自造缺陷状态）====")
    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        print("[SKIP] build/release/memoc.exe 不存在")
        return 0
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    llm = mock_llm_lib.MockLlm(REPLIES, model=MODEL).start()
    mock_llm_lib.seed_models(REG, PROVIDER, MODEL, llm.port)
    print("  沙箱 = %s" % SBX)
    print("  mock LLM = %s" % llm.base_url)

    proc, cdp, ws = await launch()
    if not cdp:
        check("沙箱 app 启动 / CDP 就绪", False)
        llm.stop()
        return 1
    try:
        n_cards = await phase_live(cdp, llm)
    finally:
        await ws.close()
        proc.terminate()
        await asyncio.sleep(2)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)

    # app 关了再读库（见 newest_conv_uuid 的说明：app 在跑时 WAL 没 checkpoint）。
    conv = newest_conv_uuid()
    if not check("A3. 沙箱库里找得到刚跑的那条会话", bool(conv), "cid=%s" % conv[:8]):
        llm.stop()
        return 1
    conv_row = find_conv_row(conv)
    if not check("A3b. 能把 conversationId 映射到会话行号", conv_row is not None,
                 "row=%s" % conv_row):
        llm.stop()
        return 1
    rounds, tools = db_rows(conv_row)
    check("A4. 落库 3 个执行轮", len(rounds) == 3, "rounds=%d" % len(rounds))
    check("A5. 落库 2 条工具调用行", len(tools) == 2, "tools=%d" % len(tools))
    deleted_round = synth_defect(conv_row)
    if not check("A6. 合成出「有工具行、缺轮次行」的状态", deleted_round is not None,
                 "轮号=%s" % deleted_round):
        llm.stop()
        return 1
    rounds2, tools2 = db_rows(conv_row)
    check("A7. 合成后：该轮只剩工具行、轮次行没了",
          len(rounds2) == len(rounds) - 1 and len(tools2) == len(tools),
          "rounds=%d tools=%d" % (len(rounds2), len(tools2)))

    try:
        proc, cdp, ws = await launch()
        if not cdp:
            check("B0. 重启 app / CDP 就绪", False)
            return 1
        try:
            await phase_reopen(cdp, conv, deleted_round, len(tools2))
        finally:
            await ws.close()
            proc.terminate()
            await asyncio.sleep(2)
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
    finally:
        llm.stop()
    print("\n== verify_orphan_cards_ui：PASS %d / FAIL %d =="
          % (CHECKS[0] - len(FAILS), len(FAILS)))
    return 1 if FAILS else 0


if __name__ == "__main__":
    try:
        sys.exit(asyncio.run(main()))
    except Exception as e:  # noqa: BLE001
        import traceback
        traceback.print_exc()
        FAILS.append("异常：%s" % e)
        print("\n== verify_orphan_cards_ui：PASS %d / FAIL %d =="
              % (CHECKS[0] - len(FAILS), len(FAILS)))
        sys.exit(1)

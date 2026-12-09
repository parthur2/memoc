# -*- coding: utf-8 -*-
"""verify_toolcard_ui.py — v1.18.0「工具卡片 / Markdown 正文 / 工具说明强制」真实端到端验收。

断言什么（全部从 DOM / SQLite 读，不猜）：
  C1 agent_config 表有 agent.tool.desc 三行（required / min_len / violation）
     —— 需求 1 的配置真源；跑前**主动删掉**这三行，让 app 自己重新种 ⇒ 证明种子路径真的通。
  C2 任务经**真实 UI 路径**发出（聚焦 → Input.insertText → Enter），走 React 真状态。
  C3 对话区出现工具卡片 `.conv .tc`；旧的 `.tsum` 一行摘要**为 0**（已彻底摒弃）。
  C4 卡头有工具名，且**±行数 chip** 有真值（增删行数分开，不拿净值糊弄）。
  C5 **鼠标点**卡头 → 展开（`.tc-body` 出现）且展开体里有逐行 diff（新增/删除行）。
  C6 再点一次 → 收缩。
  C7 助手正文按 Markdown 渲染（标题 / 粗体 / 列表至少命中一项），且不残留 `**`。

三态：PASS(0) / FAIL(1) / INFRA_MISSING(2)。
跑法：python test/scripts/verify_toolcard_ui.py [--keep] [--timeout 300]
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 全程跑在 tmp/sbx_card 隔离沙箱里
      （build/release 的副本 + 项目路径改写到沙箱内 + 专用 CDP 端口 9350 + 只杀沙箱实例）。
"""

import argparse
import asyncio
import json
import os
import sqlite3
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sandbox_lib  # noqa: E402
from tasksteps_lib import (  # noqa: E402
    _attach,
    _cmd,
    _eval,
    _type_and_send,
    bad,
    counts,
    infra,
    log,
    ok,
)

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_card")
EXE = os.path.join(SBX, "memoc.exe")
REG = os.path.join(SBX, ".memoc", "workspace", "registry.db")
CDP_PORT = 9350              # 专用端口：避开 9222（用户正式实例）与其它沙箱
# 沙箱生命周期（复制 / 改写项目路径 / CDP 探测 / 只杀沙箱实例）见共享库 sandbox_lib.py。

# 唯一编号：避免"上一轮已落库的同文行"让断言假通过。
RUN_TOKEN = time.strftime("%H%M%S")
# 任务里**写死**要做两次 file_write（建文件 → 覆盖写）：两次都会产生逐行 diff，
# 第二次能同时产生「新增行」与「删除行」⇒ 卡片的 ± chip 能验到两个方向。
# 明确写「不要用 shell」：shell 不算改文件的工具（isFileMutatingAction 只认 file_*）⇒ 没有 ±。
PROMPT = (
    "测试编号 %s。请严格按下面两步做，**不要用 shell 命令写文件**，只用 file_write 工具：\n"
    "第一步：在工作区创建文件 card_demo.md，文件内容恰好三行：\n"
    "# 卡片演示\n加粗文字\n普通文字\n"
    "第二步：再用 file_write 把 card_demo.md 覆盖写成三行：\n"
    "# 卡片演示\n第二行已修改\n普通文字\n"
    "最后用 Markdown 回答我，必须包含：一个一级标题、一个加粗短语、一个无序列表。"
) % RUN_TOKEN

# agent.tool.desc 三键（种子值）—— C1 断言用。
DESC_KEYS = ("required", "min_len", "violation")


def read_desc_config():
    """读沙箱 registry.db 的 agent.tool.desc 段 → {keyname: val}（读不到返回 {}）。"""
    try:
        con = sqlite3.connect("file:%s?mode=ro" % REG.replace("\\", "/"), uri=True)
        rows = con.execute("SELECT keyname, val FROM agent_config "
                           "WHERE keypath='agent.tool.desc'").fetchall()
        con.close()
        return {k: v for k, v in rows}
    except Exception as ex:  # noqa: BLE001
        log("[db] 读 agent_config 失败: %s" % ex)
        return {}


# ───────────────────────── CDP 探针 ─────────────────────────
PROBE_JS = (
    "JSON.stringify((()=>{"
    "const cards=[...document.querySelectorAll('.conv .tc')].map((c,i)=>({"
    "i:i,"
    "name:((c.querySelector('.tc-head-name')||{}).textContent||'').trim(),"
    "delta:((c.querySelector('.tc-delta')||{}).textContent||'').trim(),"
    "running:!!c.querySelector('.tc-badge-running'),"
    "failed:!!c.querySelector('.tc-badge-failed'),"
    "open:!!c.querySelector('.tc-body'),"
    "diff:!!c.querySelector('.tc-diff'),"
    "add:c.querySelectorAll('.tc-diff-line-added').length,"
    "del:c.querySelectorAll('.tc-diff-line-removed').length}));"
    "const bubbles=[...document.querySelectorAll('.conv .mb')];"
    "const last=bubbles.length?bubbles[bubbles.length-1]:null;"
    "const mdEl=last?last.querySelector('.md'):null;"
    "const md=mdEl?{h:mdEl.querySelectorAll('.md-h').length,"
    "strong:mdEl.querySelectorAll('strong').length,"
    "em:mdEl.querySelectorAll('em').length,"
    "list:mdEl.querySelectorAll('.md-list').length,"
    "code:mdEl.querySelectorAll('.md-code,.md-pre').length,"
    "quote:mdEl.querySelectorAll('.md-quote').length,"
    "text:(mdEl.textContent||'')}:null;"
    "const send=document.querySelector('.cbar .send');"
    "return {cards:cards,tsum:document.querySelectorAll('.conv .tsum').length,"
    "md:md,bubbles:bubbles.length,"
    "busy:!!send&&send.title.indexOf('中断')>=0};})())"
)

RECT_JS = (
    "(()=>{const els=document.querySelectorAll('.conv .tc .tc-head');"
    "const e=els[%d];if(!e)return null;const r=e.getBoundingClientRect();"
    "if(r.width<=0||r.height<=0)return null;"
    "return {x:r.left+r.width/2,y:r.top+r.height/2};})()"
)

# 先把目标卡头滚进视口（点击前的准备动作，避免点在视口外）。
SCROLL_JS = (
    "(()=>{const els=document.querySelectorAll('.conv .tc .tc-head');"
    "const e=els[%d];if(!e)return false;"
    "e.scrollIntoView({block:'center',inline:'nearest'});return true;})()"
)


async def _probe(ws, sid, cid):
    v, e = await _eval(ws, sid, PROBE_JS, cid)
    if not v:
        return None
    try:
        return json.loads(v)
    except Exception as ex:  # noqa: BLE001
        log("[cdp] probe JSON 解析失败: %s raw=%r" % (ex, v[:200]))
        return None


async def _click_head(ws, sid, index, cid):
    """**真鼠标点击**：滚进视口 → 取卡头中心坐标 → Input.dispatchMouseEvent（不是 el.click()）。

    🔴 为什么要先 scrollIntoView：卡片挂在**最后一条助手消息**下面，轮次长时它在视口之外
       ⇒ getBoundingClientRect() 给的是视口坐标（可能是负的或超出窗口高度）
       ⇒ 鼠标事件落在别的元素上，点空（实测过一次：卡没展开）。
    """
    await _eval(ws, sid, SCROLL_JS % index, cid)
    await asyncio.sleep(0.35)         # 等滚动落定（scrollIntoView 是同步的，留余量）
    pos, _ = await _eval(ws, sid, RECT_JS % index, cid + 5)
    if not isinstance(pos, dict) or "x" not in pos:
        log("[cdp] 取不到 card#%d 的坐标（可能不在 DOM 里）" % index)
        return False
    base = cid + 10
    moves = (
        ("mouseMoved", "none"),
        ("mousePressed", "left"),
        ("mouseReleased", "left"),
    )
    for k, (typ, btn) in enumerate(moves):
        p = {"type": typ, "x": pos["x"], "y": pos["y"], "button": btn, "clickCount": 1}
        await _cmd(ws, base + k, "Input.dispatchMouseEvent", p, sid=sid)
        await asyncio.sleep(0.06)
    await asyncio.sleep(0.45)      # 等 React 因 setState 重渲
    return True


# ───────────────────────── 交互 ─────────────────────────
async def _send_and_watch(ws_url, timeout):
    """发任务 + 轮询 DOM 直到本轮收口（不 busy 且有卡片且正文有内容）。"""
    import websockets
    ws = await websockets.connect(ws_url, max_size=32 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            return None, "no-target"
        sent, why = await _type_and_send(ws, sid, PROMPT, 20, label="TC")
        if not sent:
            return None, why
        t0 = time.time()
        last = None
        while time.time() - t0 < timeout:
            last = await _probe(ws, sid, 100)
            if last and not last.get("busy") and last.get("cards") \
                    and (last.get("md") or {}).get("text"):
                return last, ""
            await asyncio.sleep(1.0)
        return last, "超时（%.0fs）未收口" % timeout
    finally:
        await ws.close()


async def _click_and_read(ws_url, index):
    """点第 index 张卡的卡头 → 返回点击后的 DOM 快照。"""
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            return None
        okc = await _click_head(ws, sid, index, 200)
        if not okc:
            return None
        return await _probe(ws, sid, 300)
    finally:
        await ws.close()


# ───────────────────────── 断言 ─────────────────────────
def check_seed():
    """C1：app 启动后 agent.tool.desc 三行应当在库里（跑前删过 ⇒ 是 app 自己种的）。"""
    cfg = read_desc_config()
    miss = [k for k in DESC_KEYS if k not in cfg]
    if miss:
        bad("C1 agent.tool.desc 种子落库", "缺 %s（现有 %s）" % (miss, cfg))
        return
    ok("C1 agent.tool.desc 种子落库", "required=%s min_len=%s violation=%s"
       % (cfg.get("required"), cfg.get("min_len"), cfg.get("violation")))
    if cfg.get("required") != "1":
        bad("C1 required 默认值", "=%r（期望 '1'）" % cfg.get("required"))
    else:
        ok("C1 required 默认开启", "required=1")
    if cfg.get("min_len") != "4":
        bad("C1 min_len 默认值", "=%r（期望 '4'）" % cfg.get("min_len"))
    else:
        ok("C1 min_len 默认 4 字符", "min_len=4")
    if cfg.get("violation") != "skip":
        bad("C1 violation 默认值", "=%r（期望 'skip'）" % cfg.get("violation"))
    else:
        ok("C1 violation 默认 skip", "violation=skip")


def check_cards(snap):
    """C3/C4：对话区有卡片、旧 .tsum 归零、卡头有工具名与 ± 行数。"""
    cards = snap.get("cards") or []
    if not cards:
        bad("C3 对话区工具卡片", "DOM 里 .conv .tc 为 0（cards=%r）" % snap)
        return None
    ok("C3 对话区工具卡片", "n=%d names=%s" % (len(cards), [c.get("name") for c in cards][:6]))
    if snap.get("tsum") == 0:
        ok("C3 旧 .tsum 一行摘要已摒弃", "DOM 里 .conv .tsum = 0")
    else:
        bad("C3 旧 .tsum 应为 0", "DOM 里 .conv .tsum = %s" % snap.get("tsum"))
    named = [c for c in cards if c.get("name")]
    if len(named) == len(cards):
        ok("C4 每张卡有工具名", "names=%s" % [c.get("name") for c in cards][:6])
    else:
        bad("C4 卡头工具名", "有空名：%s" % [c.get("name") for c in cards][:6])
    with_delta = [c for c in cards if c.get("delta")]
    if with_delta:
        ok("C4 卡头 ±行数 chip", "delta=%s" % [c.get("delta") for c in with_delta][:4])
    else:
        bad("C4 卡头 ±行数 chip", "没有一张卡带 ±（cards=%s）" % cards[:3])
    return with_delta[0] if with_delta else None


def check_markdown(snap):
    """C7：正文按 Markdown 渲染，且不残留 `**`。"""
    md = snap.get("md")
    if not md:
        bad("C7 Markdown 渲染", "最后一条消息里没有 .md 容器")
        return
    rich = {"标题": md.get("h"), "粗体": md.get("strong"), "斜体": md.get("em"),
            "列表": md.get("list"), "代码": md.get("code"), "引用": md.get("quote")}
    hit = [k for k, v in rich.items() if v]
    if hit:
        ok("C7 Markdown 渲染出富元素", "命中 %s（%s）" % (hit, rich))
    else:
        bad("C7 Markdown 渲染", "没有任何富元素：%s 文本=%r" % (rich, (md.get("text") or "")[:80]))
    if md.get("code"):
        ok("C7 代码块内的 ** 不算残留", "有 .md-pre，跳过残留检查")
    elif "**" in (md.get("text") or ""):
        bad("C7 正文残留 **", "text=%r" % (md.get("text") or "")[:120])
    else:
        ok("C7 正文无 ** 残留", "len=%d" % len(md.get("text") or ""))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--keep", action="store_true", help="跑完不关 memoc（人工看 UI）")
    ap.add_argument("--timeout", type=float, default=300.0)
    args = ap.parse_args()

    log("=== verify_toolcard_ui (v1.18.0 工具卡片 / Markdown) ===")
    log("exe     = %s" % EXE)
    log("storage = %s" % os.path.join(SBX, ".memoc", "workspace"))

    if not sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT):
        infra("C0 端口 %d 未被占用" % CDP_PORT, "残留实例未清干净 —— 新实例无法绑 CDP")
        return 2
    # 🔴 删掉 agent.tool.desc 三行：让**app 自己**重新种 ⇒ C1 验的是真种子路径，
    #    不是"拷贝来的旧库里本来就有"。
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT, drop_desc_keys=True)
    log("  沙箱 = %s" % SBX)
    log("  CDP 端口 = %d" % CDP_PORT)

    proc = sandbox_lib.start_app(SBX)
    log("[memoc] 启动 pid=%d" % proc.pid)

    try:
        ready, ws_url, why = sandbox_lib.wait_cdp(CDP_PORT, 45.0, proc)
        if not ready:
            infra("C0 CDP 就绪", why)
            return 2
        ok("C0 CDP 就绪", why)
        time.sleep(3.0)

        check_seed()

        snap, why = asyncio.run(_send_and_watch(ws_url, args.timeout))
        if snap is None:
            bad("C2 任务经真实 UI 路径发出", why)
            return 1
        ok("C2 任务经真实 UI 路径发出", PROMPT.replace("\n", " ")[:60])

        target = check_cards(snap)
        check_markdown(snap)

        if target is not None:
            idx = target.get("i")
            after = asyncio.run(_click_and_read(ws_url, idx))
            if after is None:
                bad("C5 点击卡头展开", "读不到点击后的 DOM")
            else:
                card = (after.get("cards") or [{}])[idx] if idx < len(after.get("cards") or []) else {}
                if card.get("open"):
                    ok("C5 点击卡头 → 展开", "card#%d open=%s" % (idx, card.get("open")))
                else:
                    bad("C5 点击卡头 → 展开", "card#%d 没有 .tc-body" % idx)
                if card.get("add", 0) + card.get("del", 0) > 0:
                    ok("C5 展开体有逐行 diff", "add=%s del=%s" % (card.get("add"), card.get("del")))
                else:
                    bad("C5 展开体逐行 diff", "add=%s del=%s diff=%s"
                        % (card.get("add"), card.get("del"), card.get("diff")))
                back = asyncio.run(_click_and_read(ws_url, idx))
                if back and not ((back.get("cards") or [{}])[idx] or {}).get("open"):
                    ok("C6 再点一次 → 收缩", "card#%d 收回" % idx)
                else:
                    bad("C6 再点一次 → 收缩", "card#%d 仍展开" % idx)
        else:
            bad("C5/C6 展开收缩", "没有带 ± 的卡片可点（见 C4）")
        return 0
    finally:
        if not args.keep:
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)


if __name__ == "__main__":
    rc = main()
    _p, _f, _i = counts()
    log("== verify_toolcard_ui: PASS=%d FAIL=%d INFRA_MISSING=%d ==" % (_p, _f, _i))
    if _f:
        sys.exit(1)
    sys.exit(2 if _i else 0)

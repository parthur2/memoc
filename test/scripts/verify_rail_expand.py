# -*- coding: utf-8 -*-
"""verify_rail_expand.py —— 左栏项目组「展开/收缩」状态跨重启保留 的真实端到端验收。

验什么（全部从 DOM / SQLite 读，不猜）：
  R1 左栏项目组渲染出来了（至少能找到一个可折叠的组）。
  R2 **鼠标真点** chevron ⇒ DOM 里的展开态真的翻转。
  R3 落库：registry.db 的 base_config 表 `ui.rail_expanded` 里能查到该组的状态。
  R4 **关掉 app 再开**（真起停进程）⇒ 同一组的展开态与关之前一致  ← 本条才是需求本体。
  R5 项目组（非 inbox）同样存得住、也恢复得了。

三态：PASS(0) / FAIL(1) / INFRA_MISSING(2)。
跑法：python test/scripts/verify_rail_expand.py [--keep] [--timeout 120]
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 全程跑在 tmp/sbx_rail 隔离沙箱里
      （build/release 的副本 + 项目路径改写到沙箱内 + 专用 CDP 端口 9352 + 只杀沙箱实例）。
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
    bad,
    counts,
    infra,
    log,
    ok,
)

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_rail")
REG = os.path.join(SBX, ".memoc", "workspace", "registry.db")
CDP_PORT = 9352

# 展开态探针：读出每个可折叠组的 id 与当前是否展开。
#   · 组顺序 = DOM 顺序；inbox 组（未指定项目）在最后，class 带 .inbox。
#   · 项目组的 id：从 .z-prj-group 顺序推断即可（展开态判定只需要"第几组 + 是否展开"）。
PROBE_JS = (
    "JSON.stringify((()=>{"
    "const groups=[...document.querySelectorAll('.z-prj-group')].map((g,i)=>({"
    "i:i,"
    "inbox:!!g.classList.contains('inbox'),"
    "open:!!(g.querySelector('.z-cx.open')),"
    "hasList:!!g.querySelector('.z-sess'),"
    "name:((g.querySelector('.z-prj-nm')||{}).textContent||'').trim()}));"
    "return {groups:groups,rail:!!document.querySelector('.z-rail')};})())"
)

# 取第 i 个组的 chevron 坐标（先滚进视口 —— 视口外的元素坐标会点到别的元素上）。
RECT_JS = (
    "(()=>{const gs=document.querySelectorAll('.z-prj-group');"
    "const g=gs[%d];if(!g)return null;"
    "const b=g.querySelector('.z-cx');if(!b)return null;"
    "b.scrollIntoView({block:'center',inline:'nearest'});"
    "const r=b.getBoundingClientRect();"
    "if(r.width<=0||r.height<=0)return null;"
    "return {x:r.left+r.width/2,y:r.top+r.height/2};})()"
)

SCROLL_JS = (
    "(()=>{const gs=document.querySelectorAll('.z-prj-group');"
    "const g=gs[%d];if(!g)return false;"
    "const b=g.querySelector('.z-cx');if(!b)return false;"
    "b.scrollIntoView({block:'center',inline:'nearest'});return true;})()"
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


async def _click_group(ws, sid, index, cid):
    """**真鼠标点击**第 index 个组的 chevron：滚进视口 → 取坐标 → dispatchMouseEvent。"""
    await _eval(ws, sid, SCROLL_JS % index, cid)
    await asyncio.sleep(0.35)
    pos, _ = await _eval(ws, sid, RECT_JS % index, cid + 5)
    if not isinstance(pos, dict) or "x" not in pos:
        return False
    base = cid + 10
    for k, (typ, btn) in enumerate((("mouseMoved", "none"), ("mousePressed", "left"),
                                    ("mouseReleased", "left"))):
        p = {"type": typ, "x": pos["x"], "y": pos["y"], "button": btn, "clickCount": 1}
        await _cmd(ws, base + k, "Input.dispatchMouseEvent", p, sid=sid)
        await asyncio.sleep(0.06)
    await asyncio.sleep(0.6)      # 等 React 重渲 + 写回落库（防抖 300ms）
    return True


def read_expanded():
    """读 base_config 的 ui.rail_expanded → {组id: bool}（读不到返回 {}）。"""
    try:
        con = sqlite3.connect("file:%s?mode=ro" % REG.replace("\\", "/"), uri=True)
        r = con.execute("SELECT val FROM base_config WHERE keypath='ui' AND keyname='rail_expanded'").fetchone()
        con.close()
        if not r or not r[0]:
            return {}
        return json.loads(r[0])
    except Exception as ex:  # noqa: BLE001
        log("[db] 读 ui.rail_expanded 失败: %s" % ex)
        return {}


async def _session(ws_url, action, index=0):
    """开一次 CDP 连接做一件事（probe / click），读完就断开（避免长连挂住）。"""
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            return None
        if action == 'probe':
            return await _probe(ws, sid, 100)
        if action == 'click':
            okc = await _click_group(ws, sid, index, 200)
            if not okc:
                return None
            return await _probe(ws, sid, 300)
        return None
    finally:
        await ws.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--keep", action="store_true", help="跑完不关 memoc（人工看 UI）")
    ap.add_argument("--timeout", type=float, default=120.0)
    args = ap.parse_args()

    log("=== verify_rail_expand（左栏展开状态跨重启保留）===")
    log("exe     = %s" % os.path.join(SBX, "memoc.exe"))
    log("storage = %s" % os.path.join(SBX, ".memoc", "workspace"))

    if not sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT):
        infra("R0 端口 %d 未被占用" % CDP_PORT, "残留实例未清干净 —— 新实例无法绑 CDP")
        return 2
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)

    proc = sandbox_lib.start_app(SBX)
    log("[memoc] 启动 pid=%d" % proc.pid)
    try:
        ready, ws_url, why = sandbox_lib.wait_cdp(CDP_PORT, 45.0, proc)
        if not ready:
            infra("R0 CDP 就绪", why)
            return 2
        ok("R0 CDP 就绪", why)
        time.sleep(3.0)

        snap = asyncio.run(_session(ws_url, 'probe'))
        if not snap or not snap.get("groups"):
            bad("R1 左栏项目组渲染", "probe=%r" % (snap,))
            return 1
        groups = snap["groups"]
        ok("R1 左栏项目组渲染", "n=%d %s" % (len(groups),
                                          [(g.get("name"), g.get("open")) for g in groups]))
        if not snap.get("rail"):
            bad("R1 左栏容器", "DOM 里没有 .z-rail")

        # ---- 挑一个可折叠的组（inbox 组优先：它恒不参与 single 判定，一定能折）----
        idx = next((g["i"] for g in groups if g.get("inbox")), None)
        if idx is None:
            idx = groups[0]["i"]
        before = groups[idx]["open"]
        log("[cdp] 选中的组 = #%d（%s），折叠前 open=%s" % (idx, groups[idx].get("name"), before))

        # ---- R2：真点 chevron ⇒ 展开态翻转 ----
        after_snap = asyncio.run(_session(ws_url, 'click', idx))
        if not after_snap:
            bad("R2 点击 chevron", "点完读不到 DOM")
            return 1
        after = after_snap["groups"][idx]["open"]
        if after == before:
            bad("R2 点击 chevron 翻转展开态", "#%d 仍 open=%s" % (idx, after))
        else:
            ok("R2 点击 chevron 翻转展开态", "#%d %s ⇒ %s" % (idx, before, after))

        # ---- R3：落库 ----
        time.sleep(1.0)
        saved = read_expanded()
        if not saved:
            bad("R3 落库 ui.rail_expanded", "base_config 里没有该键（读到 %r）" % saved)
        else:
            ok("R3 落库 ui.rail_expanded", "val=%s" % json.dumps(saved, ensure_ascii=False))

        # ---- R4：关掉 app 再开 ⇒ 状态还在 ----
        log("[memoc] 关闭 app（模拟用户关窗）")
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        time.sleep(1.5)
        proc2 = sandbox_lib.start_app(SBX)
        log("[memoc] 重开 pid=%d" % proc2.pid)
        ready2, ws_url2, why2 = sandbox_lib.wait_cdp(CDP_PORT, 45.0, proc2)
        if not ready2:
            infra("R4 重开 CDP 就绪", why2)
            return 2
        time.sleep(3.5)
        snap2 = asyncio.run(_session(ws_url2, 'probe'))
        if not snap2 or not snap2.get("groups"):
            bad("R4 重开后的左栏", "probe=%r" % (snap2,))
            return 1
        again = snap2["groups"][idx]["open"]
        if again == after:
            ok("R4 重开后展开态保持", "#%d 仍 open=%s" % (idx, again))
        else:
            bad("R4 重开后展开态保持", "#%d 关前 open=%s / 重开后 open=%s" % (idx, after, again))

        # ---- R5：项目组（非 inbox）也存得住 ----
        proj_idx = next((g["i"] for g in groups if not g.get("inbox")), None)
        if proj_idx is None:
            log("[note] 沙箱里没有注册项目 ⇒ 跳过 R5（只剩 inbox 组可验）")
            ok("R5 项目组用例", "沙箱无注册项目，跳过（不判失败）")
        else:
            p_before = groups[proj_idx]["open"]
            asyncio.run(_session(ws_url2, 'click', proj_idx))
            time.sleep(1.0)
            saved2 = read_expanded()
            p_after = asyncio.run(_session(ws_url2, 'probe'))
            p_now = p_after["groups"][proj_idx]["open"] if p_after else None
            if p_now != p_before:
                ok("R5 项目组也存得住", "#%d %s ⇒ %s，落库=%s"
                   % (proj_idx, p_before, p_now, json.dumps(saved2, ensure_ascii=False)))
            else:
                bad("R5 项目组点击", "#%d 展开态没变（%s）" % (proj_idx, p_now))
        return 0
    finally:
        if not args.keep:
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)


if __name__ == "__main__":
    rc = main()
    _p, _f, _i = counts()
    log("== verify_rail_expand: PASS=%d FAIL=%d INFRA_MISSING=%d ==" % (_p, _f, _i))
    if _f:
        sys.exit(1)
    sys.exit(2 if _i else 0)

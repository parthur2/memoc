#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_projbrowser.py —— 「项目浏览」左右分区 + 三类预览 端到端（沙箱 + 真 CEF + 真鼠标）。

被测需求（用户 2026-10-21 第三轮澄清）：
  ① **项目浏览面板内部分左右区**：右侧区 220px（文件树），剩余区域给左侧；
  ② 左侧内容用 **pb-vh + pb-view** 两个区块填充；
  ③ 打开的是**代码**内容，或者浏览**图片**、**markdown 文档**等文件。

为什么要有这条（L2 静态契约查不出的部分）：
  L2 只查「代码里写没写」（webui/e2e/projbrowser.test.mjs），
  查不出「左右两区真的并排吗」「树真的在右边吗」「图片真的显示出来了吗」
  「markdown 真的被渲染成标题而不是一堆原文」⇒ 必须真起 app、真点、真量 DOM。

数据：把**真实** project.db 用 SQLite backup API 拷进沙箱（拿到带 project_id 的会话），
      再往沙箱项目目录里放三类样本文件（代码 / markdown / 图片）——
      真实项目目录**不写**（全程只动 tmp/sbx_* 沙箱）。

断言：
  P1 左右分区：.pb 下有 .pb-main（预览）+ .pb-tree（树），**树在右**（tree.x > main.x）
  P2 树列宽 = 220px
  P3 pb-vh / pb-view 都在 .pb-main 里（左侧两区块）
  P4 点代码文件 → .pb-view.pb-code + 有行号 + 正文是文件内容
  P5 点 markdown → .pb-view.pb-md + 真出标题元素（不是原文 ## 符号）
  P6 点图片 → .pb-view.pb-imgbox 里 <img> 真加载（naturalWidth > 0，不是坏图占位）
  P7 点目录 → 子层级真展开；再点子目录里的文件 → 预览跟着换
  P8 打开图片时**没有**代码视图残留（两类不混）
  P9 落库口径：pb-head 显示的项目根 = registry.db 里该项目的 path（数据源一致）

v1.33.0 新增 6 项需求（用户 2026-10-21 23:29）：
  P10 代码高亮：.pb-code-body 里真出 <code class="hljs"> + hljs-keyword 等类名（不是纯文本）
  P11 图片工具条：文件头右侧 .pb-tools 有 5 个按钮（放大/缩小/正旋/反旋/打开目录）+ 点放大真的变 125%
  P12 图片全屏：点图片 → .pb-full 出现；工具行在**屏幕中下方**且水平居中；全屏里也能缩放
  P13 markdown mermaid：```mermaid 围栏真渲染出 <svg>
  P14 文本文件可看：.txt 等非二进制文件能打开并显示内容（不看扩展名白名单）
  P15 二进制如实提示：含 NUL 的文件显示「不支持预览」（不假装读了）
  P16 搜索整个项目：搜**没展开过**的子目录里的文件也能命中（证明不是只搜已展开范围）
  P17 查看区字号：.pb-view 计算字号 >= 13.5px；写 ui.viewer_font_px 落 base_config（真落库口径）

前置：build/release 已构建（scripts\\build.ps1 -Config Release，含前端产物）。
用法：python test/scripts/verify_projbrowser.py
"""
import asyncio
import base64
import glob
import json
import os
import shutil
import sqlite3
import subprocess
import sys
import time
import urllib.request

# 🔴 Windows 控制台是 GBK(936) => 打印 =>/✓/✗ 这类符号会抛 UnicodeEncodeError，
#    脚本**在打印处崩溃**（断言全过也白搭，表现为"莫名其妙的红"）。
for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(errors="replace")
    except Exception:
        pass

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sandbox_lib  # noqa: E402
from pb_samples import (  # noqa: E402  （样本文件清单，见 pb_samples.py）
    CODE_NAME, MD_NAME, IMG_NAME, DIR_NAME, SUB_NAME, TXT_NAME, BIN_NAME,
    BAD_SVG_NAME, BAD_MD_NAME, ZOOM_IMG_NAME, DEEP_DIR, DEEP_NAME,
    CODE_TEXT, MD_TEXT, TXT_TEXT, BIN_BYTES, BAD_SVG_TEXT, BAD_MD_TEXT,
    SUB_TEXT, DEEP_TEXT, make_png,
)
import projbrowser_v133  # noqa: E402  （v1.33.0 六项需求的场景断言）
import projbrowser_v134  # noqa: E402  （v1.34.0 mermaid 自动兼容 / 拖动平移 / 滚轮缩放）

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_pb2")
REAL_WS = os.path.join(SRC, ".memoc", "workspace")
SHOTS = os.path.join(ROOT, "tmp", "pb")
CDP_PORT = 9378

FAILS = []
CHECKS = [0]


def check(name, ok, detail=""):
    CHECKS[0] += 1
    print("%s  %s%s" % ("PASS" if ok else "FAIL", name, ("  [" + detail + "]") if detail else ""))
    if not ok:
        FAILS.append(name)
    return ok


def log(msg):
    print("  " + msg)


def seed_project_files():
    """往沙箱里**每个**项目目录放样本文件（真实项目目录不碰）。返回放了几个。"""
    n = 0
    for d in sorted(glob.glob(os.path.join(SBX, "workspace", "*"))):
        if not os.path.isdir(d):
            continue
        try:
            with open(os.path.join(d, CODE_NAME), "w", encoding="utf-8") as f:
                f.write(CODE_TEXT)
            with open(os.path.join(d, MD_NAME), "w", encoding="utf-8") as f:
                f.write(MD_TEXT)
            with open(os.path.join(d, IMG_NAME), "wb") as f:
                f.write(make_png())
            with open(os.path.join(d, TXT_NAME), "w", encoding="utf-8") as f:
                f.write(TXT_TEXT)
            with open(os.path.join(d, BIN_NAME), "wb") as f:
                f.write(BIN_BYTES)
            with open(os.path.join(d, BAD_SVG_NAME), "w", encoding="utf-8") as f:
                f.write(BAD_SVG_TEXT)
            with open(os.path.join(d, BAD_MD_NAME), "w", encoding="utf-8") as f:
                f.write(BAD_MD_TEXT)
            with open(os.path.join(d, ZOOM_IMG_NAME), "wb") as f:
                f.write(make_png(900, 600))
            sub = os.path.join(d, DIR_NAME)
            os.makedirs(sub, exist_ok=True)
            with open(os.path.join(sub, SUB_NAME), "w", encoding="utf-8") as f:
                f.write(SUB_TEXT)
            # 永远不展开的深层目录 —— 搜它里面的文件才能证明「搜整个项目」
            deep = os.path.join(d, DEEP_DIR)
            os.makedirs(deep, exist_ok=True)
            with open(os.path.join(deep, DEEP_NAME), "w", encoding="utf-8") as f:
                f.write(DEEP_TEXT)
            n += 1
        except OSError as e:
            log("[seed] 跳过 %s: %s" % (d, e))
    return n


def expected_line_count():
    """代码预览的 .ln 行数期望值 = 真实文件按 \\n 切开的段数（JS 侧 split(/\\r?\\n/) 段数相同）。"""
    for d in sorted(glob.glob(os.path.join(SBX, "workspace", "*"))):
        p = os.path.join(d, CODE_NAME)
        if os.path.isfile(p):
            with open(p, "r", encoding="utf-8", newline="") as f:
                return len(f.read().split("\n"))
    return -1


def snapshot_project_dbs():
    """真实 project.db → 沙箱（backup API => 含 WAL 内容）。返回拷贝数量。"""
    n = 0
    for src in glob.glob(os.path.join(REAL_WS, "*", "*", "project.db")):
        rel = os.path.relpath(src, REAL_WS)
        dst = os.path.join(SBX, ".memoc", "workspace", rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        try:
            s = sqlite3.connect("file:%s?mode=ro" % src.replace("\\", "/"), uri=True)
            d = sqlite3.connect(dst)
            try:
                s.backup(d)
                n += 1
            finally:
                s.close()
                d.close()
        except sqlite3.Error as ex:
            log("[snapshot] 跳过 %s: %s" % (src, ex))
    return n


def registry_paths():
    """沙箱 registry.db 里 {项目名: 项目根路径}（数据源口径）。"""
    reg = os.path.join(SBX, ".memoc", "workspace", "registry.db")
    out = {}
    if not os.path.exists(reg):
        return out
    con = sqlite3.connect("file:%s?mode=ro" % reg.replace("\\", "/"), uri=True)
    try:
        for name, path in con.execute("SELECT display_name, path FROM projectlist"):
            out[name] = path
    except sqlite3.Error:
        pass
    finally:
        con.close()
    return out


# ---------------------------------------------------------------- Win32：把沙箱窗口拉宽
def sandbox_pids():
    """沙箱目录里跑着的 memoc.exe 进程 id 集合（只按路径前缀取，绝不碰用户真实实例）。"""
    ps = ("Get-CimInstance Win32_Process -Filter \"Name='memoc.exe'\" | "
          "Where-Object { $_.ExecutablePath -like '%s*' } | ForEach-Object { $_.ProcessId }")
    try:
        out = subprocess.run(["powershell", "-NoProfile", "-Command", ps % SBX],
                             capture_output=True, timeout=40)
        txt = out.stdout.decode("utf-8", errors="replace")
        return set(int(x) for x in txt.replace("\r", " ").split() if x.strip().isdigit())
    except Exception as e:
        log("[pid] 取沙箱进程失败: %s" % e)
        return set()


def resize_main_window(pids, w, h):
    """把**沙箱进程**的主窗口改成 w×h（只按 PID 定位，绝不碰用户真实实例）。"""
    import ctypes
    from ctypes import wintypes
    user32 = ctypes.windll.user32
    found = []

    @ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)
    def cb(hwnd, lparam):
        p = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(p))
        if p.value in pids and user32.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True

    user32.EnumWindows(cb, 0)
    for hwnd in found:
        user32.MoveWindow(hwnd, 60, 60, w, h, True)
    return len(found)


# ---------------------------------------------------------------- 页面表达式
# 🔴 页面表达式（要在页面里跑的 JS 片段）单独成文件 projbrowser_js.py ——
#    本文件已贴着 30KB 红线（30681 / 30720），再往里塞就得拆（拆分先例：projbrowser_v133/v134）。
from projbrowser_js import (  # noqa: E402
    JS_LAYOUT, JS_ROW_POS, JS_VIEW, JS_CLICK_BROWSER_TAB, JS_RAIL,
)


async def main():
    print("==== 项目浏览左右分区 + 三类预览 端到端（沙箱 + 真 CEF + 真鼠标）====")
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    n = snapshot_project_dbs()
    log("[snapshot] 真实库副本 %d 个" % n)
    k = seed_project_files()
    log("[seed] 样本文件写入项目目录 %d 个" % k)
    if not k:
        check("沙箱里有项目目录可放样本文件", False)
        return

    proc = sandbox_lib.start_app(SBX)
    try:
        host = None
        for _ in range(45):
            host, _ = sandbox_lib.probe_cdp(CDP_PORT)
            if host:
                break
            time.sleep(1)
        if not host:
            check("沙箱 app 启动 / CDP 就绪", False)
            return
        # 窗口拉宽（沙箱进程自己的窗口）：默认 900 宽会触发 <900 的 compact 档（辅助区被收起），
        # 而且辅助区自适应宽也会按窄窗收窄 ⇒ 预览列没地方站。
        # 🔴 必须等窗口**创建出来**再拉宽（start_app 返回时窗口还没建好）。
        pids = sandbox_pids() | {proc.pid}
        nwin = 0
        for _ in range(20):
            nwin = resize_main_window(pids, 1600, 950)
            if nwin:
                break
            time.sleep(1)
        log("[win] 沙箱进程 %s => 调整窗口 %d 个 (1600x950)" % (sorted(pids), nwin))
        await asyncio.sleep(2.0)
        data = json.loads(urllib.request.urlopen(
            "http://%s:%d/json/list" % (host, CDP_PORT), timeout=5).read())
        page = next(t for t in data
                    if t.get("type") == "page" and "devtools" not in (t.get("url") or ""))
        import websockets
        ws = await websockets.connect(page["webSocketDebuggerUrl"], max_size=64 * 1024 * 1024,
                                      ping_interval=None)
        try:
            await ws.send(json.dumps({"id": 1, "method": "Target.attachToTarget",
                                      "params": {"targetId": page["id"], "flatten": True}}))
            sid = None
            while True:
                msg = json.loads(await ws.recv())
                if msg.get("id") == 1:
                    sid = msg["result"]["sessionId"]
                    break
            seq = [10]

            async def call(method, params=None):
                seq[0] += 1
                await ws.send(json.dumps({"id": seq[0], "method": method, "params": params or {},
                                          "sessionId": sid}))
                deadline = time.time() + 20
                while time.time() < deadline:
                    # 🔴 recv 必须**带超时**：CDP 会话一旦失活（目标被替换 / 渲染进程重启），
                    #    服务端**不会再回任何消息** ⇒ 裸 await ws.recv() 会**永久阻塞**，
                    #    整个测试就挂在那儿（实测踩过：打开带缺陷的 mermaid 后会话失活 ⇒ 挂 13 分钟）。
                    try:
                        raw = await asyncio.wait_for(
                            ws.recv(), timeout=max(0.5, deadline - time.time()))
                    except asyncio.TimeoutError:
                        log("[cdp] %s 无响应（会话可能已失活）" % method)
                        return {}
                    msg = json.loads(raw)
                    if msg.get("id") == seq[0]:
                        if "error" in msg:
                            raise RuntimeError("%s 失败: %s" % (method, msg["error"]))
                        return msg.get("result", {})
                return {}

            async def ev(expr):
                r = await call("Runtime.evaluate",
                               {"expression": expr, "returnByValue": True, "awaitPromise": True})
                res = r.get("result", {})
                if "exceptionDetails" in r:
                    return "EXC: " + json.dumps(r["exceptionDetails"], ensure_ascii=False)[:200]
                return res.get("value")

            async def layout():
                raw = await ev(JS_LAYOUT)
                return json.loads(raw) if raw and raw.startswith("{") else {}

            async def view():
                raw = await ev(JS_VIEW)
                return json.loads(raw) if raw and raw.startswith("{") else {}

            async def click_at(x, y):
                for kind in ("mousePressed", "mouseReleased"):
                    await call("Input.dispatchMouseEvent",
                               {"type": kind, "x": x, "y": y, "button": "left", "clickCount": 1})
                await asyncio.sleep(0.25)

            async def wheel_on(selector, delta_y):
                """在 selector 命中的元素上派发一个**真的 DOM wheel 事件**（deltaY<0 = 上滚 = 放大）。

                🔴 为什么不用 CDP 的 `Input.dispatchMouseEvent {type:'mouseWheel'}`：
                   本机 CEF 下它**永远不回包** —— 实测在**没有** wheel 监听器的位置（树列）
                   同样无响应 ⇒ 与本项目代码无关，是环境限制；用它会把测试挂死。
                   ⇒ 改成在目标元素上合成 `WheelEvent`（bubbles + cancelable）：
                   走的是**产品同一条监听器**（同一个 addEventListener('wheel', ...)），
                   `preventDefault()` 同样生效（实测 defaultPrevented=true），
                   缩放同样生效（实测 100% → 125%）。
                """
                js = ("(()=>{const el=document.querySelector(%s);"
                      "if(!el)return 'no element';"
                      "const b=el.getBoundingClientRect();"
                      "const w=new WheelEvent('wheel',{deltaY:%d,bubbles:true,cancelable:true,"
                      "clientX:b.left+b.width/2, clientY:b.top+b.height/2});"
                      "el.dispatchEvent(w);return 'sent';})()"
                      % (json.dumps(selector), int(delta_y)))
                raw = await ev(js)
                await asyncio.sleep(0.45)
                return raw

            async def drag_at(x1, y1, x2, y2, steps=8):
                """真按下 → 逐段移动 → 松开（Pointer Events 的完整一条 ⇒ 会触发 pointerdown/move/up）。"""
                await call("Input.dispatchMouseEvent",
                           {"type": "mousePressed", "x": x1, "y": y1,
                            "button": "left", "buttons": 1, "clickCount": 1})
                for i in range(1, steps + 1):
                    await call("Input.dispatchMouseEvent",
                               {"type": "mouseMoved",
                                "x": x1 + (x2 - x1) * i / steps,
                                "y": y1 + (y2 - y1) * i / steps,
                                "button": "left", "buttons": 1})
                    await asyncio.sleep(0.05)
                await call("Input.dispatchMouseEvent",
                           {"type": "mouseReleased", "x": x2, "y": y2,
                            "button": "left", "buttons": 0, "clickCount": 1})
                await asyncio.sleep(0.4)

            async def click_row(name, timeout_s=15):
                """真鼠标点树里的某一行；返回是否点到。"""
                deadline = time.time() + timeout_s
                while time.time() < deadline:
                    pos = await ev(JS_ROW_POS % name)
                    if pos and pos.get("vis"):
                        await click_at(pos["x"], pos["y"])
                        return True
                    await asyncio.sleep(0.5)
                return False

            async def insert_text(text):
                """往当前聚焦的输入框里真打字（React 能收到 input 事件）。"""
                await call("Input.insertText", {"text": text})

            async def esc():
                """按 Esc（关全屏查看器）。"""
                for kind in ("keyDown", "keyUp"):
                    await call("Input.dispatchKeyEvent",
                               {"type": kind, "key": "Escape", "code": "Escape",
                                "windowsVirtualKeyCode": 27, "nativeVirtualKeyCode": 27})
                await asyncio.sleep(0.3)

            async def shot(name):
                try:
                    os.makedirs(SHOTS, exist_ok=True)
                    r = await call("Page.captureScreenshot", {"format": "png"})
                    data = r.get("data")
                    if not data:
                        return
                    p = os.path.join(SHOTS, name)
                    with open(p, "wb") as f:
                        f.write(base64.b64decode(data))
                    log("[shot] %s" % p)
                except Exception as e:
                    log("[shot] 失败 %s: %s" % (name, e))

            # CDP 原语包：交给场景模块（v1.33.0 / v1.34.0）用。
            ctx = {
                "ev": ev, "click_at": click_at, "click_row": click_row,
                "wheel_on": wheel_on, "drag_at": drag_at,
                "shot": shot, "check": check, "log": log,
                "view": view, "insert_text": insert_text, "esc": esc,
            }

            await asyncio.sleep(4)

            # ---- 找一个「带项目」的会话点开（辅助区取的是当前会话所属项目）----
            rows = []
            deadline = time.time() + 45
            while time.time() < deadline:
                rows = json.loads(await ev(JS_RAIL) or "[]")
                if rows:
                    break
                await asyncio.sleep(1.0)
            if not check("P0. 左栏有会话可点（真实库带 project_id）", bool(rows), "rows=%d" % len(rows)):
                return

            opened = False
            for r in rows[:10]:
                await click_at(r["x"], r["y"])
                await asyncio.sleep(2.0)
                # 🔴 v1.34.3：辅助区默认页签已改成「任务步骤」⇒ 本测试**不能**再依赖
                #    「项目浏览默认可见」，必须显式点页签（测试驱动界面，而不是依赖一个会变的默认值）。
                await ev(JS_CLICK_BROWSER_TAB)
                await asyncio.sleep(1.2)
                lay = await layout()
                if MD_NAME in (lay.get("rows") or []):
                    opened = True
                    break
            if not check("P0b. 点开带项目的会话 => 项目浏览里出现文件树", opened,
                         json.dumps((await layout()).get("rows") or [], ensure_ascii=False)):
                return

            # 🔴 等布局**稳定**再量：辅助区宽度是**随窗口自适应**的（useAuxWidth 的 onResize
            #    ⇒ 窗口拉宽后要等 WebView 收到 resize + React 重渲，预览列才会变宽）。
            #    之前是「拉宽后立刻量」⇒ 偶发量到拉宽前的窄值（实测 123 vs 323）⇒ 假红。
            deadline = time.time() + 15
            lay = await layout()
            while time.time() < deadline and (lay.get("main") or {}).get("w", 0) < 280:
                await asyncio.sleep(0.6)
                lay = await layout()
            diag = await ev("JSON.stringify({iw: window.innerWidth, "
                            "ls: (function(){try{return localStorage.getItem('memoc.aux.width.v2');}"
                            "catch(e){return 'ERR';}})(), "
                            "auxW: Math.round((document.querySelector('.aux')||{getBoundingClientRect:function(){return{width:0};}}).getBoundingClientRect().width)})")
            log("[auxdiag] %s" % diag)
            log("[layout] %s" % json.dumps(lay, ensure_ascii=False)[:400])

            # ---- P1/P2/P3：左右分区 ----
            check("P1. 面板内部分左右区（.pb-main + .pb-tree）",
                  lay.get("hasMain") and lay.get("hasTree"), json.dumps(lay.get("rows") or []))
            check("P1b. **树在右**、预览在左（tree.x > main.x）",
                  lay.get("tree") and lay.get("main")
                  and lay["tree"]["x"] > lay["main"]["x"],
                  "main.x=%s tree.x=%s" % ((lay.get("main") or {}).get("x"), (lay.get("tree") or {}).get("x")))
            check("P2. 右侧树列宽 = 220px", (lay.get("tree") or {}).get("w") == 220,
                  "w=%s" % (lay.get("tree") or {}).get("w"))
            check("P2b. 左侧预览列吃剩余宽度（>=280px）",
                  (lay.get("main") or {}).get("w", 0) >= 280, "w=%s" % (lay.get("main") or {}).get("w"))
            check("P3. pb-vh / pb-view 都在左侧 .pb-main 里",
                  lay.get("hasVh") and lay.get("hasView")
                  and "pb-main" in (lay.get("vhParent") or "")
                  and "pb-main" in (lay.get("viewParent") or ""),
                  "vh.parent=%s view.parent=%s" % (lay.get("vhParent"), lay.get("viewParent")))
            check("P3b. pb-vh / pb-view 都有高度（真撑开了，不是 0 高的空块）",
                  lay.get("vhH", 0) > 0 and lay.get("viewH", 0) > 0,
                  "vhH=%s viewH=%s" % (lay.get("vhH"), lay.get("viewH")))

            # ---- P9：落库口径（项目根来自 registry.db）----
            reg = registry_paths()
            head = (lay.get("head") or "").strip()
            check("P9. pb-head 的项目根 = registry.db 里该项目的 path（数据源一致）",
                  any(head == p for p in reg.values()),
                  "head=%s registry=%s" % (head, json.dumps(reg, ensure_ascii=False)))

            await shot("pb_split_tree.png")

            # ---- P4：代码 ----
            if check("P4a. 真鼠标点开代码文件", await click_row(CODE_NAME)):
                await asyncio.sleep(1.2)
                v = await view()
                check("P4b. 代码预览走 .pb-view.pb-code", "pb-code" in (v.get("cls") or ""),
                      "cls=%s" % v.get("cls"))
                # 行数期望值 = 真实文件按 \n 切开后的段数（JS 侧 split(/\r?\n/) 段数相同）
                want_lines = expected_line_count()
                check("P4c. 带行号（.ln 行数 = 文件行数）",
                      (v.get("lines") or 0) == want_lines,
                      "lines=%s want=%s" % (v.get("lines"), want_lines))
                check("P4d. 正文就是文件内容（不是空白/不是报错）",
                      "int main" in (v.get("text") or ""), (v.get("text") or "")[:80])
                await shot("pb_split_code.png")

            # ---- P5：markdown ----
            if check("P5a. 真鼠标点开 markdown 文件", await click_row(MD_NAME)):
                await asyncio.sleep(1.2)
                v = await view()
                check("P5b. markdown 走 .pb-view.pb-md", "pb-md" in (v.get("cls") or ""),
                      "cls=%s" % v.get("cls"))
                check("P5c. 真渲染出标题元素（不是原文 ## 符号）",
                      bool(v.get("mdH")) and "##" not in (v.get("text") or ""),
                      "mdH=%s text=%s" % (v.get("mdH"), (v.get("text") or "")[:60]))
                check("P5d. 列表也渲染出来了", (v.get("mdList") or 0) >= 2,
                      "li=%s" % v.get("mdList"))
                await shot("pb_split_md.png")

            # ---- P6：图片 ----
            if check("P6a. 真鼠标点开图片文件", await click_row(IMG_NAME)):
                await asyncio.sleep(2.0)
                v = await view()
                img = v.get("img") or {}
                check("P6b. 图片走 .pb-view.pb-imgbox + <img class=pb-img>",
                      "pb-imgbox" in (v.get("cls") or "") and bool(img),
                      "cls=%s img=%s" % (v.get("cls"), json.dumps(img, ensure_ascii=False)))
                check("P6c. 图片**真加载出来了**（naturalWidth > 0，不是坏图）",
                      (img.get("w") or 0) > 0,
                      "naturalWidth=%s naturalHeight=%s" % (img.get("w"), img.get("h")))
                check("P6d. 用的是 file:/// 绝对路径 URL",
                      (img.get("src") or "").startswith("file:///") and IMG_NAME in (img.get("src") or ""),
                      img.get("src"))
                check("P6e. 图片打开时**没有**代码视图残留（两类不混）",
                      (v.get("lines") or 0) == 0, "lines=%s" % v.get("lines"))
                await shot("pb_split_img.png")

            # ---- P7：目录展开 + 子目录里的文件 ----
            if check("P7a. 真鼠标点开目录（展开子层级）", await click_row(DIR_NAME)):
                await asyncio.sleep(1.5)
                lay2 = await layout()
                check("P7b. 子层级真展开（树里出现 src/main.py）",
                      SUB_NAME in (lay2.get("rows") or []),
                      json.dumps(lay2.get("rows") or [], ensure_ascii=False))
                if check("P7c. 点开子目录里的文件", await click_row(SUB_NAME)):
                    await asyncio.sleep(1.2)
                    v = await view()
                    check("P7d. 预览跟着换成子文件内容",
                          "sub module" in (v.get("text") or ""), (v.get("text") or "")[:60])
                    await shot("pb_split_sub.png")

            # ---- P10~P17：v1.33.0 六项需求（场景模块，自带开文件逻辑）----
            await projbrowser_v133.run_scenarios(ctx, {
                "code": CODE_NAME, "md": MD_NAME, "img": IMG_NAME,
                "txt": TXT_NAME, "bin": BIN_NAME, "bad_svg": BAD_SVG_NAME,
                "deep": DEEP_NAME, "deep_dir": DEEP_DIR,
            })

            # ---- P19~P23：v1.34.0 mermaid 自动兼容 / 拖动平移 / 滚轮缩放 ----
            await projbrowser_v134.run_scenarios(ctx, {
                "bad_md": BAD_MD_NAME, "zoom_img": ZOOM_IMG_NAME,
            })

        finally:
            await ws.close()
    finally:
        proc.terminate()
        await asyncio.sleep(2)
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)

    print("\n== verify_projbrowser: PASS %d / FAIL %d ==" % (CHECKS[0] - len(FAILS), len(FAILS)))
    if FAILS:
        print("失败项:")
        for f in FAILS:
            print("  - " + f)
    sys.exit(1 if FAILS else 0)


if __name__ == "__main__":
    asyncio.run(main())

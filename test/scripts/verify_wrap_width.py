# -*- coding: utf-8 -*-
"""verify_wrap_width.py —— 「对话历史正文列宽」的**真实渲染**闸门（L3，桌面端）。

验什么：
    对话区正文容器 `.conv .wrap` 的**最大宽 = 950px**，且底部输入框 `.cbox` **同宽**
    ⇒ 正文列与输入框左右对齐（宽度散在两个分片里，只改一边就会一宽一窄）。

为什么要有这条（静态 CSS 看不出来）：
    · `.wrap` 的 max-width 只是**上限** ⇒ 真正量到多少，取决于对话列有多宽
      （窗口宽 − 左栏 220 − 轨道 45 − 辅助区 560/收起为 0）⇒ 必须真渲染才量得到；
    · 「CSS 写了但交付目录没刷新」是本仓的老坑（L0-a 闸门管的是目录新鲜度，
      这里量的是**页面里真实生效的值**）。

怎么跑（不需 LLM）：
    沙箱副本（build/release，含当次 dist）+ CDP 真页面 + Win32 把窗口拉到 2000×1000
    ⇒ 对话列 1170px（辅助区开）/ 1735px（辅助区收）⇒ 两种场景下 `.wrap` 都应收敛到 950px。

🔴 三个踩坑（都来自本仓既有闸门的经验）：
    ① `el.click()` 在 CEF 里**不触发 React onClick** ⇒ 点东西必须走 CDP 真鼠标事件
       （Input.dispatchMouseEvent mousePressed + mouseReleased）；
    ② 窗口拉宽必须**等窗口创建出来**（start_app 返回时窗口还没建好）⇒ 重试若干次；
    ③ 沙箱里不止主程序一个进程（CEF 的 node.exe 子进程）⇒ 清理要按 EXE 名单一起杀，
       否则 node.exe 一直锁着沙箱目录 ⇒ 下一次 copytree 撞「目录已存在」。

用法：python test/scripts/verify_wrap_width.py   （退出码 = 失败项数；无真实库时 SKIP 退 0）
"""
import asyncio
import glob
import json
import os
import sqlite3
import subprocess
import sys
import time
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "test", "scripts"))
import sandbox_lib  # noqa: E402

for _stream in (sys.stdout, sys.stderr):          # 🔴 GBK 控制台：打印 ⇒/✓ 会不会崩
    try:
        _stream.reconfigure(errors="replace")
    except Exception:
        pass

SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_width")
REAL_WS = os.path.join(SRC, ".memoc", "workspace")
CDP_PORT = 9386
WIN_W, WIN_H = 2000, 1000
WRAP_MAX = 950          # 对话区正文列最大宽（用户要求）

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


def snapshot_project_dbs():
    """真实 project.db → 沙箱（backup API ⇒ 含 WAL 内容）。返回拷贝数量。"""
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
        user32.MoveWindow(hwnd, 40, 40, w, h, True)
    return len(found)


# 页面里量 .wrap / .cbox 的真实盒宽
JS_MEASURE = """(() => {
  const w = document.querySelector('.conv .wrap');
  const c = document.querySelector('.cbox');
  const conv = document.querySelector('.conv');
  const aux = document.querySelector('.aux');
  const rw = (el) => el ? Math.round(el.getBoundingClientRect().width * 100) / 100 : null;
  return JSON.stringify({
    winW: window.innerWidth,
    convW: rw(conv), auxW: rw(aux),
    hasWrap: !!w, hasCbox: !!c,
    wrapW: rw(w), wrapMax: w ? getComputedStyle(w).maxWidth : null,
    cboxW: rw(c), cboxMax: c ? getComputedStyle(c).maxWidth : null,
    msgs: document.querySelectorAll('.conv .msg[data-msg-key]').length
  });
})()"""

# 左栏会话行（点它 ⇒ 打开会话 ⇒ 对话区才有 .wrap）
JS_RAIL = """(() => {
  const out = [];
  document.querySelectorAll('.z-it').forEach((e) => {
    const r = e.getBoundingClientRect();
    out.push({x: r.left + r.width / 2, y: r.top + r.height / 2,
              title: e.getAttribute('title') || ''});
  });
  return JSON.stringify(out);
})()"""

# 顶栏「隐藏/显示辅助区」开关（title 含「辅助区」）
JS_AUXBTN = """(() => {
  const b = Array.from(document.querySelectorAll('button'))
    .find((e) => (e.getAttribute('title') || '').indexOf('辅助区') >= 0);
  if (!b) return JSON.stringify(null);
  const r = b.getBoundingClientRect();
  return JSON.stringify({x: r.left + r.width / 2, y: r.top + r.height / 2,
                         title: b.getAttribute('title') || ''});
})()"""


async def real_click(call, x, y):
    """真鼠标点击（el.click() 在 CEF 里不触发 React onClick ⇒ 必须走 CDP 事件）。"""
    for kind in ("mousePressed", "mouseReleased"):
        await call("Input.dispatchMouseEvent",
                   {"type": kind, "x": x, "y": y, "button": "left", "clickCount": 1})


async def main():
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    n = snapshot_project_dbs()
    log("[snapshot] 真实库 project.db 副本 %d 个" % n)
    if not n:
        log("真实库不存在或无 project.db => SKIP（不制造假红）")
        print("\n== verify_wrap_width：SKIP（无真实库） ==")
        return

    proc = sandbox_lib.start_app(SBX)
    host = None
    for _ in range(45):
        host, _ = sandbox_lib.probe_cdp(CDP_PORT)
        if host:
            break
        time.sleep(1)
    if not host:
        check("沙箱 app 启动 / CDP 就绪", False)
        return

    # 窗口拉宽（对话列要够宽，950px 的上限才吃得下；必须等窗口创建出来）
    pids = sandbox_pids() | {proc.pid}
    nwin = 0
    for _ in range(20):
        nwin = resize_main_window(pids, WIN_W, WIN_H)
        if nwin:
            break
        time.sleep(1)
    log("[win] 沙箱窗口调整 %d 个 (%dx%d)" % (nwin, WIN_W, WIN_H))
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
        n2 = [10]

        async def call(method, params=None):
            n2[0] += 1
            await ws.send(json.dumps({"id": n2[0], "method": method, "params": params or {},
                                      "sessionId": sid}))
            deadline = time.time() + 20
            while time.time() < deadline:
                msg = json.loads(await ws.recv())
                if msg.get("id") == n2[0]:
                    if "error" in msg:
                        raise RuntimeError("%s 失败: %s" % (method, msg["error"]))
                    return msg.get("result", {})
            return {}

        async def ev(expr):
            r = await call("Runtime.evaluate",
                           {"expression": expr, "returnByValue": True, "awaitPromise": True})
            res = r.get("result", {})
            if "exceptionDetails" in r:
                return "EXC: %s" % json.dumps(r["exceptionDetails"], ensure_ascii=False)[:200]
            return res.get("value")

        await asyncio.sleep(3)
        await sandbox_lib.make_page_visible(call)

        # 等对话区出现（冷启动可能停在首页 ⇒ 点左栏第一条会话）
        st = {}
        deadline = time.time() + 40
        while time.time() < deadline:
            st = json.loads(await ev(JS_MEASURE) or "{}")
            if st.get("hasWrap"):
                break
            rows = json.loads(await ev(JS_RAIL) or "[]")
            if rows:
                await real_click(call, rows[0]["x"], rows[0]["y"])
                log("[click] 左栏第 1 条会话：%s" % rows[0]["title"][:30])
                await asyncio.sleep(2.0)
            else:
                await asyncio.sleep(1.0)

        log("[measure] " + json.dumps(st, ensure_ascii=False))
        check("对话区已渲染（.wrap 在 DOM 里）", bool(st.get("hasWrap")))
        check("输入框 .cbox 在 DOM 里", bool(st.get("hasCbox")))
        check(".wrap 的 max-width = %dpx" % WRAP_MAX, st.get("wrapMax") == "%dpx" % WRAP_MAX,
              str(st.get("wrapMax")))
        check(".cbox 的 max-width = %dpx" % WRAP_MAX, st.get("cboxMax") == "%dpx" % WRAP_MAX,
              str(st.get("cboxMax")))
        conv_w = st.get("convW") or 0
        check("对话列宽度 > %dpx（否则量不到上限）" % WRAP_MAX, conv_w > WRAP_MAX,
              "conv=%.0f win=%s" % (conv_w, st.get("winW")))
        check("实际渲染宽 = %dpx（上限真的吃到了）" % WRAP_MAX,
              abs((st.get("wrapW") or 0) - WRAP_MAX) <= 1, "wrap=%.2f" % (st.get("wrapW") or 0))
        check("输入框与消息列同宽（左右对齐）",
              abs((st.get("cboxW") or 0) - (st.get("wrapW") or 0)) <= 1,
              "cbox=%.2f wrap=%.2f" % (st.get("cboxW") or 0, st.get("wrapW") or 0))

        # ---- 场景2：收起右侧辅助区 ⇒ 对话列再宽一截（上限仍应是 950px）----
        btn = json.loads(await ev(JS_AUXBTN) or "null")
        if not btn:
            log("[aux] 没找到辅助区开关（跳过场景2，不制造假红）")
            return
        await real_click(call, btn["x"], btn["y"])
        await asyncio.sleep(1.5)
        st2 = json.loads(await ev(JS_MEASURE) or "{}")
        log("[measure-aux-closed] " + json.dumps(st2, ensure_ascii=False))
        check("辅助区收起后 .wrap 仍 = %dpx" % WRAP_MAX,
              abs((st2.get("wrapW") or 0) - WRAP_MAX) <= 1,
              "wrap=%.2f conv=%.0f" % (st2.get("wrapW") or 0, st2.get("convW") or 0))
        check("辅助区收起后输入框仍与消息列同宽",
              abs((st2.get("cboxW") or 0) - (st2.get("wrapW") or 0)) <= 1,
              "cbox=%.2f wrap=%.2f" % (st2.get("cboxW") or 0, st2.get("wrapW") or 0))
    finally:
        await ws.close()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except Exception:
        import traceback
        traceback.print_exc()
        FAILS.append("脚本异常")
    finally:
        # 清理：先杀沙箱进程（含 CEF 的 node.exe 子进程）再删目录，否则目录被锁住删不掉
        sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        try:
            sandbox_lib.kill_sandbox(SBX)
        except Exception:
            pass
    print("\n== verify_wrap_width：PASS %d / FAIL %d ==" % (CHECKS[0] - len(FAILS), len(FAILS)))
    if FAILS:
        for f in FAILS:
            print("  - " + f)
    sys.exit(1 if FAILS else 0)

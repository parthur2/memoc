# -*- coding: utf-8 -*-
"""
test/scripts/gui_long_cdp.py —— 桌面端 E2E 的 CDP 客户端与页面求值片段。

从 verify_gui_long_task.py 拆出（单文件 30KB 红线）：
本模块只做「怎么跟页面说话」——CDP 连接、命令下发、页面内求值片段；
「验什么」仍在主脚本里。

用法：from gui_long_cdp import Cdp, launch_app, JS_PROBE, ...
"""
import asyncio
import json
import os
import subprocess
import time
import urllib.request

# ---------------- 页面求值片段 ----------------

JS_BOX = """(() => {
  const el = document.querySelector('textarea.cin');
  if (!el) return null;
  const r = el.getBoundingClientRect();
  return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) };
})()"""

JS_FOCUS = """(() => {
  const el = document.querySelector('textarea.cin');
  return !!el && document.activeElement === el;
})()"""

JS_VALUE = """(() => {
  const el = document.querySelector('textarea.cin');
  return el ? el.value : null;
})()"""

JS_SEND_BTN = """(() => {
  const b = document.querySelector('button.send');
  if (!b) return null;
  const r = b.getBoundingClientRect();
  return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
           title: b.getAttribute('title'), disabled: !!b.disabled };
})()"""

JS_MSGS = """(() => {
  const out = [];
  document.querySelectorAll('.conv .msg').forEach((m) => {
    const av = m.querySelector('.mav');
    const body = m.querySelector('.mb');
    // 🔴 正文容器是 **.md**（Markdown 渲染层），不是 .mb 的直接子 p。
    //    f6836ca（对话区 Markdown）之后段落变成 .mb > .md > p.md-p，
    //    老选择器 ':scope > p' 匹配不到任何东西 ⇒ 助手正文恒为空。
    //    新老两种结构都兼容：先取 .md 容器，没有再退回 ':scope > p'。
    let text = '';
    if (body) {
      const mds = Array.from(body.querySelectorAll('.md'));
      if (mds.length) {
        text = mds.map((e) => e.innerText || e.textContent || '')
                   .filter((t) => t.trim()).join('\\n');
      } else {
        text = Array.from(body.querySelectorAll(':scope > p'))
                    .map((p) => p.innerText || '').filter((t) => t.trim()).join('\\n');
      }
    }
    out.push({ role: av && av.classList.contains('u') ? 'user' : 'assistant',
               text });
  });
  return out;
})()"""

# 卡顿探针：一次 evaluate 读齐 4 个量（消息数 / 助手正文长度 / 工具摘要行数 / 节点数）
JS_PROBE = """(() => {
  const msgs = document.querySelectorAll('.conv .msg');
  let last = '';
  for (const m of msgs) {
    const av = m.querySelector('.mav');
    if (av && !av.classList.contains('u')) {
      const b = m.querySelector('.mb');
      if (b) last = b.innerText || '';
    }
  }
  return { n: msgs.length, len: last.length,
           tsum: document.querySelectorAll('.conv .tsum').length,
           nodes: document.querySelectorAll('*').length };
})()"""

# 变更页的文件头（.dh b = 文件路径）
JS_DIFF_FILES = """(() => {
  return Array.from(document.querySelectorAll('.dh b')).map((b) => b.textContent);
})()"""

# 切到「变更」页：找 TabBar 里文本为「变更」的按钮并回坐标（外层再真点）
JS_TAB_DIFF = """(() => {
  const bs = Array.from(document.querySelectorAll('.ae-tabs .tab'));
  const b = bs.find((x) => (x.textContent || '').replace(/\\s+/g, '').startsWith('变更'));
  if (!b) return null;
  const r = b.getBoundingClientRect();
  return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2) };
})()"""


# ---------------- 左栏(Rail)会话行 / 事件录制 ----------------

# 左栏(Rail)项目组的展开箭头 .z-cx：项目组默认**折叠**（expanded 初值空集），
# 会话行不渲染 ⇒ 要先真点箭头展开。返回每个箭头的坐标 + 是否已展开。
JS_CHEVRONS = """(() => {
    return Array.from(document.querySelectorAll('.z-cx')).map((b) => {
        const r = b.getBoundingClientRect();
        return { x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
                 open: b.classList.contains('open') };
    });
})()"""

# 左栏当前选中会话行的标题：行 class="z-it"（选中加 " on"），标题在 .z-it-nm
JS_RAIL_ACTIVE_TITLE = """(() => {
    const el = document.querySelector('.z-it.on .z-it-nm');
    return el ? (el.textContent || '').trim() : null;
})()"""

# 左栏全部会话行的标题（兜底比对：库里标题应出现在其中）
JS_RAIL_TITLES = """(() => {
    return Array.from(document.querySelectorAll('.z-it-nm')).map((e) => (e.textContent || '').trim());
})()"""

# 事件录制：包一层 window.onCppEvent，把收到的所有事件存进 window.__evs。
# 用途：验证后端**确实广播了** session_meta（区分「后端没发」与「前端没应用」）。
JS_RECORD_START = """(() => {
    if (window.__evs) return window.__evs.length;
    window.__evs = [];
    const old = window.onCppEvent;
    window.onCppEvent = (ev) => { try { window.__evs.push(ev); } catch (_) {} return old && old(ev); };
    return 0;
})()"""

JS_SESSION_META_EVENTS = """(() => (window.__evs || []).filter((e) => e && e.t === 'session_meta'))()"""


# ---------------- CDP 客户端 ----------------

class Cdp:
    """CDP 客户端：call 发命令等回包；后台读循环把非回包消息收进 events（console / 异常）。"""

    def __init__(self, ws):
        self.ws = ws
        self.seq = 0
        self.pending = {}
        self.events = []
        self._reader = asyncio.create_task(self._read_loop())

    async def _read_loop(self):
        try:
            async for raw in self.ws:
                msg = json.loads(raw)
                mid = msg.get("id")
                if mid is not None and mid in self.pending:
                    fut = self.pending.pop(mid)
                    if not fut.done():
                        fut.set_result(msg)
                else:
                    self.events.append(msg)
        except Exception:
            pass

    async def call(self, method, params=None, timeout=30):
        self.seq += 1
        fut = asyncio.get_running_loop().create_future()
        self.pending[self.seq] = fut
        await self.ws.send(json.dumps({"id": self.seq, "method": method,
                                       "params": params or {}}))
        try:
            msg = await asyncio.wait_for(fut, timeout=timeout)
        finally:
            self.pending.pop(self.seq, None)
        if "error" in msg:
            raise RuntimeError(f"{method} 失败: {msg['error']}")
        return msg.get("result", {})

    async def ev(self, expr, timeout=30):
        r = await self.call("Runtime.evaluate",
                            {"expression": expr, "returnByValue": True, "awaitPromise": True},
                            timeout=timeout)
        res = r.get("result", {})
        if res.get("subtype") == "error":
            raise RuntimeError(res.get("description") or "页面表达式异常")
        return res.get("value")


async def launch_app(exe, sbx, cdp_port):
    """起桌面端并连上 webview 的 page target；返回 (进程, Cdp 客户端)。"""
    import websockets
    env = dict(os.environ)
    env["PROC_SOFTWARE_RENDER"] = "1"   # 沙箱无 GPU：不设会反复崩 CEF GPU 子进程
    proc = subprocess.Popen([exe], cwd=sbx, env=env)
    host = None
    for _ in range(60):
        for h in ("127.0.0.1", "localhost", "::1"):
            try:
                urllib.request.urlopen(f"http://{h}:{cdp_port}/json/version", timeout=2).read()
                host = h
                break
            except Exception:
                pass
        if host:
            break
        time.sleep(1)
    if not host:
        proc.terminate()
        raise SystemExit("CDP 没起来")
    data = json.loads(urllib.request.urlopen(f"http://{host}:{cdp_port}/json/list", timeout=5).read())
    page = next(t for t in data if t.get("type") == "page" and "devtools" not in (t.get("url") or ""))
    if sbx.replace("\\", "/") not in (page.get("url") or "").replace("\\", "/"):
        proc.terminate()
        raise SystemExit(f"CDP 连到的不是沙箱实例: {page.get('url')}")
    ws = await websockets.connect(page["webSocketDebuggerUrl"], max_size=64 * 1024 * 1024,
                                  ping_interval=None)
    cdp = Cdp(ws)
    await cdp.call("Runtime.enable")     # 收集 console 错误 / 未捕获异常
    return proc, cdp

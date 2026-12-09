#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""wsb_native_lib.py —— 内置浏览器**真机验证**的公共层（Win32 窗口 / CDP / HTTP / JS 片段 / 沙箱）。

为什么要有它：
    verify_web_browser_native.py（原生窗口 + 静态服务器 + markdown 后端通道）与
    verify_web_browser_tabs.py（多网址 tab 生命周期 + 外链不逃出程序）共用同一套
    「起真 app ⇒ 找真 HWND ⇒ 调真桥命令 ⇒ 打真 HTTP」的底座 ⇒ 抽这一份，
    两个脚本各管自己的断言，**不复制底座**（AGENTS.md 三·2.1 禁止屎山）。

分层：
    常量（沙箱路径 / 端口 / 探针文件）
      ↓
    Win32 工具（主窗句柄 / CEF 子窗 / 顶层窗口 —— CDP 看不见原生子窗）
      ↓
    HTTP 工具（真打本地静态服务器）
      ↓
    JS 片段（在真页面里点启动器 / 敲地址栏 / 点 tab / 点链接）
      ↓
    CDP 辅助（桥命令 / 子 target attach / 带用户手势求值）
      ↓
    WebBrowserSandbox（沙箱上下文管理器：起 app ⇒ 等 CDP ⇒ attach ⇒ 找主窗）
"""
import asyncio
import ctypes
import json
import os
import subprocess
import sys
import time
import urllib.parse
import urllib.request
from ctypes import wintypes

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:  # noqa: BLE001
    pass

import sandbox_lib  # noqa: E402
from tasksteps_lib import _attach, _cmd, _eval, _recv_until, bad, infra, log, ok  # noqa: E402,F401

ROOT = sandbox_lib.repo_root()
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_webbrowser")
CDP_PORT = 9359

# 沙箱里放一个待服务的网页文件（静态端点要绝对路径）。
PROBE_HTML = "<html><body>memoc-webbrowser-probe</body></html>"
PROBE_NAME = "wb_probe.html"
# 带 target=_blank 链接的页 + 链接指向的目标页（都走本地静态服务器 ⇒ 离线可跑）。
LINK_NAME = "wb_link.html"
TARGET_NAME = "wb_target.html"
TARGET_HTML = "<html><body>memoc-webbrowser-popup-target</body></html>"
# 第 2 个外链的目标页（另一个文件 ⇒ 能证明「第 2 个外链确实加载了」）。
TARGET2_NAME = "wb_target2.html"
TARGET2_HTML = "<html><body>memoc-webbrowser-popup-target2</body></html>"
# 文件查看的数据源探针（read_text_file 读绝对路径 ⇒ 正文要一字不差）。
MD_PROBE_NAME = "wb_probe.md"
MD_PROBE_TEXT = "memoc-fileview-probe"


# --------------------------------------------------------------------------
# Win32：找主窗 / 列子窗（原生 browser 是主窗的子 HWND，CDP 看不见它）
# --------------------------------------------------------------------------
def _user32():
    u = ctypes.windll.user32
    u.GetWindowTextLengthW.argtypes = [wintypes.HWND]
    u.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    u.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    u.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    u.IsWindowVisible.argtypes = [wintypes.HWND]
    return u


def find_main_window():
    """主窗句柄（类名 ProcCefWnd —— 比按标题找更准，标题会带项目名后缀）。"""
    u = _user32()
    found = []

    def cb(hwnd, _lparam):
        buf = ctypes.create_unicode_buffer(256)
        u.GetClassNameW(hwnd, buf, 256)
        if buf.value == "ProcCefWnd":
            found.append(hwnd)
        return True

    u.EnumWindows(ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)(cb), 0)
    return found[0] if found else None


def child_windows(parent):
    """列主窗的所有子孙窗口 → [{hwnd, cls, x, y, w, h, visible}]。"""
    u = _user32()
    out = []
    WNDENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)

    def cb(hwnd, _lparam):
        rc = wintypes.RECT()
        u.GetWindowRect(hwnd, ctypes.byref(rc))
        cls = ctypes.create_unicode_buffer(256)
        u.GetClassNameW(hwnd, cls, 256)
        out.append({"hwnd": int(hwnd), "cls": cls.value,
                    "x": rc.left, "y": rc.top, "w": rc.right - rc.left, "h": rc.bottom - rc.top,
                    "visible": bool(u.IsWindowVisible(hwnd))})
        return True

    u.EnumChildWindows(parent, WNDENUMPROC(cb), 0)
    return out


def cef_child_windows(parent):
    """CEF 的 browser 子窗（类名 Chrome_WidgetWin_*）—— 主 browser 与内置 browser 都是它。"""
    return [c for c in child_windows(parent) if c["cls"].startswith("Chrome_WidgetWin_")]


def top_windows():
    """列所有**顶层**窗口 → {hwnd: {cls, visible}}。"""
    u = _user32()
    out = {}

    def cb(hwnd, _lparam):
        cls = ctypes.create_unicode_buffer(256)
        u.GetClassNameW(hwnd, cls, 256)
        out[int(hwnd)] = {"cls": cls.value, "visible": bool(u.IsWindowVisible(hwnd))}
        return True

    u.EnumWindows(ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)(cb), 0)
    return out


# --------------------------------------------------------------------------
# 静态服务器：真 HTTP 打过去
# --------------------------------------------------------------------------
def http_get(url, timeout=6.0):
    """GET 一个 URL ⇒ (状态码, 正文)；连不上返回 (None, '')。"""
    try:
        req = urllib.request.Request(url, method="GET")
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.getcode(), resp.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as e:
        return e.code, ""
    except Exception:  # noqa: BLE001
        return None, ""


def http_head(url, timeout=6.0):
    """HEAD 一个 URL ⇒ (状态码, Content-Length 头)。"""
    try:
        req = urllib.request.Request(url, method="HEAD")
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.getcode(), resp.headers.get("Content-Length", "")
    except urllib.error.HTTPError as e:
        return e.code, e.headers.get("Content-Length", "") if e.headers else ""
    except Exception:  # noqa: BLE001
        return None, ""


def static_url(port, token, path):
    """本地静态端点的 URL（路径 + 令牌都要转义）。"""
    return ("http://127.0.0.1:%d/static?path=%s&token=%s"
            % (port, urllib.parse.quote(path, safe=""), urllib.parse.quote(token, safe="")))


def sandbox_renderer_count(sbx_dir):
    """沙箱里 CEF **渲染进程**（--type=renderer）的个数；数不出来返回 -1。

    为什么要数它：一个**没人管的** CEF browser（主人已关、却没被 CloseBrowser）
    ⇒ 它的渲染进程会一直常驻 ⇒ 内存只涨不落 ⇒ 而它在界面上**完全看不出来**
    （原生窗口没建、CDP target 也没有）⇒ 只能靠数渲染进程看见它。
    """
    ps = ("Get-CimInstance Win32_Process | Where-Object { $_.ExecutablePath -like '%s*' -and "
          "$_.CommandLine -like '*--type=renderer*' } | ForEach-Object { $_.ProcessId }") % sbx_dir
    try:
        out = subprocess.run(["powershell", "-NoProfile", "-Command", ps],
                             stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=30)
        rows = [x for x in out.stdout.decode("utf-8", "replace").splitlines() if x.strip()]
        return len(rows)
    except Exception:  # noqa: BLE001
        return -1


# --------------------------------------------------------------------------
# 页面操作：点启动器 / 地址栏回车 / 页签
# --------------------------------------------------------------------------
OPEN_BROWSER_JS = r"""
(() => {
  const btn = document.querySelector('[aria-label="内置浏览器"]');
  if (!btn) return { ok: false, why: 'no launcher' };
  btn.click();
  return { ok: true };
})()
"""

SLOT_JS = r"""
(() => {
  const slot = document.querySelector('.wb-slot');
  const web = document.querySelector('.aux-web');
  if (!slot) return { ok: false, why: 'no .wb-slot', hasWeb: !!web };
  const r = slot.getBoundingClientRect();
  return {
    ok: true,
    hasWeb: !!web,
    x: r.left, y: r.top, w: r.width, h: r.height,
    dpr: window.devicePixelRatio || 1,
  };
})()
"""

TYPE_URL_JS = r"""
(() => {
  const inp = document.querySelector('.wb-addr');
  if (!inp) return { ok: false, why: 'no address input' };
  const setter = Object.getOwnPropertyDescriptor(window.HTMLInputElement.prototype, 'value').set;
  setter.call(inp, %s);
  inp.dispatchEvent(new Event('input', { bubbles: true }));
  inp.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', code: 'Enter', bubbles: true }));
  return { ok: true };
})()
"""

CLOSE_TAB_JS = r"""
(() => {
  const tab = document.querySelector('.aux-tab[data-aux="web"] .aux-tab-x');
  if (!tab) return { ok: false, why: 'no close button for web tab' };
  tab.click();
  return { ok: true };
})()
"""

TAB_GONE_JS = r"""
(() => {
  const t = document.querySelector('.aux-tab[data-aux="web"]');
  return { gone: !t, web: !!document.querySelector('.aux-web') };
})()
"""

NEW_TAB_JS = r"""
(() => {
  const btn = document.querySelector('.wb-tab-new');
  if (!btn) return { ok: false, why: 'no .wb-tab-new' };
  btn.click();
  return { ok: true };
})()
"""

TAB_COUNT_JS = r"""
(() => ({
  tabs: document.querySelectorAll('.wb-tab').length,
  closes: document.querySelectorAll('.wb-tab .wb-tab-x').length,
}))()
"""

TAB_CLICK_JS = r"""
((idx) => {
  const t = document.querySelectorAll('.wb-tab')[idx];
  if (!t) return { ok: false, why: 'no tab ' + idx };
  t.querySelector('.wb-tab-m').click();
  return { ok: true };
})(%s)
"""

# 整页就是一个 target=_blank 链接（点哪儿都中）⇒ 真点它，看它去哪了。
CLICK_LINK_HTML = ("<html><body style=\"margin:0\">"
                   "<a id=\"lnk\" target=\"_blank\" href=\"%s\" "
                   "style=\"display:block;width:100vw;height:100vh\">MEMOC-LINK</a>"
                   "</body></html>")

CLICK_LINK_JS = r"""
(() => {
  const a = document.getElementById('lnk');
  if (!a) return { ok: false, why: 'no link' };
  a.click();
  return { ok: true, href: a.href };
})()
"""

# 关掉**最后一颗**网址 tab 的关闭钮（外链弹出来的那颗就在最后）。
CLOSE_LAST_TAB_JS = r"""
(() => {
  const tabs = document.querySelectorAll('.wb-tab');
  if (!tabs.length) return { ok: false, why: 'no tab' };
  const x = tabs[tabs.length - 1].querySelector('.wb-tab-x');
  if (!x) return { ok: false, why: 'no close button' };
  x.click();
  return { ok: true, n: tabs.length };
})()
"""

# 原页面是不是还活着（内容还在 + 链接元素还在）。
PAGE_ALIVE_JS = r"""
(() => ({
  hasLink: !!document.getElementById('lnk'),
  textLen: (document.body && document.body.innerText || '').trim().length,
  url: String(location.href || ''),
}))()
"""

# 往当前页面里插一个 target=_blank 链接（指向指定 URL）并点它。
INJECT_LINK_JS = r"""
((url) => {
  const a = document.createElement('a');
  a.id = 'memocLink2';
  a.target = '_blank';
  a.href = url;
  a.textContent = 'MEMOC2';
  a.style.cssText = 'position:fixed;left:10px;top:10px;z-index:99999';
  document.body.appendChild(a);
  a.click();
  return { ok: true };
})(%s)
"""


# --------------------------------------------------------------------------
# 桥命令：从真实页面里调 C++ 命令（装一个收集器，接 window.onCppResult）
# --------------------------------------------------------------------------
COLLECT_JS = r"""
(() => {
  if (!window.__wbCollect) {
    window.__wbCollect = [];
    const orig = window.onCppResult;
    window.onCppResult = function (payload) {
      try { window.__wbCollect.push(payload); } catch (e) { /* ignore */ }
      return orig && orig.apply(this, arguments);
    };
  }
  return true;
})()
"""

BRIDGE_JS = r"""
((cmd, argsJson, reqId) => {
  if (!window.cppBridge) return { ok: false, why: 'no cppBridge' };
  window.__wbCollect = window.__wbCollect || [];
  window.cppBridge(cmd, argsJson, '', String(reqId), '0');
  return { ok: true };
})(%s, %s, %s)
"""

TAKE_JS = r"""
(() => {
  const list = window.__wbCollect || [];
  const hit = list.find((x) => x && String(x.reqId) === String(window.__wbReqId));
  if (!hit) return null;
  window.__wbCollect = list.filter((x) => !(x && String(x.reqId) === String(window.__wbReqId)));
  return hit;
})()
"""


async def bridge_cmd(ws, sid, cmd, params, req_id, wait=6.0):
    """调一条 C++ 桥命令 ⇒ 回包 dict（超时返回 None）。"""
    await _eval(ws, sid, COLLECT_JS, 700)
    await _eval(ws, sid, "window.__wbReqId = %d" % req_id, 701)
    await _eval(ws, sid, BRIDGE_JS % (json.dumps(cmd), json.dumps(json.dumps(params)),
                                      json.dumps(req_id)), 702)
    deadline = time.time() + wait
    while time.time() < deadline:
        res, _err = await _eval(ws, sid, TAKE_JS, 703)
        if res:
            return res
        await asyncio.sleep(0.15)
    return None


async def find_page_target(ws, url_needle, cid):
    """按 URL 片段找 page target ⇒ target dict（找不到返回 None）。
    🔴 内置浏览器的 browser 也在同一个 CDP 端口下 ⇒ 能直接对它求值（不用猜窗口坐标）。"""
    await ws.send(json.dumps({"id": cid, "method": "Target.getTargets", "params": {}}))
    tg = await _recv_until(ws, cid)
    for t in (tg or {}).get("result", {}).get("targetInfos", []):
        if t.get("type") == "page" and url_needle in (t.get("url") or ""):
            return t
    return None


async def attach_page_target(ws, target_id, cid):
    """attach 到指定 target ⇒ sessionId（失败返回 None）。"""
    await ws.send(json.dumps({"id": cid, "method": "Target.attachToTarget",
                              "params": {"targetId": target_id, "flatten": True}}))
    att = await _recv_until(ws, cid)
    return (att or {}).get("result", {}).get("sessionId")


async def eval_child(ws, sid, expr, cid):
    """在子 target 上求值（带 userGesture ⇒ 弹窗不被拦截，等价于真人点了一下）。"""
    r = await _cmd(ws, cid, "Runtime.evaluate",
                   {"expression": expr, "returnByValue": True, "awaitPromise": True,
                    "userGesture": True}, sid=sid)
    res = (r or {}).get("result") or {}
    if res.get("exceptionDetails"):
        return None, res["exceptionDetails"].get("text")
    return (res.get("result") or {}).get("value"), None


# --------------------------------------------------------------------------
# 沙箱：起真 app ⇒ 等 CDP ⇒ attach ⇒ 找主窗（两个真机脚本共用这一段底座）
# --------------------------------------------------------------------------
class WebBrowserSandbox:
    """内置浏览器真机沙箱（异步上下文管理器）。

    用法：
        async with WebBrowserSandbox() as sb:
            await sb.ws ... / sb.sid / sb.main_hwnd / sb.baseline / sb.port / sb.token

    产出：
        ws         —— 已连上的 CDP websocket
        sid        —— 主页面 sessionId
        main_hwnd  —— 主窗句柄（原生子窗的父）
        baseline   —— 启动时已有的 CEF 子窗句柄集合（用来只数「新长出来」的）
        port/token —— 本地静态服务器的端口与令牌（拿不到就是 0/空串）
    """

    def __init__(self, extra_files=(), sbx_dir=SBX, cdp_port=CDP_PORT):
        self.extra_files = tuple(extra_files)
        self.sbx = sbx_dir
        self.cdp = cdp_port
        self.proc = None
        self.ws = None
        self.sid = None
        self.main_hwnd = None
        self.baseline = set()
        self.port = 0
        self.token = ""
        self._ready = False

    def _write_probes(self):
        """把探针文件写进沙箱（静态端点要绝对路径 ⇒ 必须落在沙箱里）。"""
        files = [(PROBE_NAME, PROBE_HTML)] + list(self.extra_files)
        for name, content in files:
            with open(os.path.join(self.sbx, name), "w", encoding="utf-8") as fh:
                fh.write(content)

    async def __aenter__(self):
        try:
            return await self._setup()
        except InfraMissing:
            # 🔴 __aenter__ 抛错 ⇒ __aexit__ **不会**被调用 ⇒ 必须自己收尾，
            #    否则 app 进程活着 + CDP 端口被占 ⇒ 下一轮直接「端口未占用」假红。
            await self._cleanup()
            raise

    async def _setup(self):
        if not os.path.exists(os.path.join(SRC, "memoc.exe")):
            infra("前置：build/release/memoc.exe 存在", "先跑 scripts/build.ps1 -Config Release")
            raise InfraMissing()
        if not os.path.exists(os.path.join(SRC, "dist", "index.html")):
            infra("前置：build/release/dist/index.html 存在", "前端产物没部署到交付目录")
            raise InfraMissing()
        if not sandbox_lib.kill_sandbox_procs(self.sbx, self.cdp):
            infra("R0 端口 %d 未被占用" % self.cdp, "残留实例未清干净 —— 新实例无法绑 CDP")
            raise InfraMissing()

        sandbox_lib.make_sandbox(SRC, self.sbx, self.cdp)
        self._write_probes()
        self.proc = sandbox_lib.start_app(self.sbx)
        ready, ws_url, why = sandbox_lib.wait_cdp(self.cdp, 60.0, self.proc)
        if not ready:
            infra("R0 CDP 就绪", why)
            raise InfraMissing()
        ok("R0 CDP 就绪", why)
        sandbox_lib.resize_app_window("memoc", 1280, 820)
        time.sleep(1.2)

        self.main_hwnd = find_main_window()
        if not self.main_hwnd:
            infra("R0 主窗句柄", "找不到 ProcCefWnd 主窗口")
            raise InfraMissing()
        ok("R0 主窗句柄", "hwnd=%d" % self.main_hwnd)
        self.baseline = {c["hwnd"] for c in cef_child_windows(self.main_hwnd)}

        import websockets
        self.ws = await websockets.connect(ws_url, max_size=40 * 1024 * 1024,
                                            ping_interval=None)
        self.sid = await _attach(self.ws)
        if not self.sid:
            bad("R0 附加到页面", "CDP attach 失败")
            raise InfraMissing()
        for i, (method, params) in enumerate([("Runtime.enable", {}), ("Page.enable", {})]):
            await _cmd(self.ws, 800 + i, method, params, sid=self.sid)

        info = await bridge_cmd(self.ws, self.sid, "event_server_info", {}, 9001)
        self.port = int((info or {}).get("port") or 0)
        self.token = str((info or {}).get("ws_token") or "")
        self._ready = True
        return self

    async def _cleanup(self):
        """收尾：关 CDP、停 app、杀沙箱进程（异常路径与正常路径都要走这里）。"""
        if self.ws is not None:
            try:
                await self.ws.close()
            except Exception:  # noqa: BLE001
                pass
            self.ws = None
        if self.proc is not None:
            try:
                self.proc.terminate()
            except Exception:  # noqa: BLE001
                pass
            self.proc = None
            time.sleep(1.5)
        sandbox_lib.kill_sandbox_procs(self.sbx, self.cdp)

    async def __aexit__(self, exc_type, exc, tb):
        await self._cleanup()
        return False


class InfraMissing(Exception):
    """前置条件不满足（⇒ 退出码 2，区别于断言失败的 1）。"""

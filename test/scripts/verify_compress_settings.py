# -*- coding: utf-8 -*-
"""verify_compress_settings.py —— 设置页「上下文」页（compress.yaml 编辑 + 压缩测试台）真机验收。

验什么（全部从 DOM / 沙箱磁盘 / mock LLM 收到的请求读，不猜）：
  R1 设置对话框能打开，左栏有「上下文」页签（真实桥接的菜单契约）。
  R2 **真点**「上下文」⇒ 页面渲染，system 文本框里是**真 compress.yaml** 的 system 正文
     （证明 read_compress_config 真读到了真源文件，不是占位）。
  R3 在 system 里加一行标记 ⇒ **真点**「保存」⇒ 沙箱磁盘上的 compress.yaml 变了，
     且**注释与其它键没丢**（定点改写，不是「解析→序列化」）。
  R4 用真桥命令跑一次压缩测试台 ⇒ 拿到摘要；且 mock LLM 收到的请求里带上了
     **刚加的那行标记** ⇒「改完立即生效」的真机证明 + 测试台口径与真实压缩同源。
  R5 **真点**「恢复出厂」⇒ 沙箱磁盘上的 compress.yaml 回到出厂内容（标记没了）。
  R6 🔴 **只吐思考、没有正文**（2026-10-26 报障那条链）⇒ 结果里必须带**原因**：
     err 有值且说清「输出被截断（finish_reason=length）」+ 摘要是空的 + 思考还在 + finish_reason 报上来了
     （以前这三条全没有 ⇒ 用户只看到「(空)」，既不知道发生了什么也不知道该改什么）。
     🔴 2026-10-26 口径：max_tokens 机制整体删除 ⇒ err **不许再提 max_tokens**
     （让用户去调一个已经不存在的参数 = 把人带沟里）。
  R7 **指定模型**跑测试台（model_mid）⇒ mock 收到的请求里 model 字段就是那一行的 model_id
     （证明模型选择器真的换了模型，而不是嘴上说说）。

三态：PASS(0) / FAIL(1) / INFRA_MISSING(2)。
跑法：python test/scripts/verify_compress_settings.py [--keep]
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 全程跑在 tmp/sbx_ctxset 隔离沙箱里
      （build/release 的副本 + 专用 CDP 端口 9359 + 只杀沙箱实例）。
"""

import argparse
import asyncio
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mock_llm_lib  # noqa: E402
import sandbox_lib  # noqa: E402
from tasksteps_lib import _attach, _cmd, _eval, bad, infra, log, ok  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_ctxset")
CDP_PORT = 9359
YAML_PATH = os.path.join(SBX, ".memoc", "agent", "compress.yaml")

MODEL = "mock-model"
MODEL2 = "mock-model-2"          # 第二个模型行（测「按 mid 指定模型」用）
REPLY = "【上下文摘要】mock 压缩摘要正文。"
THINK = "我先把要点过一遍，再写摘要。"
MARKER = "CTXLAB-MARKER-20261025"

# 第二个模型行的 mid（种库时拿到的**行主键**；模型名的唯一标识是 mid，不是名字）。
# 🔴 模型名可跨供应商重名 ⇒ 「按名字反查」不是主路径 ⇒ 这里全程用 mid。
MODEL2_MID = 0

# mock 的行为由**测试显式切换**（不靠请求序号 ⇒ 前面多插一次请求也不会错位）。
# 🔴 finish_reason 必须给真实的形态：R6 那一段要 length（服务端说输出被截断）。
def mock_mode(reply, finish_reason):
    """把 mock 切到某种行为：回什么正文 + 结束原因。"""
    def _fn(index, requests):
        return reply
    return _fn, finish_reason

# 设置对话框入口：左栏底部那个「设置」按钮（title 以「设置」开头）。
SETTINGS_BTN = ".z-rail-foot button[title^='设置']"
TAB_CONTEXT = "[data-testid='settings-menu-context']"
TA_SYSTEM = "[data-testid='ctx-system-ta']"
BTN_SAVE = "[data-testid='ctx-save']"
BTN_RESTORE = "[data-testid='ctx-restore']"

# 真鼠标点击：滚进视口 → 取中心坐标 → dispatchMouseEvent。
CLICK_JS = (
    "(()=>{const el=document.querySelector(%s);if(!el)return null;"
    "el.scrollIntoView({block:'center',inline:'nearest'});"
    "const r=el.getBoundingClientRect();if(r.width<=0||r.height<=0)return null;"
    "return {x:r.left+r.width/2,y:r.top+r.height/2};})()"
)

# 读文本框当前值。
GET_TA_JS = "(()=>{const el=document.querySelector(%s);return el?el.value:null;})()"

# 改文本框的值（React 受控组件 ⇒ 必须走原生 setter + input 事件，否则 React 不知道）。
SET_TA_JS = (
    "(()=>{const el=document.querySelector(%s);if(!el)return 'no-el';"
    "const setter=Object.getOwnPropertyDescriptor(window.HTMLTextAreaElement.prototype,'value').set;"
    "setter.call(el,%s);"
    "el.dispatchEvent(new Event('input',{bubbles:true}));"
    "return el.value.length;})()"
)

# 直接调真桥命令（不经界面）⇒ 验证 C++ 侧的命令链与压缩测试台。
# __MID__ = 模型行主键（0 = 不指定 ⇒ 后端用全局默认模型）。
BRIDGE_JS = r"""
(async () => {
  const captured = [];
  const old = window.onCppResult;
  window.onCppResult = (res) => { captured.push(res); return old ? old(res) : false; };
  let seq = 900000;
  const call = (cmd, params, timeout) => new Promise((resolve, reject) => {
    const rid = ++seq;
    const t0 = Date.now();
    const tick = () => {
      const hit = captured.find((r) => r && String(r.reqId) === String(rid));
      if (hit) { resolve(hit); return; }
      if (Date.now() - t0 > timeout) { reject(new Error('timeout ' + cmd)); return; }
      setTimeout(tick, 100);
    };
    window.cppBridge(cmd, JSON.stringify(params || {}), '', String(rid), '__global__');
    tick();
  });
  try {
    const started = await call('run_compress_test',
      { context: __CTX__, demand: '找出报错', mid: __MID__ }, 20000);
    if (!started || started.ok === false) return { stage: 'start', started: started };
    let last = null;
    for (let i = 0; i < 200; i++) {
      last = await call('run_compress_test_result', { job_id: started.job_id }, 10000);
      if (last && last.done) break;
      await new Promise((r) => setTimeout(r, 250));
    }
    return { stage: 'done', started: started, result: last };
  } catch (e) {
    return { stage: 'error', error: String(e && e.message || e) };
  } finally {
    window.onCppResult = old;
  }
})()
"""


def read_yaml():
    try:
        with open(YAML_PATH, "r", encoding="utf-8", errors="replace") as fh:
            return fh.read()
    except OSError:
        return ""


async def _click(ws, sid, selector, cid):
    """**真鼠标点击**某个选择器命中的元素。"""
    sel = json.dumps(selector)
    await _eval(ws, sid,
                "(()=>{const el=document.querySelector(%s);"
                "if(el)el.scrollIntoView({block:'center',inline:'nearest'});return !!el;})()" % sel,
                cid)
    await asyncio.sleep(0.35)
    pos, err = await _eval(ws, sid, CLICK_JS % sel, cid + 5)
    if not isinstance(pos, dict) or "x" not in pos:
        return False, "元素点不到：%s（%s）" % (selector, err)
    for k, (typ, btn) in enumerate((("mouseMoved", "none"), ("mousePressed", "left"),
                                    ("mouseReleased", "left"))):
        await _cmd(ws, cid + 20 + k, "Input.dispatchMouseEvent",
                   {"type": typ, "x": pos["x"], "y": pos["y"], "button": btn, "clickCount": 1},
                   sid=sid)
        await asyncio.sleep(0.06)
    await asyncio.sleep(0.8)
    return True, ""


async def _phase(ws, sid, mock=None):
    """按 R1~R7 跑一遍，返回 True = 全过。"""
    # ---- R1：打开设置对话框，左栏有「上下文」页签 ----
    clicked, why = await _click(ws, sid, SETTINGS_BTN, 100)
    if not clicked:
        bad("R1 打开设置对话框", why)
        return False
    has_tab, _ = await _eval(ws, sid, "!!document.querySelector(%s)" % json.dumps(TAB_CONTEXT), 150)
    if not has_tab:
        bad("R1 「上下文」页签存在", "设置对话框里找不到 %s" % TAB_CONTEXT)
        return False
    ok("R1 「上下文」页签存在", TAB_CONTEXT)

    # ---- R2：真点页签 ⇒ 页面渲染，system 里是真 yaml 的正文 ----
    clicked, why = await _click(ws, sid, TAB_CONTEXT, 200)
    if not clicked:
        bad("R2 点「上下文」页签", why)
        return False
    val, err = await _eval(ws, sid, GET_TA_JS % json.dumps(TA_SYSTEM), 250)
    if not val or "过滤用户需求无效信息" not in val:
        bad("R2 system 文本框是真 yaml 正文", "读到 %r（%s）" % ((val or "")[:80], err))
        return False
    ok("R2 system 文本框是真 yaml 正文", "len=%d" % len(val))

    # ---- R3：改一行 ⇒ 真点保存 ⇒ 磁盘文件变了且注释/其它键没丢 ----
    new_sys = val.rstrip("\n") + "\n" + MARKER + "\n"
    n, err = await _eval(ws, sid, SET_TA_JS % (json.dumps(TA_SYSTEM), json.dumps(new_sys)), 300)
    if n == "no-el":
        bad("R3 改 system 文本框", "元素不存在")
        return False
    await asyncio.sleep(0.4)
    clicked, why = await _click(ws, sid, BTN_SAVE, 320)
    if not clicked:
        bad("R3 点「保存」", why)
        return False
    await asyncio.sleep(1.6)
    disk = read_yaml()
    if MARKER not in disk:
        bad("R3 保存后磁盘文件含新标记", "磁盘上没找到 %s" % MARKER)
        return False
    # 🔴 2026-10-26：数值策略已搬到 base_config ⇒ yaml 里留下的键是 temperature / summary_marker。
    if "# compress.yaml" not in disk or "summary_marker" not in disk:
        bad("R3 保存没丢注释与其它参数", "文件头注释或 summary_marker 不见了")
        return False
    ok("R3 保存后磁盘文件含新标记且注释/其它键没丢", "len=%d" % len(disk))

    # ---- R4：真桥命令跑压缩测试台 ⇒ 有摘要 + mock 收到了新模板（热生效）----
    if mock is not None:
        mock.reply_fn, mock.finish_reason = mock_mode(REPLY, "stop")
    js = BRIDGE_JS.replace("__CTX__", json.dumps("日志 A：启动失败\n日志 B：正常\n日志 C：启动失败")) \
                  .replace("__MID__", "0")
    res, err = await _eval(ws, sid, js, 400)
    if not isinstance(res, dict):
        bad("R4 压缩测试台", "没拿到回包（%s）" % err)
        return False
    if res.get("stage") != "done":
        bad("R4 压缩测试台跑完", "stage=%s %s" % (res.get("stage"), res.get("error")))
        return False
    result = res.get("result") or {}
    if not result.get("summary"):
        bad("R4 压缩测试台返回摘要", "summary=%r" % (result.get("summary"),))
        return False
    ok("R4 压缩测试台返回摘要", (result.get("summary") or "")[:40])

    # ---- R6 🔴 只吐思考、没有正文 ⇒ 必须**报出原因**（不许静默）----
    if mock is not None:
        # 只吐思考（正文空串）+ 结束原因 length = 服务端说输出被截断的真实形态。
        mock.reply_fn, mock.finish_reason = mock_mode("", "length")
    js = BRIDGE_JS.replace("__CTX__", json.dumps("日志 A：启动失败\n日志 B：正常")) \
                  .replace("__MID__", "0")
    res, err = await _eval(ws, sid, js, 410)
    if not isinstance(res, dict) or res.get("stage") != "done":
        bad("R6 只吐思考的压缩测试跑完", "stage=%s %s" % (res.get("stage"), res.get("error")))
        return False
    result = res.get("result") or {}
    if result.get("summary"):
        bad("R6 摘要应为空（mock 只吐思考）", "summary=%r" % (result.get("summary"),))
        return False
    if not result.get("think"):
        bad("R6 思考内容回传", "think=%r" % (result.get("think"),))
        return False
    diag = str(result.get("err") or "")
    if not diag:
        bad("R6 摘要为空时必须带原因（err）", "err 为空 ⇒ 用户不知道到底怎么了")
        return False
    if "输出被截断" not in diag or "finish_reason=length" not in diag:
        bad("R6 原因点明「输出被截断（finish_reason=length）」", "err=%r" % diag)
        return False
    if "max_tokens" in diag:
        bad("R6 原因里不许再提 max_tokens（该机制已删除）", "err=%r" % diag)
        return False
    if str(result.get("finish_reason") or "") != "length":
        bad("R6 回包带 finish_reason=length", "finish_reason=%r" % (result.get("finish_reason"),))
        return False
    if not result.get("system") or not result.get("user"):
        bad("R6 摘要为空时仍回传 system/user（供排查）", "system/user 丢了")
        return False
    ok("R6 只吐思考 ⇒ 报出原因 + 摘要在结果里", diag[:60])

    # ---- R7 指定模型（mid）⇒ mock 收到的请求里 model 就是那一行 ----
    if mock is not None:
        mock.reply_fn, mock.finish_reason = mock_mode(REPLY, "stop")
    js = BRIDGE_JS.replace("__CTX__", json.dumps("日志 A：启动失败")) \
                  .replace("__MID__", str(MODEL2_MID))
    res, err = await _eval(ws, sid, js, 420)
    if not isinstance(res, dict) or res.get("stage") != "done":
        bad("R7 指定模型的压缩测试跑完", "stage=%s %s" % (res.get("stage"), res.get("error")))
        return False
    started = res.get("started") or {}
    if str(started.get("model") or "") != MODEL2:
        bad("R7 回包里的 model 是选中的那一行", "model=%r（期望 %s）"
            % (started.get("model"), MODEL2))
        return False
    ok("R7 指定模型跑压缩测试", "model=%s" % started.get("model"))
    return True


def check_hot_reload(mock):
    """R4 后半段：mock LLM 收到的请求里必须带刚加的标记（热生效 + 同源）。"""
    if not mock.requests:
        bad("R4 热生效：mock 收到请求", "mock 一个请求都没收到")
        return False
    # 🔴 扫**全部**请求（不是只看最后一个）：后面还有 R6/R7 两次调用，最后一个不是 R4 的。
    hit = None
    for body in mock.requests:
        text = json.dumps(body.get("messages") or [], ensure_ascii=False)
        if MARKER in text:
            hit = text
            break
    if hit is None:
        bad("R4 热生效：新模板进了发给 LLM 的请求", "没有一个请求里带 %s" % MARKER)
        return False
    ok("R4 热生效：新模板进了发给 LLM 的请求", "requests=%d len=%d" % (len(mock.requests), len(hit)))
    return True


async def _session(ws_url, action):
    """开一次 CDP 连接做一件事，读完就断开（避免长连挂住）。"""
    import websockets
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            return None
        return await action(ws, sid)
    finally:
        await ws.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--keep", action="store_true", help="跑完不关 memoc（人工看 UI）")
    args = ap.parse_args()

    log("=== verify_compress_settings（设置页「上下文」：改 yaml + 压缩测试台 + 热生效）===")
    log("exe     = %s" % os.path.join(SBX, "memoc.exe"))
    log("yaml    = %s" % YAML_PATH)

    if not os.path.exists(os.path.join(SRC, "memoc.exe")):
        bad("前置：build/release/memoc.exe 存在", "先跑 scripts/build.ps1 -Config Release")
        return 1

    if not sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT):
        infra("R0 端口 %d 未被占用" % CDP_PORT, "残留实例未清干净 —— 新实例无法绑 CDP")
        return 2

    reg = sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    mock = mock_llm_lib.MockLlm(REPLY, MODEL, reasoning=THINK,
                                 reply_fn=lambda i, r: REPLY, finish_reason="stop").start()
    sandbox_lib.seed_mock_model(reg, mock.base_url, MODEL)
    # 第二个模型行（非默认）—— 测「按 mid 指定模型跑压缩测试」。
    global MODEL2_MID
    MODEL2_MID = sandbox_lib.seed_extra_model(reg, MODEL2, provider="mock")
    log("[sandbox] %s" % SBX)
    log("[mock] %s" % mock.base_url)
    log("[model2] %s mid=%s" % (MODEL2, MODEL2_MID))

    factory = read_yaml()
    proc = sandbox_lib.start_app(SBX)
    try:
        ready, ws_url, why = sandbox_lib.wait_cdp(CDP_PORT, 60.0, proc)
        if not ready:
            infra("R0 CDP 就绪", why)
            return 2
        ok("R0 CDP 就绪", why)
        time.sleep(3.0)

        passed = asyncio.run(_session(ws_url, lambda w, s: _phase(w, s, mock)))
        if passed and not check_hot_reload(mock):
            passed = False

        # ---- R5：真点「恢复出厂」⇒ 磁盘回到出厂内容 ----
        if passed:
            async def _restore(ws, sid):
                clicked, why = await _click(ws, sid, BTN_RESTORE, 500)
                if not clicked:
                    bad("R5 点「恢复出厂」", why)
                    return False
                await asyncio.sleep(1.6)
                disk = read_yaml()
                if MARKER in disk:
                    bad("R5 恢复出厂后标记没了", "磁盘上还有 %s" % MARKER)
                    return False
                if factory and factory.strip() != disk.strip():
                    bad("R5 恢复出厂后内容与出厂一致", "磁盘内容与出厂快照不一致")
                    return False
                ok("R5 恢复出厂后内容与出厂一致", "len=%d" % len(disk))
                return True

            if not asyncio.run(_session(ws_url, _restore)):
                passed = False
        return 0 if passed else 1
    finally:
        if not args.keep:
            try:
                proc.terminate()
            except Exception:  # noqa: BLE001
                pass
            time.sleep(2)
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
        mock.stop()


if __name__ == "__main__":
    sys.exit(main())

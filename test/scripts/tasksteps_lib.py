# -*- coding: utf-8 -*-
# tasksteps_lib.py —— tasksteps UI 验收的底座层：上报原语 + CDP 通道 + 协议解析（与 app 逐字节同口径）。
# 从 verify_tasksteps_ui.py 拆出（单文件 30KB 红线）；驱动在 verify_tasksteps_ui.py。

import asyncio
import json
import sys
import time
CANON = ("pending", "running", "ignored", "done", "failed")

# 🔴 Windows 控制台默认 GBK 代码页（CP936），**编码不了** U+2212(−) / U+2713(✓) 这类字符
#    ⇒ print 到 stdout 时抛 UnicodeEncodeError，整条闸门**假红**（本轮真踩过两次：
#    工具卡的 ± chip 文本里带 U+2212）。
#    这里把 stdout 的**错误处理**改成 replace：编码不了的字符打成 '?'，脚本不崩。
#    （不改编码本身：GBK 控制台下中文照样正常显示。）
try:
    sys.stdout.reconfigure(errors="replace")
    sys.stderr.reconfigure(errors="replace")
except Exception:  # noqa: BLE001 —— 老解释器没有 reconfigure 就跳过（不影响断言）
    pass

PASS = 0
FAIL = 0
INFRA = 0
def log(*a):
    print(*a, flush=True)


def ok(name, detail=""):
    global PASS
    PASS += 1
    log("PASS  %s %s" % (name, detail))


def bad(name, detail=""):
    global FAIL
    FAIL += 1
    log("FAIL  %s %s" % (name, detail))


def infra(name, detail=""):
    global INFRA
    INFRA += 1
    log("INFRA_MISSING  %s %s" % (name, detail))


# ───────────────────────── CDP 基元 ─────────────────────────
async def _recv_until(ws, mid, timeout=20.0):
    end = time.time() + timeout
    while time.time() < end:
        try:
            d = json.loads(await asyncio.wait_for(ws.recv(), timeout=max(0.05, end - time.time())))
        except Exception:
            return None
        if d.get("id") == mid:
            return d
    return None


async def _cmd(ws, mid, method, params, sid=None, timeout=20.0):
    m = {"id": mid, "method": method, "params": params}
    if sid:
        m["sessionId"] = sid
    await ws.send(json.dumps(m))
    return await _recv_until(ws, mid, timeout)


async def _attach(ws):
    await ws.send(json.dumps({"id": 1, "method": "Target.getTargets", "params": {}}))
    tg = await _recv_until(ws, 1)
    pages = [t for t in (tg or {}).get("result", {}).get("targetInfos", [])
             if t.get("type") == "page"]
    if not pages:
        return None
    # 选 file:// (dist/index.html) 那个页面
    pick = pages[0]
    for t in pages:
        if "index.html" in (t.get("url") or ""):
            pick = t
            break
    await ws.send(json.dumps({"id": 2, "method": "Target.attachToTarget",
                              "params": {"targetId": pick["targetId"], "flatten": True}}))
    att = await _recv_until(ws, 2)
    return (att or {}).get("result", {}).get("sessionId")


async def _eval(ws, sid, expr, cid):
    r = await _cmd(ws, cid, "Runtime.evaluate",
                   {"expression": expr, "returnByValue": True, "awaitPromise": True}, sid=sid)
    res = (r or {}).get("result") or {}
    if res.get("exceptionDetails"):
        return None, res["exceptionDetails"].get("text")
    return (res.get("result") or {}).get("value"), None


_READ_CIN = ("document.querySelector('textarea.cin')"
             "?document.querySelector('textarea.cin').value:null")


async def _type_and_send(ws, sid, text, cid, label="", retries=60):
    """真实 UI 路径：聚焦 Composer → 插入文本 → 回车（Enter 发送，见 Composer.keyDown）。

    🔴 为什么按 Enter 要**轮询重试**：Composer.keyDown 在 busy 时 `e.preventDefault()` 但
       **不发送**（Enter 被吞，文字留在输入框）。run 刚 finish 后页面 busy 可能尚未回落，
       单次 Enter 会被静默丢掉 ⇒ 不产生新请求。这里循环按 Enter，直到 textarea 被清空
       （= React 真把这条发出去了，onSend→handleComposerSend→setDraft('')）。
    """
    v, e = await _eval(ws, sid, "(()=>{const t=document.querySelector('textarea.cin');"
                                "if(!t)return 'no-textarea';t.focus();return 'ok'})()", cid)
    if v != "ok":
        return False, "Composer textarea.cin 不存在 (%s)" % (v or e)
    cur, _ = await _eval(ws, sid, _READ_CIN, cid + 1)
    if (cur or "").strip():
        # 残留旧文字（上一次未发出去）→ 先清空再插入本次（保证发的是本条）
        await _eval(ws, sid,
                    "(()=>{const t=document.querySelector('textarea.cin');"
                    "if(t){t.value='';t.dispatchEvent(new Event('input',{bubbles:true}));}"
                    "return 'ok'})()", cid + 2)
    await _cmd(ws, cid + 1000, "Input.insertText", {"text": text}, sid=sid)
    val0, _ = await _eval(ws, sid, _READ_CIN, cid + 3)
    log("[cdp] %s 插入后 textarea=%r" % (label, (val0 or "")[:50]))
    if not val0 or text[:8] not in val0:
        return False, "insertText 未进入 textarea（读到 %r）" % ((val0 or "")[:50])
    for k in range(retries):
        for typ in ("keyDown", "keyUp"):
            p = {"type": typ, "key": "Enter", "code": "Enter", "windowsVirtualKeyCode": 13,
                 "nativeVirtualKeyCode": 13, "text": "\r"}
            await _cmd(ws, cid + 2000 + k * 10 + (0 if typ == "keyDown" else 1),
                       "Input.dispatchKeyEvent", p, sid=sid)
        await asyncio.sleep(1.0)
        val, _ = await _eval(ws, sid, _READ_CIN, cid + 3000 + k)
        if val is not None and val.strip() == "":
            log("[cdp] %s 已发送（第 %ds 回车后 textarea 清空）" % (label, k + 1))
            return True, ""
    return False, "按 Enter %ds 后 textarea 仍非空（busy 吞掉，未发送）" % retries
# ───────────────────────── 前端解析（与 lib/sectionParse + src/agent/llm/section_parse **逐字节同口径**） ─────
#
# 🔴 为什么不用「一条正则捞 key=value」：宽松正则**不判边界**，与 app 的实际口径必然漂移。
#    真实 LLM 会写出 `<step … description=…（测试编号 021244）status=done>` —— 汉字括号与 `status`
#    之间**没有空白**。app（JS 与 C++ 是同一份算法）自 v1.15.2 起走 B2 容错：
#    key 起点 = ASCII 标识符起头 + 前一个字符是「空白或非 ASCII」⇒ `）status` 能读到 status=done。
#    测试侧必须逐字节复刻这套边界判定，否则算出的"期望值" ≠ app 的"实际值" → 假 FAIL。
#    故这里把 app 的算法原样搬过来：isWs / skipWs / readToken / isAsciiIdentStart / isSep
#    / nextAttrAt / splitAttrs。
def _is_ws(c):
    return c in ' \t\n\r'


def _skip_ws(b, p):
    while p < len(b) and _is_ws(b[p]):
        p += 1
    return p


def _read_token(b, p):
    while p < len(b) and not _is_ws(b[p]) and b[p] != '=':
        p += 1
    return p


def _is_ascii_ident_start(c):
    return ('a' <= c <= 'z') or ('A' <= c <= 'Z') or c == '_'


def _is_ascii_ident_char(c):
    """ASCII 标识符续字符（字母 / 数字 / 下划线）。与 app 同口径。"""
    return _is_ascii_ident_start(c) or ('0' <= c <= '9')


def _is_sep(c):
    """分隔符：空白 或 非 ASCII（CJK / 全角标点）。与 app 的 isSep 同口径。"""
    return _is_ws(c) or ord(c) >= 0x80


def _is_ident_token(b, frm, to):
    """[frm,to) 是否全为 ASCII 标识符字符（挡 `for($i` 这类混了半角标点的伪 key）。"""
    for i in range(frm, to):
        if not _is_ascii_ident_char(b[i]):
            return False
    return True


def _next_attr_at(b, p):
    """b[p] 起是否为「下一个属性 key 起点」（app 的 nextAttrAt 同口径，v1.15.2 B2）。

    · ASCII 标识符起头 + token 后紧跟 '='；
    · key 之前是分隔符（串首 / 空白 / 非 ASCII）—— 否则视为前一个 token 内部；
    · token 必须是**纯 ASCII 标识符**（`[A-Za-z_][A-Za-z0-9_]*`）—— 挡 `for($i=1` 这类伪 key。
    """
    if p >= len(b):
        return False
    if not _is_ascii_ident_start(b[p]):
        return False
    if p > 0 and not _is_sep(b[p - 1]):
        return False
    k = _read_token(b, p)
    return k < len(b) and b[k] == '=' and _is_ident_token(b, p, k)


def split_attrs(body):
    """`<step …>` 的 `…` → [(key, value)]（与 app 的 splitAttrs 逐字节同口径）。"""
    out = []
    i = 0
    while i < len(body):
        i = _skip_ws(body, i)
        if i >= len(body):
            break
        ks = i
        ke = _read_token(body, i)
        if ke >= len(body) or body[ke] != '=':      # 裸 token（无 '='）→ 跳过
            i = ke
            while i < len(body) and not _is_ws(body[i]):
                i += 1
            continue
        key = body[ks:ke]
        vs = ke + 1
        j = vs
        while j < len(body) and not _next_attr_at(body, j):
            j += 1
        ve = j
        while ve > vs and _is_ws(body[ve - 1]):
            ve -= 1
        out.append((key, body[vs:ve]))
        i = j
    return out


def _attr(attrs, name):
    for k, v in attrs:
        if k == name:
            return v
    return ""


def parse_steps(xml):
    """解析 `<section tp=tasksteps>` 的 step 列表：[(index, title, status)]。"""
    out = []
    if not xml:
        return out
    body = xml[xml.find("<section"):]
    gt = body.find(">")
    if gt < 0:
        return out
    body = body[gt + 1:]
    i = 0
    while True:
        s = body.find("<step", i)
        if s < 0:
            break
        e = body.find(">", s)
        if e < 0:
            break
        attrs = split_attrs(body[s + 5:e])
        i = e + 1
        st = _attr(attrs, "status")
        out.append((_attr(attrs, "index"), _attr(attrs, "title"),
                    st if st in CANON else "pending"))
    return out

def counts():
    """当前三态计数（PASS / FAIL / INFRA_MISSING）。"""
    return PASS, FAIL, INFRA

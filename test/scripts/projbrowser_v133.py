#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""projbrowser_v133.py —— 「项目浏览」v1.33.0 六项需求的真机场景（供 verify_projbrowser.py 调用）。

拆出来的原因：verify_projbrowser.py 加了六项需求的断言后超过 30KB 上限（AGENTS.md 硬规则）
⇒ 按「场景」切开：主脚本管沙箱/建连/左右分区与三类预览（v1.32.0 口径），
本模块管 v1.33.0 追加的六项（图片工具条与全屏 / mermaid / 代码高亮 / 统一字号 /
非二进制文本可看 / 搜整个项目）。

本模块只做「场景 + 断言」，不碰沙箱与 CDP 连接 —— CDP 原语由主脚本通过 ctx 传入：
  ctx = {"ev": …, "click_at": …, "click_row": …, "shot": …, "check": …, "log": …}
"""
import asyncio
import json
import os
import sqlite3
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SBX = os.path.join(ROOT, "tmp", "sbx_pb2")

# ---------------------------------------------------------------- 页面表达式

# 代码高亮：真出 <code class="hljs"> + hljs-* 类名。
JS_HL = """(() => {
  const view = document.querySelector('.pb .pb-main .pb-view');
  if (!view) return null;
  const code = view.querySelector('.pb-code-body code.hljs');
  const spans = view.querySelectorAll('.pb-code-body code.hljs span[class^="hljs-"]');
  const kinds = {};
  spans.forEach((s) => {
    const c = (s.getAttribute('class') || '').split(/\\s+/)[0];
    kinds[c] = (kinds[c] || 0) + 1;
  });
  return JSON.stringify({
    hasHljs: !!code,
    spanCount: spans.length,
    keyword: kinds['hljs-keyword'] || 0,
    meta: kinds['hljs-meta'] || 0,
    title: kinds['hljs-title'] || 0,
    kinds: Object.keys(kinds).slice(0, 12),
    gutter: view.querySelectorAll('.pb-gutter .ln').length,
  });
})()"""

# 图片工具条（文件头右侧那一条）。
JS_TOOLS = """(() => {
  const bar = document.querySelector('.pb .pb-main .pb-vh .pb-tools');
  if (!bar) return null;
  const btns = Array.from(bar.querySelectorAll('button'));
  const r = bar.getBoundingClientRect();
  return JSON.stringify({
    count: btns.length,
    titles: btns.map((b) => b.getAttribute('title') || ''),
    pct: (bar.querySelector('.pb-tools-pct') || {}).textContent || '',
    x: Math.round(r.left), y: Math.round(r.top),
    inVh: !!bar.closest('.pb-vh'),
  });
})()"""

# 某个工具按钮的屏幕坐标（按 title 找）—— 真鼠标点它。
JS_TOOL_POS = """(() => {
  const scope = %s;
  const bar = document.querySelector(scope);
  if (!bar) return null;
  const b = Array.from(bar.querySelectorAll('button'))
    .find((x) => (x.getAttribute('title') || '') === %s);
  if (!b) return null;
  const r = b.getBoundingClientRect();
  return {x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
          w: Math.round(r.width), h: Math.round(r.height)};
})()"""

# 全屏查看器：覆盖层 + 屏底中下方的工具行。
JS_FULL = """(() => {
  const full = document.querySelector('.pb-full');
  if (!full) return null;
  const bar = document.querySelector('.pb-full .pb-full-bar');
  const img = document.querySelector('.pb-full .pb-full-img');
  const tools = document.querySelector('.pb-full .pb-tools');
  const br = bar ? bar.getBoundingClientRect() : null;
  return JSON.stringify({
    hasFull: true,
    hasBar: !!bar,
    hasImg: !!img,
    imgW: img ? img.naturalWidth : 0,
    tools: tools ? tools.querySelectorAll('button').length : 0,
    pct: tools ? ((tools.querySelector('.pb-tools-pct') || {}).textContent || '') : '',
    barRect: br ? {x: Math.round(br.left), y: Math.round(br.top),
                   w: Math.round(br.width), h: Math.round(br.height),
                   bottom: Math.round(br.bottom), cx: Math.round(br.left + br.width / 2)} : null,
    win: {w: window.innerWidth, h: window.innerHeight},
  });
})()"""

# 预览区字号（计算值）+ markdown 里的 mermaid 图。
JS_VIEW2 = """(() => {
  const view = document.querySelector('.pb .pb-main .pb-view');
  if (!view) return null;
  const merm = view.querySelector('.md-mermaid');
  const svg = view.querySelector('.md-mermaid-canvas svg');
  const tools = view.querySelector('.md-mermaid-tools');
  const r = view.getBoundingClientRect();
  return JSON.stringify({
    fontSize: getComputedStyle(view).fontSize,
    fontPx: parseFloat(getComputedStyle(view).fontSize),
    viewH: Math.round(r.height),
    mermaid: !!merm,
    mermaidSvg: !!svg,
    mermaidTools: tools ? tools.querySelectorAll('button').length : 0,
    mermaidPct: tools ? ((tools.querySelector('.md-mermaid-pct') || {}).textContent || '') : '',
    text: (view.innerText || '').slice(0, 200),
  });
})()"""

# 搜索框 + 命中行（data-search-hit=1）。
JS_SEARCH = """(() => {
  const inp = document.querySelector('.pb-tree .pb-filter input');
  const hits = Array.from(document.querySelectorAll('.pb-tree [data-search-hit="1"]'));
  const ir = inp ? inp.getBoundingClientRect() : null;
  return JSON.stringify({
    hasInput: !!inp,
    value: inp ? inp.value : '',
    placeholder: inp ? inp.placeholder : '',
    inX: ir ? Math.round(ir.left + ir.width / 2) : -1,
    inY: ir ? Math.round(ir.top + ir.height / 2) : -1,
    hitCount: hits.length,
    hits: hits.map((h) => ({
      name: h.getAttribute('data-name') || '',
      path: (h.querySelector('.tpath') || {}).textContent || '',
    })),
    treeRows: document.querySelectorAll('.pb-tree .tree .trow:not([data-search-hit])').length,
  });
})()"""


# ---------------------------------------------------------------- 通用助手

async def jget(ctx, expr):
    """跑一段返回 JSON 字符串的表达式并解析。"""
    raw = await ctx["ev"](expr)
    return json.loads(raw) if raw and raw.startswith("{") else {}


async def click_tool(ctx, scope, title, timeout_s=10):
    """真鼠标点工具条上的某个按钮（按 title 精确定位）。"""
    deadline = time.time() + timeout_s
    js = JS_TOOL_POS % (json.dumps(scope), json.dumps(title))
    while time.time() < deadline:
        pos = await ctx["ev"](js)
        if isinstance(pos, dict) and pos.get("x") is not None:
            await ctx["click_at"](pos["x"], pos["y"])
            return True
        if isinstance(pos, str):
            ctx["log"]("[tool] 取按钮位置异常：%s" % pos[:160])
            return False
        await asyncio.sleep(0.4)
    return False


async def bridge_cmd(ctx, cmd, payload, req_id, timeout_s=20):
    """发一条桥命令并等回包（钩 window.onCppResult，不破坏前端自己的路由）。

    🔴 钩子里比对的 reqId 必须取**可变的** window.__pbReq —— 写死成第一次的
       reqId 的话，第二次调用永远匹配不上（回包收不到 ⇒ 断言读到 None）。
    """
    js = ("(()=>{window.__pbRes=null;window.__pbReq='%d';"
          "if(!window.__pbHooked){window.__pbHooked=1;const o=window.onCppResult;"
          "window.onCppResult=function(r){"
          "if(r&&window.__pbReq&&String(r.reqId)===window.__pbReq){window.__pbRes=r;}"
          "return o?o.apply(this,arguments):false;};}"
          "window.cppBridge('%s',%s,'','%d','__global__');return 'sent';})()"
          % (req_id, cmd, json.dumps(json.dumps(payload, ensure_ascii=False)), req_id))
    await ctx["ev"](js)
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        raw = await ctx["ev"]("window.__pbRes ? JSON.stringify(window.__pbRes) : null")
        if raw and raw != "null":
            return json.loads(raw)
        await asyncio.sleep(0.3)
    return None


async def wait_until(ctx, fn, timeout_s=20, step=0.5):
    """轮询直到 fn() 返回真值（超时返回 None）。fn 必须返回**协程**（async def）。"""
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        v = await fn()
        if v:
            return v
        await asyncio.sleep(step)
    return None


def base_config_row(keyname):
    """沙箱 registry.db 的 base_config 表里某个 ui.* 键的 val（真落库口径）。"""
    reg = os.path.join(SBX, ".memoc", "workspace", "registry.db")
    if not os.path.exists(reg):
        return None
    try:
        con = sqlite3.connect("file:%s?mode=ro" % reg.replace("\\", "/"), uri=True)
    except sqlite3.Error:
        return None
    try:
        row = con.execute(
            "SELECT val FROM base_config WHERE keypath='ui' AND keyname=?", (keyname,)
        ).fetchone()
        return row[0] if row else None
    except sqlite3.Error:
        return None
    finally:
        con.close()


def _pct(s):
    """'125%' → 125（解析失败 → -1）。"""
    try:
        return int(str(s or "").replace("%", "").strip())
    except Exception:
        return -1


# ---------------------------------------------------------------- 场景：六项需求

async def run_scenarios(ctx, names):
    """跑 v1.33.0 六项需求的真机断言（P10~P17）。names = 样本文件名集合。"""
    check = ctx["check"]
    ev = ctx["ev"]
    CODE_NAME = names["code"]
    MD_NAME = names["md"]
    IMG_NAME = names["img"]
    TXT_NAME = names["txt"]
    BIN_NAME = names["bin"]
    DEEP_NAME = names["deep"]
    DEEP_DIR = names["deep_dir"]

    async def wait_mermaid():
        d = await jget(ctx, JS_VIEW2)
        return d if d.get("mermaidSvg") else None

    async def wait_full():
        d = await jget(ctx, JS_FULL)
        return d if d.get("hasFull") else None

    async def wait_hits():
        d = await jget(ctx, JS_SEARCH)
        return d if d.get("hitCount") else None

    # ---- P10：代码高亮（highlight.js 真出 hljs-* 类名）----
    if check("P10a0. 真鼠标点开代码文件", await ctx["click_row"](CODE_NAME)):
        await asyncio.sleep(1.5)
        h = await jget(ctx, JS_HL)
        check("P10a. 代码区出 <code class=\"hljs\">（不是纯文本）",
              h.get("hasHljs") is True, json.dumps(h, ensure_ascii=False)[:200])
        check("P10b. 高亮真的产生了 hljs-* 标记",
              (h.get("spanCount") or 0) > 0, "spans=%s kinds=%s" % (h.get("spanCount"), h.get("kinds")))
        check("P10c. cpp 关键字被识别（int / return ⇒ hljs-keyword）",
              (h.get("keyword") or 0) > 0, "keyword=%s" % h.get("keyword"))
        check("P10d. 行号 gutter 与代码体并存（两列布局）",
              (h.get("gutter") or 0) > 0, "gutter=%s" % h.get("gutter"))

    # ---- P13：mermaid（动态加载 chunk，等它渲染完）----
    if check("P13a0. 真鼠标点开 markdown 文件", await ctx["click_row"](MD_NAME)):
        await asyncio.sleep(1.5)
        v2 = await wait_until(ctx, wait_mermaid, timeout_s=30, step=1.0)
        v2 = v2 or await jget(ctx, JS_VIEW2)
        check("P13a. ```mermaid 围栏渲染出 .md-mermaid 容器",
              v2.get("mermaid") is True, json.dumps(v2, ensure_ascii=False)[:200])
        check("P13b. mermaid 真渲染出 <svg>（不是原文代码块）",
              v2.get("mermaidSvg") is True, "svg=%s" % v2.get("mermaidSvg"))
        check("P13c. mermaid 图带 +/- 缩放工具与百分比",
              (v2.get("mermaidTools") or 0) >= 2 and "%" in (v2.get("mermaidPct") or ""),
              "tools=%s pct=%s" % (v2.get("mermaidTools"), v2.get("mermaidPct")))

    # ---- P11：图片工具条（文件头右侧那一行）----
    if check("P11a0. 真鼠标点开图片文件", await ctx["click_row"](IMG_NAME)):
        await asyncio.sleep(2.0)
        t = await jget(ctx, JS_TOOLS)
        check("P11a. 文件头（.pb-vh）右侧有工具条",
              t.get("inVh") is True, json.dumps(t, ensure_ascii=False)[:200])
        check("P11b. 工具条 5 个动作（放大/缩小/正旋90°/反旋90°/打开目录）",
              (t.get("count") or 0) >= 5 and "放大" in (t.get("titles") or [])
              and "顺时针旋转 90°" in (t.get("titles") or [])
              and "在资源管理器中打开所在目录" in (t.get("titles") or []),
              json.dumps(t.get("titles") or [], ensure_ascii=False))
        check("P11c. 初始缩放 100%", (t.get("pct") or "") == "100%", "pct=%s" % t.get("pct"))
        if check("P11d. 真鼠标点「放大」", await click_tool(ctx, ".pb .pb-main .pb-vh .pb-tools", "放大")):
            await asyncio.sleep(0.6)
            t2 = await jget(ctx, JS_TOOLS)
            check("P11e. 放大后百分比变 125%（步进 1.25）",
                  (t2.get("pct") or "") == "125%", "pct=%s" % t2.get("pct"))

    # ---- P12：点图片进全屏 + 屏幕中下方的半透明工具行 ----
    ipos = await ev("(() => {const i=document.querySelector('.pb .pb-main .pb-view .pb-img');"
                    "if(!i) return null;const r=i.getBoundingClientRect();"
                    "return {x:Math.round(r.left+r.width/2),y:Math.round(r.top+r.height/2)};})()")
    if check("P12a. 找到预览区里的图片", bool(ipos), json.dumps(ipos)):
        await ctx["click_at"](ipos["x"], ipos["y"])
        fl = await wait_until(ctx, wait_full, timeout_s=15, step=0.5)
        fl = fl or await jget(ctx, JS_FULL)
        check("P12b. 点图片进全屏（.pb-full 覆盖层出现）",
              fl.get("hasFull") is True and fl.get("hasImg") is True,
              json.dumps(fl, ensure_ascii=False)[:220])
        br = fl.get("barRect") or {}
        win = fl.get("win") or {}
        check("P12c. 全屏工具行在**屏幕中下方**（贴近底部但不在最底）",
              br and win and 0 <= (win.get("h", 0) - br.get("bottom", 0)) <= win.get("h", 0) * 0.30,
              "bar=%s win=%s" % (json.dumps(br), json.dumps(win)))
        check("P12d. 全屏工具行**水平居中**（图标按钮居中）",
              br and win and abs(br.get("cx", 0) - win.get("w", 0) / 2) <= 60,
              "cx=%s winW=%s" % (br.get("cx"), win.get("w")))
        check("P12e. 全屏里也有工具条（放大/缩小/旋转/复位/打开目录）",
              (fl.get("tools") or 0) >= 5, "tools=%s" % fl.get("tools"))
        if check("P12f. 全屏里点「放大」", await click_tool(ctx, ".pb-full .pb-tools", "放大")):
            await asyncio.sleep(0.6)
            fl2 = await jget(ctx, JS_FULL)
            # 缩放状态在文件头与全屏之间**共享**（同一份 zoom）⇒ 这里比的是「变大了」，
            # 不是某个写死的数值（前面 P11e 已经把 100% 推到 125%）。
            before, after = _pct(fl.get("pct")), _pct(fl2.get("pct"))
            check("P12g. 全屏缩放生效（百分比变大）", after > before >= 0,
                  "before=%s after=%s" % (fl.get("pct"), fl2.get("pct")))
        await ctx["shot"]("pb_split_img_full.png")
        await ctx["esc"]()
        fl3 = await jget(ctx, JS_FULL)
        check("P12h. Esc 退出全屏", not fl3.get("hasFull"), json.dumps(fl3, ensure_ascii=False)[:120])

    # ---- P14：文本文件可看（不看扩展名白名单）----
    if check("P14a. 真鼠标点开纯文本文件（%s）" % TXT_NAME, await ctx["click_row"](TXT_NAME)):
        await asyncio.sleep(1.2)
        v = await ctx["view"]()
        check("P14b. 文本文件能打开并显示内容",
              "纯文本笔记" in (v.get("text") or ""), (v.get("text") or "")[:80])
        check("P14c. 文本文件不是「不支持预览」",
              "不支持预览" not in (v.get("text") or ""), (v.get("text") or "")[:80])

    # ---- P15：二进制如实提示（不假装读了）----
    if check("P15a. 真鼠标点开二进制文件（%s）" % BIN_NAME, await ctx["click_row"](BIN_NAME)):
        await asyncio.sleep(1.2)
        v = await ctx["view"]()
        check("P15b. 二进制文件如实提示「不支持预览」",
              "不支持预览" in (v.get("text") or ""), (v.get("text") or "")[:120])
        check("P15c. 二进制不显示乱码正文（没假装读了）",
              "BINARY" not in (v.get("text") or ""), (v.get("text") or "")[:120])

    # ---- P16：搜索**整个项目**（不是只搜已展开范围）----
    # deep 目录**从没展开过** ⇒ 命中它里面的文件才能证明搜的是整个项目。
    s0 = await jget(ctx, JS_SEARCH)
    check("P16a. 搜索框在树列里（placeholder=搜索整个项目）",
          s0.get("hasInput") is True and "整个项目" in (s0.get("placeholder") or ""),
          json.dumps(s0, ensure_ascii=False)[:160])
    if s0.get("inX", -1) > 0:
        await ctx["click_at"](s0["inX"], s0["inY"])
        await asyncio.sleep(0.4)
        await ctx["insert_text"]("hidden_target")
        hit = await wait_until(ctx, wait_hits, timeout_s=20, step=0.6)
        hit = hit or await jget(ctx, JS_SEARCH)
        hits = hit.get("hits") or []
        check("P16b. 搜到**没展开过**的子目录里的文件（真搜了整个项目）",
              any((h.get("name") or "") == DEEP_NAME for h in hits),
              json.dumps(hits, ensure_ascii=False)[:220])
        check("P16c. 命中行显示相对项目根的路径",
              any(DEEP_DIR in (h.get("path") or "") for h in hits),
              json.dumps(hits, ensure_ascii=False)[:220])
        check("P16d. 搜索态隐藏树（不两套结果混一起）",
              (hit.get("treeRows") or 0) == 0, "treeRows=%s" % hit.get("treeRows"))
        await ctx["shot"]("pb_split_search.png")
        hpos = await ev("(() => {const h=document.querySelector('.pb-tree [data-search-hit=\"1\"]');"
                        "if(!h) return null;const r=h.getBoundingClientRect();"
                        "return {x:Math.round(r.left+30),y:Math.round(r.top+r.height/2)};})()")
        if check("P16e. 找到命中行坐标", bool(hpos), json.dumps(hpos)):
            await ctx["click_at"](hpos["x"], hpos["y"])
            await asyncio.sleep(1.5)
            v = await ctx["view"]()
            check("P16f. 点命中项直接打开该文件（按绝对路径，不依赖树展开）",
                  "deep hidden file" in (v.get("text") or ""), (v.get("text") or "")[:80])
        # 清空搜索框，回到树视图
        await ev("(() => {const i=document.querySelector('.pb-tree .pb-filter input');"
                 "if(i){const s=Object.getOwnPropertyDescriptor(window.HTMLInputElement.prototype,'value').set;"
                 "s.call(i,'');i.dispatchEvent(new Event('input',{bubbles:true}));}return 'cleared';})()")
        await asyncio.sleep(1.0)

    # ---- P18：坏 SVG 也能看（正文里的裸 & ⇒ 浏览器按 XML 解析会整份拒收）----
    if check("P18a. 真鼠标点开**不是合法 XML** 的 SVG", await ctx["click_row"](names["bad_svg"])):
        await asyncio.sleep(2.2)
        v = await ctx["view"]()
        img = v.get("img") or {}
        check("P18b. 坏 SVG **也出图了**（兜底解析生效，没被浏览器拒收）",
              (img.get("w") or 0) > 0,
              "w=%s h=%s gap=%s" % (img.get("w"), img.get("h"), (v.get("gap") or "")[:100]))
        check("P18c. 走的是兜底渲染（src 是 data URL，不是 file:///）",
              (img.get("src") or "").startswith("data:image/svg+xml"),
              (img.get("src") or "")[:60])

    # ---- P17：查看区统一字号（>=13.5px）+ 真源落 base_config ----
    v2 = await jget(ctx, JS_VIEW2)
    check("P17a. 预览区字号 >= 13.5px（统一变量驱动）",
          (v2.get("fontPx") or 0) >= 13.5, "fontSize=%s" % v2.get("fontSize"))
    res = await bridge_cmd(ctx, "write_ui_config", {"values": {"ui.viewer_font_px": "15.5"}}, 9601)
    check("P17b. write_ui_config 接受 ui.viewer_font_px",
          bool(res) and (res.get("ok") is True),
          json.dumps(res, ensure_ascii=False)[:220] if res else "no response")
    row = base_config_row("viewer_font_px")
    check("P17c. 字号真落 registry.db 的 base_config 表", row == "15.5", "val=%r" % row)
    rd = await bridge_cmd(ctx, "read_ui_config", {}, 9602)
    vals = ((rd or {}).get("values") or {})
    check("P17d. 读回来的值 = 15.5（半档位没被截断）",
          str(vals.get("ui.viewer_font_px")) == "15.5",
          "value=%r" % vals.get("ui.viewer_font_px"))

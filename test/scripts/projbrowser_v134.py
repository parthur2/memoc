# -*- coding: utf-8 -*-
"""projbrowser_v134.py —— v1.34.0 的真机场景断言（被 verify_projbrowser.py 调用）。

用户 2026-10-22 三条需求：
  ① `doc/.flows/.../isolation_probe.md` 里的 mermaid 渲染失败
     （标签里有 Rust 属性宏 `#[path]` ⇒ 方括号撞上 mermaid 的节点形状语法 ⇒ 整份图解析不出来）
     ⇒ 要**自动兼容**（不改用户的 md 文件）。
  ② 放大后的图/流程图，按住鼠标是**移动图像看位置**，不是选中文字。
  ③ 鼠标**上下滚轮**用来放大 / 缩小图片或流程图。

断言口径：
  · 「自动兼容」⇒ 真渲染出 <svg> + 页面上**没有**「mermaid 渲染失败」+ 有「已自动兼容」提示
                   + **标签原文还在**（`#[path]` 没被吃掉）。
  · 「拖动平移」⇒ 真鼠标按下-移动-松开 ⇒ transform 里出现非零 translate
                   + **没有选中任何文字**（window.getSelection() 为空）。
  · 「滚轮缩放」⇒ 真 mouseWheel 事件 ⇒ 百分比真的变大 / 变小。

🔴 为什么要先放大再拖：平移做了**边界钳制**（内容比容器小 ⇒ 不给拖），
   这跟「图比视口小的时候本来也拖不动看什么」一致 ⇒ 测试必须先放大。
"""
import asyncio
import json
import re
import time

# ---------------------------------------------------------------- 页面表达式

# mermaid 画布：容器 / svg / 百分比 / 自动兼容徽标 / transform / 选中文字。
JS_MM = """(() => {
  const c = document.querySelector('.md-mermaid-canvas');
  const pct = document.querySelector('.md-mermaid-pct');
  const fix = document.querySelector('.md-mermaid-fix');
  const gaps = Array.from(document.querySelectorAll('.md-mermaid .pb-gap'))
    .map((e) => e.textContent || '').join(' | ');
  const sel = window.getSelection ? String(window.getSelection().toString() || '') : '';
  const svg = c.querySelector('svg');
  const labels = svg ? Array.from(svg.querySelectorAll('.nodeLabel, .edgeLabel, text'))
    .map((n) => String(n.textContent || '').trim()).filter(Boolean).join(' | ') : '';
  let o = {hasCanvas:false, err:gaps, fix:!!fix, pct:'', svg:false, text:'', labels:labels,
           sel:sel, transform:'', rect:{}};
  if (c) {
    const r = c.getBoundingClientRect();
    const svg = c.querySelector('svg');
    o = {hasCanvas:true, err:gaps, fix:!!fix,
         pct: pct ? (pct.textContent || '') : '',
         svg: !!svg,
         transform: c.style.transform || '',
         rect: {x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
                w: Math.round(r.width), h: Math.round(r.height)},
         text: svg ? String(svg.textContent || '').slice(0, 4000) : '',
         labels: labels,
         sel: sel};
  }
  return JSON.stringify(o);
})()"""

# 内联图片：transform / 百分比 / 中心坐标 / 选中文字。
JS_IM = """(() => {
  const im = document.querySelector('.pb-img');
  const pct = document.querySelector('.pb-tools-pct');
  const sel = window.getSelection ? String(window.getSelection().toString() || '') : '';
  let o = {hasImg:false, pct:'', transform:'', sel:sel, rect:{}};
  if (im) {
    const r = im.getBoundingClientRect();
    o = {hasImg:true,
         pct: pct ? (pct.textContent || '') : '',
         transform: im.style.transform || '',
         rect: {x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2),
                w: Math.round(r.width), h: Math.round(r.height)},
         sel: sel};
  }
  return JSON.stringify(o);
})()"""

# mermaid 工具条上的「放大 / 缩小」按钮位置（按 title 精确定位）。
JS_MM_BTN = """(() => {
  const b = Array.from(document.querySelectorAll('.md-mermaid-tools button'))
    .find((x) => (x.getAttribute('title') || '') === %s);
  if (!b) return null;
  const r = b.getBoundingClientRect();
  return {x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2)};
})()"""


def _pct(s):
    """'125%' → 125（解析失败 → -1）。"""
    try:
        return int(str(s or "").replace("%", "").strip())
    except Exception:
        return -1


def _translate(transform):
    """从 'translate(60px, 40px) scale(1.25)' 里取出平移量 (x, y)；取不到 → (0, 0)。"""
    m = re.search(r"translate\(\s*(-?\d+(?:\.\d+)?)px\s*,\s*(-?\d+(?:\.\d+)?)px\s*\)",
                  str(transform or ""))
    if not m:
        return 0, 0
    return float(m.group(1)), float(m.group(2))


async def jget(ctx, expr):
    """跑一段返回 JSON 字符串的表达式并解析（表达式直接返回对象时也认）。"""
    raw = await ctx["ev"](expr)
    if isinstance(raw, dict):
        return raw
    return json.loads(raw) if raw and raw.startswith("{") else {}


async def wait_until(ctx, fn, timeout_s=20, step=0.5):
    """轮询直到 fn() 返回真值（超时返回 None）。fn 必须返回**协程**（async def）。

    🔴 同时盯住 **CDP 会话是否还活着**：会话失活时 ev() 会一直返回 None
       （call() 20s 无响应就返回空）⇒ 不盯着的话会白等满 timeout。
    """
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        v = await fn()
        if v:
            return v
        if await ctx["ev"]("1+1") != 2:
            ctx["log"]("[v134] CDP 会话已失活 ⇒ 提前放弃等待")
            return None
        await asyncio.sleep(step)
    return None


async def _click_mm_btn(ctx, title):
    """真鼠标点 mermaid 工具条上的按钮（按 title 定位）。"""
    pos = await ctx["ev"](JS_MM_BTN % json.dumps(title))
    if isinstance(pos, dict) and pos.get("x") is not None:
        await ctx["click_at"](pos["x"], pos["y"])
        return True
    return False


async def _drag_surface(ctx, rect, dx=70, dy=45):
    """在给定中心坐标上真拖一段（按下 → 移动 → 松开）。"""
    x, y = rect["x"], rect["y"]
    await ctx["drag_at"](x, y, x + dx, y + dy)


async def run_scenarios(ctx, names):
    """跑 v1.34.0 的真机断言（P19~P23）。"""
    check = ctx["check"]
    ev = ctx["ev"]
    BAD_MD = names["bad_md"]
    ZOOM_IMG = names["zoom_img"]

    # ---- P19：不是合法 mermaid 的图也能渲染（自动兼容）----
    if check("P19a. 真鼠标点开**标签里有方括号**的 markdown",
              await ctx["click_row"](BAD_MD)):
        async def wait_mm():
            d = await jget(ctx, JS_MM)
            return d if d.get("svg") else None

        mm = await wait_until(ctx, wait_mm, timeout_s=30, step=1.0)
        mm = mm or await jget(ctx, JS_MM)
        check("P19b. 自动兼容后**真渲染出 <svg>**（不是原文代码块）",
              mm.get("svg") is True, json.dumps(mm, ensure_ascii=False)[:200])
        check("P19c. 页面上**没有**「mermaid 渲染失败」",
              "渲染失败" not in (mm.get("err") or ""),
              (mm.get("err") or "")[:160])
        check("P19d. 有「已自动兼容」提示（不装懂）",
              mm.get("fix") is True, json.dumps(mm, ensure_ascii=False)[:200])
        txt = mm.get("labels") or ""
        check("P19e. 标签原文**没被吃掉**（isolation_probe / mod 声明还在图里）",
              "isolation_probe" in txt and "mod" in txt, txt[:220])
        check("P19f. 图带 +/- 缩放工具与百分比",
              "%" in (mm.get("pct") or ""), "pct=%s" % mm.get("pct"))

        # ---- P21：mermaid 滚轮缩放（上滚放大 / 下滚缩小）----
        before = _pct(mm.get("pct"))
        rect = mm.get("rect") or {}
        if check("P21a. 找到 mermaid 图的中心坐标", bool(rect.get("x")),
                 json.dumps(rect)):
            await ctx["wheel_on"](".md-mermaid-canvas", -120)
            up = await jget(ctx, JS_MM)
            p_up = _pct(up.get("pct"))
            check("P21b. **上滚** ⇒ 真的放大了（百分比变大）",
                  p_up > before, "%s -> %s" % (before, p_up))
            await ctx["wheel_on"](".md-mermaid-canvas", 120)
            down = await jget(ctx, JS_MM)
            p_down = _pct(down.get("pct"))
            check("P21c. **下滚** ⇒ 真的缩小了（百分比变小）",
                  p_down < p_up, "%s -> %s" % (p_up, p_down))

            # ---- P20：mermaid 拖动平移（放大后拖 ⇒ 位置变了，不是选字）----
            #   🔴 必须先放大：平移有**边界钳制**（内容不比容器大 ⇒ 不给拖），
            #      100% 时画布宽度 == 容器宽度 ⇒ 拖了也不动（那是设计，不是缺陷）。
            await ctx["wheel_on"](".md-mermaid-canvas", -120)
            await ctx["wheel_on"](".md-mermaid-canvas", -120)
            await asyncio.sleep(0.4)
            t0 = await jget(ctx, JS_MM)
            x0, y0 = _translate(t0.get("transform"))
            if check("P20a. 拖之前记住平移量", True, "t=%s" % t0.get("transform")):
                await _drag_surface(ctx, rect)
                t1 = await jget(ctx, JS_MM)
                x1, y1 = _translate(t1.get("transform"))
                check("P20b. 按住拖动 ⇒ **图像位置真的变了**（平移量非零）",
                      (abs(x1 - x0) > 1 or abs(y1 - y0) > 1),
                      "before=(%s,%s) after=(%s,%s)" % (x0, y0, x1, y1))
                check("P20c. 拖动时**没有选中文字**（拖的是图，不是选字）",
                      (t1.get("sel") or "") == "", "sel=%r" % (t1.get("sel") or ""))
        await ctx["shot"]("pb_v134_mermaid.png")

    # ---- P22/P23：内联图片的拖动平移 + 滚轮缩放 ----
    if check("P22a. 真鼠标点开大图（放大后才拖得动）",
              await ctx["click_row"](ZOOM_IMG)):
        await asyncio.sleep(2.0)
        im = await jget(ctx, JS_IM)
        check("P22b. 图片在预览区里（.pb-img）", im.get("hasImg") is True,
              json.dumps(im, ensure_ascii=False)[:200])
        rect = im.get("rect") or {}
        before = _pct(im.get("pct"))

        # ---- P23：滚轮缩放 ----
        if check("P23a. 找到图片的中心坐标", bool(rect.get("x")), json.dumps(rect)):
            await ctx["wheel_on"](".pb-img", -120)
            up = await jget(ctx, JS_IM)
            p_up = _pct(up.get("pct"))
            check("P23b. 图片上**滚轮** ⇒ 真的放大了（百分比变大）",
                  p_up > before, "%s -> %s" % (before, p_up))
            await ctx["wheel_on"](".pb-img", 120)
            down = await jget(ctx, JS_IM)
            p_down = _pct(down.get("pct"))
            check("P23c. 反向滚轮 ⇒ 真的缩小了（百分比变小）",
                  p_down < p_up, "%s -> %s" % (p_up, p_down))

            # ---- P22：拖动平移（放大后拖）----
            await ctx["wheel_on"](".pb-img", -120)
            await ctx["wheel_on"](".pb-img", -120)
            await asyncio.sleep(0.4)
            t0 = await jget(ctx, JS_IM)
            x0, y0 = _translate(t0.get("transform"))
            await _drag_surface(ctx, rect)
            t1 = await jget(ctx, JS_IM)
            x1, y1 = _translate(t1.get("transform"))
            check("P22c. 图片按住拖动 ⇒ **位置真的变了**（平移量非零）",
                  (abs(x1 - x0) > 1 or abs(y1 - y0) > 1),
                  "before=(%s,%s) after=(%s,%s)" % (x0, y0, x1, y1))
            check("P22d. 拖动时**没有选中文字**",
                  (t1.get("sel") or "") == "", "sel=%r" % (t1.get("sel") or ""))
        await ctx["shot"]("pb_v134_img.png")

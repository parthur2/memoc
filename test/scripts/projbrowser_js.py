# -*- coding: utf-8 -*-
"""projbrowser_js.py —— 「项目浏览」端到端闸门用的**页面表达式**（JS 片段）。

🔴 单独成文件的原因：`verify_projbrowser.py` 加完 v1.34.3 的辅助区页签切换后
   超过 **30KB 上限**（AGENTS.md 硬规则，`test/scripts/scan_30kb.py` 会报红）——
   原文件本来就已经贴着线（30681 / 30720），再动就要拆。
   页面表达式（要在页面里跑的 JS）自成一组，挪出来最自然；
   场景断言的拆分先例见 projbrowser_v133.py / projbrowser_v134.py。

这些表达式都是**纯字符串**（无外部依赖、无副作用），由 verify_projbrowser.py 通过
CDP 的 Runtime.evaluate 求值 —— 表达式自己返回 JSON 字符串，主文件再 json.loads。
"""
# ---------------------------------------------------------------- 面板布局（左右分区）
JS_LAYOUT = """(() => {
  const pb = document.querySelector('.pb');
  const main = document.querySelector('.pb .pb-main');
  const tree = document.querySelector('.pb .pb-tree');
  const vh = document.querySelector('.pb .pb-main .pb-vh');
  const view = document.querySelector('.pb .pb-main .pb-view');
  const aux = document.querySelector('.aux');
  const rr = (e) => e ? e.getBoundingClientRect() : null;
  const rm = rr(main), rt = rr(tree);
  return JSON.stringify({
    hasPb: !!pb, hasMain: !!main, hasTree: !!tree, hasVh: !!vh, hasView: !!view,
    main: rm ? {x: Math.round(rm.left), w: Math.round(rm.width), h: Math.round(rm.height)} : null,
    tree: rt ? {x: Math.round(rt.left), w: Math.round(rt.width), h: Math.round(rt.height)} : null,
    vhParent: vh ? vh.parentElement.className : null,
    viewParent: view ? view.parentElement.className : null,
    vhH: vh ? Math.round(vh.getBoundingClientRect().height) : -1,
    viewH: view ? Math.round(view.getBoundingClientRect().height) : -1,
    auxW: aux ? Math.round(aux.getBoundingClientRect().width) : -1,
    head: (document.querySelector('.pb-head .pb-path') || {}).textContent || '',
    rows: Array.from(document.querySelectorAll('.pb-tree .trow')).map((e) => e.getAttribute('data-name')),
  });
})()"""

# ---------------------------------------------------------------- 树行的点击坐标
JS_ROW_POS = """(() => {
  const el = document.querySelector('.pb-tree .trow[data-name="%s"]');
  if (!el) return null;
  const r = el.getBoundingClientRect();
  return {x: Math.round(r.left + 40), y: Math.round(r.top + r.height / 2),
          h: Math.round(r.height), vis: r.width > 0 && r.height > 0};
})()"""

# ---------------------------------------------------------------- 预览区内容（代码/图片/markdown/文本）
JS_VIEW = """(() => {
  const view = document.querySelector('.pb .pb-main .pb-view');
  if (!view) return null;
  const img = view.querySelector('img.pb-img');
  const h = view.querySelector('.md-h1, .md-h2, .md-h');
  return JSON.stringify({
    cls: view.className,
    text: (view.innerText || '').slice(0, 300),
    lines: view.querySelectorAll('.ln').length,
    img: img ? {w: img.naturalWidth, h: img.naturalHeight,
                src: (img.getAttribute('src') || '').slice(0, 160),
                complete: img.complete} : null,
    mdH: h ? h.textContent : null,
    mdList: view.querySelectorAll('.md-list li').length,
    gap: (document.querySelector('.pb-gap') || {}).innerText || '',
  });
})()"""

# ---------------------------------------------------------------- 切到辅助区「项目浏览」页签
# 🔴 v1.34.3：辅助区默认页签改成了「任务步骤」⇒ 本闸门必须显式点页签，
#    不能依赖「项目浏览默认可见」这个默认值（默认值会变，测试要稳）。
JS_CLICK_BROWSER_TAB = """(() => {
  const t = document.querySelector('[data-aux="browser"]');
  if (!t) return 'no-tab';
  t.click();
  return 'ok';
})()"""

# ---------------------------------------------------------------- 左栏会话行（按 React props 里的 conversation_id 认人）
JS_RAIL = """(() => {
  const out = [];
  document.querySelectorAll('.z-it').forEach((e) => {
    const key = Object.keys(e).find((k) => k.startsWith('__reactFiber$')
      || k.startsWith('__reactInternalInstance$'));
    let cid = '', fiber = key ? e[key] : null;
    for (let d = 0; fiber && d < 12; d++) {
      const p = fiber.memoizedProps;
      if (p && p.s && p.s.conversation_id) { cid = p.s.conversation_id; break; }
      fiber = fiber.return;
    }
    const r = e.getBoundingClientRect();
    out.push({cid: cid, title: e.getAttribute('title') || '',
              x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2)});
  });
  return JSON.stringify(out);
})()"""

// selftest-markdown.mjs —— 对话区 Markdown 解析的纯函数自检
//
// 覆盖：
const { parseMarkdown, parseInline, isBlankMarkdown } =
  await import('./src/lib/markdown.js')
// 🔴 **渲染层也要验**：解析对了不代表 Markdown.jsx 真的出 <table> ——
//    前端改版把渲染层改坏时解析照样对 ⇒ L2 只测解析会假绿。
// --jsx=automatic（esbuild 参数）：项目里只有 main.jsx import React，jsx 文件都不 import
//    ⇒ 打包 jsx 必须用新转换，否则 React is not defined。
const { createElement } = await import('react')
const { renderToStaticMarkup } = await import('react-dom/server')
const { default: Markdown } = await import('./src/components/zone/shared/Markdown.jsx')

let passed = 0
let failed = 0

function check(name, actual, expected) {
  const a = JSON.stringify(actual)
  const e = JSON.stringify(expected)
  if (a === e) {
    passed++
    console.log(`PASS  ${name}`)
  } else {
    failed++
    console.log(`FAIL  ${name}  ⇒ 实际 ${a} / 期望 ${e}`)
  }
}

// 把块树压成可比较的形状：type + 关键字段。
function shape(blocks) {
  return blocks.map((b) => {
    if (b.t === 'h') return `h${b.level}`
    if (b.t === 'code') return `code:${b.lang}`
    if (b.t === 'ul' || b.t === 'ol') return `${b.t}:${b.items.length}`
    if (b.t === 'quote') return `quote:${b.blocks.length}`
    if (b.t === 'table') return `table:${b.rows.length}`
    if (b.t === 'hr') return 'hr'
    return 'p'
  })
}

console.log('=== 1 基本块型 ===')
check('标题 + 段落', shape(parseMarkdown('# 标题\n\n正文')), ['h1', 'p'])
check('h2~h6 层级', shape(parseMarkdown('## 二\n\n### 三\n\n#### 四\n\n##### 五\n\n###### 六')),
  ['h2', 'h3', 'h4', 'h5', 'h6'])
check('两段（空行分隔）', shape(parseMarkdown('一\n\n二')), ['p', 'p'])
check('分隔线', shape(parseMarkdown('前\n\n---\n\n后')), ['p', 'hr', 'p'])
check('无序列表 2 项', shape(parseMarkdown('- 一\n- 二')), ['ul:2'])
check('有序列表 3 项', shape(parseMarkdown('1. 一\n2. 二\n3. 三')), ['ol:3'])
check('引用块', shape(parseMarkdown('> 引文\n> 第二行')), ['quote:1'])

console.log('=== 2 代码块 ===')
check('围栏代码块', shape(parseMarkdown('```js\nconst a = 1\n```')), ['code:js'])
check('代码块内容', parseMarkdown('```js\nconst a = 1\n```')[0].v, 'const a = 1')
check('未闭合围栏：剩余全算代码（流式）', parseMarkdown('```py\nprint(1)\nprint(2)')[0].v,
  'print(1)\nprint(2)')
check('未闭合围栏无语言标注', parseMarkdown('```\nplain')[0].lang, '')

console.log('=== 3 行内元素 ===')
check('粗体', parseInline('a **b** c').map((n) => n.t), ['text', 'strong', 'text'])
check('粗体内容', parseInline('a **b** c')[1].kids.map((n) => n.v), ['b'])
check('斜体', parseInline('a *b* c').map((n) => n.t), ['text', 'em', 'text'])
check('行内代码', parseInline('a `b` c').map((n) => n.t), ['text', 'code', 'text'])
check('链接', parseInline('见 [文档](http://x) 吧').map((n) => n.t), ['text', 'link', 'text'])
check('链接地址', parseInline('[d](http://x)')[0].href, 'http://x')
check('代码块内的 * 不解析', parseMarkdown('```\na * b * c\n```')[0].v, 'a * b * c')

console.log('=== 4 🔴 流式：未闭合标记按普通文本（不吞内容）===')
check('未闭合 ** 走普通文本', parseInline('**重要').map((n) => n.t), ['text'])
check('未闭合 ** 内容完整保留', parseInline('**重要')[0].v, '**重要')
check('未闭合 ` 走普通文本', parseInline('a `b').map((n) => n.t), ['text'])
check('未闭合 ` 内容完整保留', parseInline('a `b')[0].v, 'a `b')
check('未闭合 [ 走普通文本', parseInline('[abc').map((n) => n.t), ['text'])
check('半截粗体闭合后才变粗体', parseInline('**重要**').map((n) => n.t), ['strong'])

console.log('=== 5 坏输入不炸 ===')
check('null', shape(parseMarkdown(null)), [])
check('数字按文本处理（不炸）', shape(parseMarkdown(42)), ['p'])
check('空串', shape(parseMarkdown('')), [])
check('isBlankMarkdown', [isBlankMarkdown(''), isBlankMarkdown('  '), isBlankMarkdown('x')], [true, true, false])

console.log('=== 6 表格（GFM 口径）===')
const TB = '| 日期 | 天气 |\n|---|---|\n| 21日 | 多云 |\n| 22日 | 晴 |'
check('表头+分隔+2 数据行', shape(parseMarkdown(TB)), ['table:2'])
check('表头单元格文本', parseMarkdown(TB)[0].head.map((c) => c.map((n) => n.v).join('')), ['日期', '天气'])
check('数据行单元格文本', parseMarkdown(TB)[0].rows.map((r) => r.map((c) => c.map((n) => n.v).join(''))),
  [['21日', '多云'], ['22日', '晴']])
check('列对齐（:--- / :---: / ---:）',
  parseMarkdown('| a | b | c |\n|:---|:---:|---:|\n| 1 | 2 | 3 |')[0].align, ['l', 'c', 'r'])
check('无冒号 = 不设对齐', parseMarkdown('| a |\n|---|\n| 1 |')[0].align, [null])
check('表格前后是段落', shape(parseMarkdown('前\n\n' + TB + '\n\n后')), ['p', 'table:2', 'p'])
check('表头行以 | 开头时列数不符 = 不是表格（GFM）',
  shape(parseMarkdown('| a | b | c |\n|---|---|\n| 1 | 2 |')), ['p'])
check('没有分隔行 = 不是表格（段落）', shape(parseMarkdown('| a | b |\n正文')), ['p'])
check('流式：只有表头行还没到分隔行 = 段落（不吞内容）', shape(parseMarkdown('| a | b |')), ['p'])
check('表头行前有文字（前缀单独成段）',
  shape(parseMarkdown('如下：| a | b |\n|---|---|')), ['p', 'table:0'])
check('前缀文字原样保留',
  parseMarkdown('如下：| a | b |\n|---|---|')[0].kids.map((n) => n.v), ['如下：'])
check('表格：单元格内照常走行内标记',
  parseMarkdown('| **粗** | `码` |\n|---|---|\n| x | y |')[0].head.map((c) => c.map((n) => n.t)),
  [['strong'], ['code']])
check('表格：行内代码里的竖线不拆单元格',
  parseMarkdown('| `a|b` |\n|---|\n| x |')[0].head[0].map((n) => n.v), ['a|b'])
check('表格：\\| 是转义竖线',
  parseMarkdown('| a\\|b |\n|---|\n| x |')[0].head[0].map((n) => n.v), ['a|b'])
check('表格：无竖线的行结束表格（后面是段落）',
  shape(parseMarkdown('| a |\n|---|\n| 1 |\n普通文字')), ['table:1', 'p'])
check('表格：数据行少了列补空',
  parseMarkdown('| a | b |\n|---|---|\n| 1 |')[0].rows[0].map((c) => c.map((n) => n.v).join('')), ['1', ''])
check('表格：没有竖线的表头不成立', shape(parseMarkdown('表头\n|---\n| 1 |')), ['p'])

console.log('=== 7 渲染层：Markdown.jsx 出 <table> ===')
const T_LEAD = '下面是未来几天的天气。'
const T_TAIL = '表格结束。'
const T_TB = '| 日期 | 天气 | 气温 | 风力 |\n' +
             '|:---|:---:|---:|---|\n' +
             '| 21日 今天 | 多云转晴 | 20 / 8℃ | 3-4 级 |\n' +
             '| 22日 周二 | 多云 | 19 / 11℃ | 3-4 级 |\n' +
             '| 24日 周六 | 晴转多云 | 22 / 17℃ | — |'
const T_HTML = renderToStaticMarkup(
  createElement(Markdown, { text: `${T_LEAD}\n\n${T_TB}\n\n${T_TAIL}` }))
const nTh = (T_HTML.match(/<th[\s>]/g) || []).length
const nTd = (T_HTML.match(/<td[\s>]/g) || []).length
check('渲染出 <table>', T_HTML.includes('<table') && T_HTML.includes('</table>'), true)
check('表头 <th> × 4', nTh, 4)
check('数据单元格 <td> × 12（3 行 × 4 列）', nTd, 12)
check('表头文本进了 HTML', T_HTML.includes('日期') && T_HTML.includes('风力'), true)
check('数据行文本进了 HTML', T_HTML.includes('多云转晴') && T_HTML.includes('20 / 8℃'), true)
check('列对齐类上了（l/c/r）',
  T_HTML.includes('md-a-l') && T_HTML.includes('md-a-c') && T_HTML.includes('md-a-r'), true)
check('表格前后段落还在', T_HTML.includes(T_LEAD) && T_HTML.includes(T_TAIL), true)
check('表格是独立块（.md-table-wrap 夹在两个 p.md-p 之间）',
  /class="md-p"[\s\S]*md-table-wrap[\s\S]*class="md-p"/.test(T_HTML), true)

console.log('=== 8 v1.33.0 新增：代码高亮 + mermaid 围栏 ===')
// 代码围栏 ⇒ highlight.js 高亮（<code class="hljs"> + hljs-* 类名）
const H_HTML = renderToStaticMarkup(
  createElement(Markdown, { text: '```js\nconst a = 1\n```' }))
check('代码围栏出 <code class="hljs">', H_HTML.includes('class="hljs"'), true)
check('js 代码被高亮（有 hljs-keyword）', H_HTML.includes('hljs-keyword'), true)
check('高亮结果已转义（不把 < 当标签注入）',
  !H_HTML.includes('<script'), true)
// 未知语言 ⇒ 退回纯文本（不假装高亮，不报错）
const U_HTML = renderToStaticMarkup(
  createElement(Markdown, { text: '```nosuchlang\nhello\n```' }))
check('未注册语言退回纯文本代码块',
  U_HTML.includes('<pre') && U_HTML.includes('hello'), true)
check('未注册语言不高亮（无 hljs-keyword）', U_HTML.includes('hljs-keyword'), false)
// mermaid 围栏 ⇒ MermaidBlock（SSR 不跑 effect ⇒ 显示「图表渲染中…」占位，不空块）
const M_HTML = renderToStaticMarkup(
  createElement(Markdown, { text: '```mermaid\ngraph TD;A-->B;\n```' }))
check('mermaid 围栏出 .md-mermaid 容器', M_HTML.includes('md-mermaid'), true)
check('mermaid 围栏不落成普通代码块', M_HTML.includes('class="hljs"'), false)
check('mermaid 渲染中有占位（SSR 不空块）', M_HTML.includes('图表渲染中'), true)
check('mermaid 工具条在（带 +/- 缩放）',
  M_HTML.includes('md-mermaid-tools') && M_HTML.includes('放大') && M_HTML.includes('缩小'), true)

console.log('=== 9 🔴 流式 mermaid：围栏闭合才出图（半截源码不报红框）===')
// 解析层：代码块带 closed 标记（未闭合 = false）。
check('未闭合围栏 closed=false', parseMarkdown('```mermaid\ngraph TD;\n')[0].closed, false)
check('闭合围栏 closed=true', parseMarkdown('```mermaid\ngraph TD;\n```')[0].closed, true)
check('普通代码块也标 closed=true', parseMarkdown('```js\nx\n```')[0].closed, true)
// 渲染层：未闭合 ⇒ 只出占位（不调 mermaid ⇒ 不会有「mermaid 渲染失败」红框）。
const M_OPEN = renderToStaticMarkup(
  createElement(Markdown, { text: '```mermaid\ngraph TD;\nA-->B;\n' }))
check('未闭合 mermaid 不出图容器', M_OPEN.includes('md-mermaid-canvas'), false)
check('未闭合 mermaid 不报渲染失败（无红框）', M_OPEN.includes('渲染失败'), false)
check('未闭合 mermaid 出占位', M_OPEN.includes('图表生成中'), true)
check('未闭合 mermaid 保留源码（不吞内容）', M_OPEN.includes('graph TD'), true)
// 闭合 ⇒ 照旧走 mermaid（SSR 下是渲染中占位）。
const M_DONE = renderToStaticMarkup(
  createElement(Markdown, { text: '```mermaid\ngraph TD;\nA-->B;\n```' }))
check('闭合 mermaid 出图容器', M_DONE.includes('md-mermaid'), true)
check('闭合 mermaid 不出未闭合占位', M_DONE.includes('图表生成中'), false)
check('闭合 mermaid 走渲染中占位', M_DONE.includes('图表渲染中'), true)

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)

// 跑法（webui 目录下，两步；与 selftest-toollog.mjs 同款）：
//   ./node_modules/.bin/esbuild selftest-markdown.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/markdown_selftest.bundle.mjs && node tmp/markdown_selftest.bundle.mjs
//
//   1) 标题 / 段落 / 粗体 / 斜体 / 行内代码 / 链接
//   2) 代码块（围栏 + 语言标注）与**未闭合围栏**（流式：剩余全算代码）
//   3) 有序 / 无序列表、引用块、分隔线
//   4) 🔴 流式约定：未闭合的 ** 与 ` 按普通文本渲染（不吞内容、不抛异常）
//   5) 坏输入（null / 数字 / 空串）不炸
//   6) 表格（GFM 口径：表头 + 分隔行 + 数据行；列数须一致；对齐；行内标记；转义竖线）
//   9) 🔴 流式 mermaid：围栏未闭合 ⇒ 只出占位（半截源码不丢给 mermaid ⇒ 不报红框）

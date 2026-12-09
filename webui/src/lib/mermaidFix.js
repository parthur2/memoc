// mermaidFix.js —— mermaid 源码的**自动兼容**改写（不改用户的 md 文件本身）。
// 🔴 使用口径：**只在第一次渲染失败之后才改写**（合法的 mermaid 一个字都不动 ⇒ 零回归风险）。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
const UNSAFE = /[()[\]{}|"]/

// 形状：开标记 → 闭标记。
//   pair    = 用哪对括号做配对计数（决定标签内容到哪儿为止）；
//   depth   = 开标记里含几个 pair 的开字符（`((` 是 2 个 `(` ⇒ 起始深度 2）；
//   closeFrom= 闭标记的**第一个**字符相对配对计数终点的偏移：
//              0 = 终点就是闭标记的最后一个字符（`[`…`]`、`[(`…`)]`）；
//             -1 = 终点是闭标记的**前一个**字符（`((`…`))`、`[[`…`]]`、`[/`…`/]`）。
//   顺序即优先级：多字符标记必须排在单字符前面。
const SHAPES = [
  { open: '[(', pair: '()', depth: 1, close: ')]', closeFrom: 0 },
  { open: '([', pair: '[]', depth: 1, close: '])', closeFrom: 0 },
  { open: '((', pair: '()', depth: 2, close: '))', closeFrom: -1 },
  { open: '[[', pair: '[]', depth: 2, close: ']]', closeFrom: -1 },
  { open: '{{', pair: '{}', depth: 2, close: '}}', closeFrom: -1 },
  { open: '[/', pair: '[]', depth: 1, close: '/]', closeFrom: -1 },
  { open: '[\\', pair: '[]', depth: 1, close: '\\]', closeFrom: -1 },
  { open: '[', pair: '[]', depth: 1, close: ']', closeFrom: 0 },
  { open: '{', pair: '{}', depth: 1, close: '}', closeFrom: 0 },
  { open: '(', pair: '()', depth: 1, close: ')', closeFrom: 0 },
  { open: '>', pair: '[]', depth: 1, close: ']', closeFrom: 0 },
]

// 节点 id 的字符（形状开标记必须紧跟在它后面，否则不是节点标签）。
const ID_CHAR = /[A-Za-z0-9_一-鿿-]/

// 双引号字符串：跳过（里面的方括号不是标签）。
function skipString(src, from) {
  let j = from + 1
  while (j < src.length) {
    if (src[j] === '\\') { j += 2; continue }
    if (src[j] === '"') return j + 1
    j += 1
  }
  return src.length
}

// 在位置 i 上匹配形状开标记（长标记优先）。
function matchShape(src, i) {
  for (const s of SHAPES) {
    if (src.startsWith(s.open, i)) return s
  }
  return null
}

// 找到标签内容的结束位置（返回闭标记**最后一个**字符的下标）；找不到返回 -1。
//   🔴 必须按括号**配对**计数，不能用 indexOf —— 内容里本来就可能有括号
//      （比如 `A((x(y)))` 的内容是 `x(y)`，用 indexOf 会把内容里的 `)` 当成闭标记 ⇒ 标签被截断）。
function findClose(src, from, shape) {
  const openCh = shape.pair[0]
  const closeCh = shape.pair[1]
  let depth = shape.depth
  for (let j = from; j < src.length; j++) {
    const c = src[j]
    if (c === openCh) depth += 1
    else if (c === closeCh) {
      depth -= 1
      if (depth === 0) return j
    }
  }
  return -1
}

// 这个标签内容要不要加引号？（已经加了引号的、或没有风险字符的 ⇒ 不用动）
function needsQuote(content) {
  if (!content) return false
  if (content.length >= 2 && content.startsWith('"') && content.endsWith('"')) return false
  return UNSAFE.test(content)
}

// 源码 → 自动兼容后的源码。返回 { code, fixed }（fixed = 改写了几处标签）。
export function fixMermaidSource(code) {
  const src = String(code || '')
  let out = ''
  let i = 0
  let fixed = 0
  while (i < src.length) {
    const ch = src[i]
    if (ch === '"') {
      const j = skipString(src, i)
      out += src.slice(i, j)
      i = j
      continue
    }
    const shape = matchShape(src, i)
    if (shape && i > 0 && ID_CHAR.test(src[i - 1])) {
      const end = findClose(src, i + shape.open.length, shape)
      if (end > 0) {
        const closerStart = end + shape.closeFrom
        const content = src.slice(i + shape.open.length, closerStart)
        if (needsQuote(content)) {
          out += shape.open + '"' + content.replace(/"/g, '#quot;') + '"' + shape.close
          i = closerStart + shape.close.length
          fixed += 1
          continue
        }
      }
    }
    out += ch
    i += 1
  }
  return { code: out, fixed }
}

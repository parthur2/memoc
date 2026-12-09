// markdown.js —— 轻量 Markdown 解析（对话气泡用）
// 🔴 流式约定：**未闭合的标记按普通文本渲染**（不吞掉后面的内容）。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
const MAX_INLINE_DEPTH = 4

// 行内代码 `xxx`（代码内不做任何其它解析）。
function parseCodeSpan(src, i) {
  if (src[i] !== '`') return null
  const end = src.indexOf('`', i + 1)
  if (end > i) {
    return { node: { t: 'code', v: src.slice(i + 1, end) }, next: end + 1 }
  }
  return null
}

// 粗体 **xxx** / __xxx__。
function parseStrong(src, i, depth) {
  const ch = src[i]
  if ((ch === '*' || ch === '_') && src[i + 1] === ch) {
    const marker = ch + ch
    const end = src.indexOf(marker, i + 2)
    if (end > i + 1) {
      return {
        node: { t: 'strong', kids: parseInline(src.slice(i + 2, end), depth + 1) },
        next: end + 2,
      }
    }
  }
  return null
}

// 斜体 *xxx* / _xxx_。
function parseEm(src, i, depth) {
  const ch = src[i]
  if (ch === '*' || ch === '_') {
    const end = src.indexOf(ch, i + 1)
    if (end > i + 1) {
      return { node: { t: 'em', kids: parseInline(src.slice(i + 1, end), depth + 1) }, next: end + 1 }
    }
  }
  return null
}

// 链接 [文字](地址)。
function parseLink(src, i, depth) {
  if (src[i] === '[') {
    const close = src.indexOf(']', i + 1)
    if (close > i && src[close + 1] === '(') {
      const end = src.indexOf(')', close + 2)
      if (end > close) {
        return {
          node: {
            t: 'link',
            href: src.slice(close + 2, end).trim(),
            kids: parseInline(src.slice(i + 1, close), depth + 1),
          },
          next: end + 1,
        }
      }
    }
  }
  return null
}

// 解析一段行内文本 → 行内节点数组。
export function parseInline(text, depth = 0) {
  const out = []
  let buf = ''
  let i = 0
  const src = String(text == null ? '' : text)

  const flush = () => {
    if (buf) {
      out.push({ t: 'text', v: buf })
      buf = ''
    }
  }

  while (i < src.length) {
    const ch = src[i]
    const hit = parseCodeSpan(src, i)
      || parseStrong(src, i, depth)
      || parseEm(src, i, depth)
      || parseLink(src, i, depth)
    if (hit) {
      flush()
      out.push(hit.node)
      i = hit.next
      continue
    }

    buf += ch
    i += 1
  }

  flush()
  return out
}


// 行首是列表项？返回 { ordered, indent } 或 null。
function listMarkerOf(line) {
  const unordered = /^[-*+]\s+(.*)$/.exec(line)
  if (unordered) return { ordered: false, indent: line.length - unordered[1].length, text: unordered[1] }
  const ordered = /^(\d+)[.)]\s+(.*)$/.exec(line)
  if (ordered) return { ordered: true, indent: line.length - ordered[2].length, text: ordered[2] }
  return null
}

// ---- 表格（GFM 口径）----
// 表格 = 「表头行」+「分隔行」+ 若干「数据行」：
// 🔴 竖线是分隔符，所以额外处理两种例外：行内代码里的 `a|b` 不拆；`\|` 是转义的竖线。
function splitTableRow(line) {
  //   分隔行：每个单元格只由 `-` 和可选的 `:` 组成（`:---` 左 / `---:` 右 / `:---:` 中）；
  //   单元格数必须与表头行一致，否则不算表格（GFM 同口径）。
  // 单元格内照常走行内标记（**粗体** / `代码` / [链接]…）。
  const src = String(line == null ? '' : line).trim()
  const cells = []
  let cur = ''
  let i = src[0] === '|' ? 1 : 0
  for (; i < src.length; i++) {
    const ch = src[i]
    if (ch === '\\' && src[i + 1] === '|') {
      cur += '|'
      i += 1
      continue
    }
    if (ch === '`') {
      const end = src.indexOf('`', i + 1)
      if (end > i) {
        cur += src.slice(i, end + 1)
        i = end
        continue
      }
    }
    if (ch === '|') {
      cells.push(cur.trim())
      cur = ''
      continue
    }
    cur += ch
  }
  if (cur.trim()) cells.push(cur.trim())
  return cells
}

// 一组单元格是不是「分隔行」？（每格只由 - 和可选冒号组成）
function isDelimCells(cells) {
  if (!cells.length) return false
  return cells.every((c) => /^:?-+:?$/.test(c.trim()))
}

// 分隔行某格 → 对齐方式。
function alignOf(cell) {
  const s = String(cell == null ? '' : cell).trim()
  const left = s.startsWith(':')
  const right = s.endsWith(':')
  if (left && right) return 'c'
  if (right) return 'r'
  if (left) return 'l'
  return null
}

// 第 i 行起能不能构成表格头？成功返回 { head, align, prefix }，失败返回 null。
// 🔴 prefix：表头行第一个 `|` 之前有文字时（模型常输出「如下：| 列1 | 列2」），
//    那一段不是单元格而是前缀 —— 单独成段保留，表格按剩下的列解析。
function tableHeadAt(lines, i) {
  const headLine = lines[i]
  if (!headLine || headLine.indexOf('|') < 0) return null
  const delimLine = lines[i + 1]
  if (delimLine === undefined) return null
  const delimCells = splitTableRow(delimLine)
  if (!isDelimCells(delimCells)) return null
  let headCells = splitTableRow(headLine)
  let prefix = ''
  // 🔴 前缀规则**只**在表头行不以 `|` 开头时生效：那种行第一个 `|` 之前是文字（不是单元格）。
  //    若表头行本来就以 `|` 开头，列数对不上就是「不是表格」（GFM 口径），不做前缀兜底。
  const startsWithPipe = headLine.trim().charAt(0) === '|'
  if (!startsWithPipe && headCells.length === delimCells.length + 1) {
    prefix = headCells[0]
    headCells = headCells.slice(1)
  }
  if (headCells.length !== delimCells.length) return null
  return { head: headCells, align: delimCells.map(alignOf), prefix }
}

// 一行是不是「块起始」？块起始不能并进段落。
// 🔴 收「数组 + 下标」而不是单行：表格要靠**下一行**的分隔行才能确认，
//    单行判据会把表格并进上一段 ⇒ 表格永远渲染不出来。
function isBlockStart(lines, i) {
  const line = lines[i]
  if (isFenceStart(line)) return true
  if (/^#{1,6}\s+/.test(line)) return true
  if (/^(-{3,}|\*{3,}|_{3,})\s*$/.test(line)) return true
  if (/^>\s?/.test(line)) return true
  if (tableHeadAt(lines, i)) return true
  return !!listMarkerOf(line)
}

// 标题（# ~ ######）：返回该块与下一行的行号。
function readHeading(lines, i) {
  const head = /^(#{1,6})\s+(.*)$/.exec(lines[i])
  if (!head) return null
  return {
    blocks: [{ t: 'h', level: head[1].length, kids: parseInline(head[2]) }],
    next: i + 1,
  }
}

// 分隔线（--- / *** / ___）。
function readRule(lines, i) {
  if (!/^(-{3,}|\*{3,}|_{3,})\s*$/.test(lines[i])) return null
  return { blocks: [{ t: 'hr' }], next: i + 1 }
}

// 引用块（> 开头，内部递归解析）。
function readQuote(lines, i) {
  if (!/^>\s?/.test(lines[i])) return null
  const inner = []
  let j = i
  while (j < lines.length && /^>\s?/.test(lines[j])) {
    inner.push(lines[j].replace(/^>\s?/, ''))
    j += 1
  }
  return { blocks: [{ t: 'quote', blocks: parseMarkdown(inner.join('\n')) }], next: j }
}

// 表格（表头行 + 分隔行 + 数据行；GFM 口径）。
function readTable(lines, i) {
  const th = tableHeadAt(lines, i)
  if (!th) return null
  const blocks = []
  if (th.prefix) blocks.push({ t: 'p', kids: parseInline(th.prefix) })
  const rows = []
  let j = i + 2
  while (j < lines.length) {
    const line = lines[j]
    // 空行 ⇒ 表结束
    if (!line.trim()) break
    // 没有竖线 ⇒ 表结束
    if (line.indexOf('|') < 0) break
    // 撞上别的块 ⇒ 表结束
    if (isBlockStart(lines, j)) break
    const cells = splitTableRow(line)
    const row = []
    for (let c = 0; c < th.head.length; c++) row.push(parseInline(cells[c] || ''))
    rows.push(row)
    j += 1
  }
  blocks.push({
    t: 'table',
    head: th.head.map((c) => parseInline(c)),
    align: th.align,
    rows,
  })
  return { blocks, next: j }
}

// 列表（连续同类项算一个列表）。
function readList(lines, i) {
  const mark = listMarkerOf(lines[i])
  if (!mark) return null
  const items = []
  const ordered = mark.ordered
  let j = i
  while (j < lines.length) {
    const m = listMarkerOf(lines[j])
    if (!m || m.ordered !== ordered) break
    items.push(parseInline(m.text))
    j += 1
  }
  return { blocks: [{ t: ordered ? 'ol' : 'ul', items }], next: j }
}

// 段落（连续非块起始行）。
function readParagraph(lines, i) {
  const para = []
  let j = i
  while (j < lines.length && lines[j].trim() && !isBlockStart(lines, j)) {
    para.push(lines[j])
    j += 1
  }
  return { blocks: [{ t: 'p', kids: parseInline(para.join('\n')) }], next: j }
}

// 解析整段文本 → 块节点数组。
export function parseMarkdown(text) {
  const src = String(text == null ? '' : text)
  const lines = src.split(/\r\n|\r|\n/)
  const blocks = []
  let i = 0

  while (i < lines.length) {
    const line = lines[i]

    // 空行 → 跳过
    if (!line.trim()) {
      i += 1
      continue
    }

    const hit = readCodeBlock(lines, i)
      || readHeading(lines, i)
      || readRule(lines, i)
      || readQuote(lines, i)
      || readTable(lines, i)
      || readList(lines, i)
      || readParagraph(lines, i)
    if (hit) {
      for (const b of hit.blocks) blocks.push(b)
      i = hit.next
      continue
    }
  }

  return blocks
}

// 整段文本是否「只有空白」——调用方用它决定要不要渲染空容器。
export function isBlankMarkdown(text) {
  return !String(text == null ? '' : text).trim()
}

// —— 代码块围栏（```）判定 ——
//   ⚠️ 这几处判定都含 ``` 正则；部分静态扫描工具会把 ``` 当成模板串起点，
//   所以围栏判定集中放在文件末尾（readCodeBlock 在 isFenceStart 之前）。
function readCodeBlock(lines, i) {
  const fence = /^```\s*([A-Za-z0-9_+\-]*)\s*$/.exec(lines[i])
  if (!fence) return null
  const body = []
  let j = i + 1
  while (j < lines.length && !/^```\s*$/.test(lines[j])) {
    body.push(lines[j])
    j += 1
  }
  // 🔴 未闭合的围栏 ⇒ 剩余全部算代码（流式下这正是我们要的），**且** closed=false。
  //    渲染层据此判断「源码还没写完」：mermaid 围栏只出占位、不丢给 mermaid 解析
  //    （半截源码必然解析失败 ⇒ 满屏红框）；围栏闭合后自动切真图。
  const closed = j < lines.length
  // 吃掉收尾的 ```
  if (closed) j += 1
  return {
    blocks: [{ t: 'code', lang: fence[1] || '', v: body.join('\n'), closed }],
    next: j,
  }
}

// 行首是不是代码块围栏（``` 开头）？
function isFenceStart(line) {
  return /^```/.test(line)
}

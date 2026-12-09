// sectionParse.js —— `<section tp=tasksteps>` 前端解析（与后端 src/agent/llm/section_parse.cpp **严格同口径**）
// 🔴 两种形态（用户 2026-10-17：按模型名切 XML / JSON，见后端 llm/section_protocol.h）：
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export const STATUS_VALUES = ['pending', 'running', 'ignored', 'done', 'failed']

// 状态原文 → 规范值：仅认 5 个规范字面量，其余一律 pending（**不做别名映射**）。
export function normalizeStatus(raw) {
  return STATUS_VALUES.includes(raw) ? raw : 'pending'
}

function isWs(c) {
  return c === ' ' || c === '\t' || c === '\n' || c === '\r'
}

function skipWs(body, pos) {
  let i = pos
  while (i < body.length && isWs(body[i])) i++
  return i
}

function readToken(body, pos) {
  let i = pos
  while (i < body.length && !isWs(body[i]) && body[i] !== '=') i++
  return i
}

// ASCII 标识符起头（属性 key 的合法首字符；CJK / 数字 / 标点都不算）。
function isAsciiIdentStart(c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c === '_'
}

// ASCII 标识符续字符（字母 / 数字 / 下划线）。
function isAsciiIdentChar(c) {
  return isAsciiIdentStart(c) || (c >= '0' && c <= '9')
}

// 分隔符：空白（协议正确形态）或**非 ASCII 字符**（CJK / 全角标点 —— LLM 粘连时的真实现象）。
// 故意**不含** ASCII 字母/数字/半角标点：`for($i=1`、`a=b` 这类表达式里的 `k=` 不算边界。
function isSep(c) {
  return isWs(c) || c.charCodeAt(0) >= 0x80
}

// body[pos] 起是否为「下一个属性 key」的起点（后端 nextAttrAt 同口径，v1.15.2 B2）：
//   · key 必须是**纯 ASCII 标识符**（`[A-Za-z_][A-Za-z0-9_]*`）且紧跟 '=' ——
//     挡掉 `for($i=1` 这种「token 里混了半角标点又撞上 '='」的伪 key；
function isIdentToken(body, from, to) {
  //   · key 之前是分隔符（串首 / 空白 / 非 ASCII）—— 否则视为前一个 token 的内部。
  // 调用点只有一个：值扫描 `while (!nextAttrAt(body, j)) j++` ⇒ 扫描停在 key 起点，
  // 于是 `…021244）status=done` 的值止于 `）`，紧接着读到 key=`status`。
  for (let i = from; i < to; i++) if (!isAsciiIdentChar(body[i])) return false
  return true
}
function nextAttrAt(body, pos) {
  if (pos >= body.length) return false
  if (!isAsciiIdentStart(body[pos])) return false
  if (pos > 0 && !isSep(body[pos - 1])) return false
  const k = readToken(body, pos)
  return k < body.length && body[k] === '=' && isIdentToken(body, pos, k)
}

// `<tag …>` 的 `…` 部分 → [[key, value], …]（后端 splitAttrs 同口径）。
export function parseAttrs(body) {
  const out = []
  let i = 0
  while (i < body.length) {
    i = skipWs(body, i)
    if (i >= body.length) break
    const ks = i
    const ke = readToken(body, i)
    // 裸 token（无 '='）→ 跳过
    if (ke >= body.length || body[ke] !== '=') {
      i = ke
      while (i < body.length && !isWs(body[i])) i++
      continue
    }
    const key = body.slice(ks, ke)
    const vs = ke + 1
    let j = vs
    while (j < body.length && !nextAttrAt(body, j)) j++
    let ve = j
    // 裁掉与下一属性之间的分隔空白
    while (ve > vs && isWs(body[ve - 1])) ve--
    out.push([key, body.slice(vs, ve)])
    i = j
  }
  return out
}

// XML 实体还原（与 C++ cleanAttrValue 的 4 个实体一一对应；`&amp;` 必须最后替换，
// 否则 `&amp;lt;` 会被二次还原成 `<`）。
function unescapeXml(v) {
  return v
    .replace(/&lt;/g, '<')
    .replace(/&gt;/g, '>')
    .replace(/&quot;/g, '"')
    .replace(/&amp;/g, '&')
}

function attrOf(attrs, name) {
  for (const [k, v] of attrs) if (k === name) return unescapeXml(v)
  return ''
}

function toInt(s) {
  const n = parseInt(s, 10)
  return Number.isFinite(n) ? n : 0
}

// 单个 `<section …>…</section>` 原文 → { tp, steps: [{index,title,description,status}] }；无 tp → null。
export function parseSectionBlock(raw) {
  if (typeof raw !== 'string' || !raw) return null
  const s = raw.indexOf('<section')
  if (s < 0) return null
  const gt = raw.indexOf('>', s + 8)
  const body = gt < 0 ? raw.slice(s + 8) : raw.slice(s + 8, gt)
  const tp = attrOf(parseAttrs(body), 'tp')
  // 无 tp → 无效块
  if (!tp) return null
  const steps = []
  let pos = 0
  for (;;) {
    const st = raw.indexOf('<step', pos)
    if (st < 0) break
    const sgt = raw.indexOf('>', st + 5)
    // 畸形（无 '>'）→ 丢弃余部
    if (sgt < 0) break
    const at = parseAttrs(raw.slice(st + 5, sgt))
    steps.push({
      index: toInt(attrOf(at, 'index')),
      title: attrOf(at, 'title'),
      description: attrOf(at, 'description'),
      status: normalizeStatus(attrOf(at, 'status')),
    })
    const se = raw.indexOf('</step>', sgt)
    pos = se < 0 ? sgt + 1 : se + 7
  }
  return { tp, steps, raw }
}

// 便捷封装：只取 tp=tasksteps 的 step 列表（其它 tp / 空 → []）。StepFeed.jsx 的 StepCard 直接用。
export function parseTaskSteps(raw) {
  const b = parseSectionBlock(raw)
  if (!b || b.tp !== 'tasksteps') return []
  return b.steps
}

// ---- 正文里的 section 块切分（v1.15.1 需求 3：正文隐去 section 原文）----
//
// 与上面 parseSectionBlock 的区别：本函数只关心**位置**（把协议块连同内容整体从正文里摘出去），
// 不解析属性、不判 tp。
// 起始判定（与 C++ findBlockStart 同口径）：
//   · XML ：`<section` 后必须紧跟空白或 `>`（挡 `<sectionx>`；
//     注意后端 C++ 侧只判前缀、不判分隔符 —— 前端更严，是历史口径，保持不动）；
//   · JSON：`{` 后跳过空白是 `"section"` 或 `"tp"` 键，且其后是 `:`。
const SECTION_OPEN = '<section'
const SECTION_CLOSE = '</section>'

function isDelim(c) {
  return c === '>' || c === ' ' || c === '\t' || c === '\n' || c === '\r'
}
function sectionStartAt(s, from) {
  let i = s.indexOf(SECTION_OPEN, from)
  while (i >= 0) {
    const n = s[i + SECTION_OPEN.length]
    if (n !== undefined && isDelim(n)) return i
    i = s.indexOf(SECTION_OPEN, i + 1)
  }
  return -1
}

// JSON 协议块起点（`{"section":…}` / `{"tp":…}`）；只认顶层两个键，正文里别的 JSON 不误吞。
function jsonSectionStartAt(s, from) {
  let i = s.indexOf('{', from)
  while (i >= 0) {
    let p = i + 1
    while (p < s.length && isWs(s[p])) p++
    if (s[p] === '"') {
      const q = s.indexOf('"', p + 1)
      if (q > 0 && (s.slice(p + 1, q) === 'section' || s.slice(p + 1, q) === 'tp')) {
        let c = q + 1
        while (c < s.length && isWs(s[c])) c++
        if (s[c] === ':') return i
      }
    }
    i = s.indexOf('{', i + 1)
  }
  return -1
}

// 从 s[start] === '{' 起做括号平衡（字符串感知，转义按 2 字节跳过）。
// 返回匹配 '}' 之后的位置；未闭合 → -1（流式中 / 被截断）。
function jsonObjectEnd(s, start) {
  let depth = 0
  for (let i = start; i < s.length; i++) {
    const c = s[i]
    if (c === '"') {
      i++
      while (i < s.length) {
        if (s[i] === '\\') { i += 2; continue }
        if (s[i] === '"') break
        i++
      }
      continue
    }
    if (c === '{') depth++
    else if (c === '}') {
      depth--
      if (depth === 0) return i + 1
    }
  }
  return -1
}

// 下一个协议块起点（XML 或 JSON，取更早的那个）；无 → -1。
function blockStartAt(s, from) {
  const x = sectionStartAt(s, from)
  const j = jsonSectionStartAt(s, from)
  if (x < 0) return j
  if (j < 0) return x
  return Math.min(x, j)
}

// splitSections(text) → [{kind:'text'|'section', text}]
//   · 顺序即原文顺序；text 段是原文切片（不凭空改字）
//   · **未闭合**块（流式中 / 被截断）→ 吞到文末（与 tool_call 半截口径一致，
export function splitSections(text) {
  //     避免协议原文在正文里闪现）；闭合块结束于 `</section>` / 匹配的 `}` 之后
  //   · 认不出任何块时返回单个 text 段（等价原样透传，调用方零分支）
  const s = typeof text === 'string' ? text : ''
  const out = []
  let plain = 0
  let i = 0
  for (;;) {
    const at = blockStartAt(s, i)
    if (at < 0) break
    let end
    if (s[at] === '{') {
      const e = jsonObjectEnd(s, at)
      end = e < 0 ? s.length : e
    } else {
      const closeAt = s.indexOf(SECTION_CLOSE, at)
      end = closeAt < 0 ? s.length : closeAt + SECTION_CLOSE.length
    }
    if (at > plain) out.push({ kind: 'text', text: s.slice(plain, at) })
    out.push({ kind: 'section', text: s.slice(at, end) })
    i = end
    plain = i
  }
  if (plain < s.length) out.push({ kind: 'text', text: s.slice(plain) })
  return out.length ? out : [{ kind: 'text', text: s }]
}

// 去掉全部 section 块，只留正文 —— Conv.jsx 渲染气泡前先过这一层（需求 3：自动隐去）。
export function stripSections(text) {
  return splitSections(text)
    .filter((seg) => seg.kind === 'text')
    .map((seg) => seg.text)
    .join('')
}

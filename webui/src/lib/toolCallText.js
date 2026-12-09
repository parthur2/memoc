// toolCallText.js —— 把助手消息里的「工具调用协议文本」从正文里切出来（问题1）。
// 🔴 ④⑤ 之前**完全没人过滤**：后端剥离只在「原生 SSE tool_calls 为空」时才触发，
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export const TOOL_OPEN = '<tool_call>'
export const TOOL_CLOSE = '</tool_call>'

// 工具名：<function=file_write> 或 <function name="file_write"> 两种写法都收。
const FN_EQ = /<function\s*=\s*([A-Za-z0-9_.\-]+)/
const FN_NAME = /<function\s+name\s*=\s*["']?([A-Za-z0-9_.\-]+)["']?/

// 段落里提到的工具名（一个 tool_call 段内可能有多个 function，取前几个用于折叠头摘要）
function toolNames(seg) {
  const out = []
  const re = /<function\s*(?:=\s*([A-Za-z0-9_.\-]+)|name\s*=\s*["']?([A-Za-z0-9_.\-]+)["']?)/g
  let m
  while ((m = re.exec(seg))) {
    const n = m[1] || m[2]
    if (n && !out.includes(n)) out.push(n)
  }
  return out
}

// 行首判定已废止：库里的真形态是「正文。tool_call」——标签紧跟在正文后面、
// 同一行内（b55eeaed 会话实测），要求行首会把真数据整段漏掉。
// 改为「出现即折叠」：<tool_call> 是协议专用 token，正常行文里不会出现，
// 即使出现在散文里（极少见），折叠掉也不算错；相比漏掉真调用，这个取舍更安全。

// 从 pos 起找闭合标签；找不到返回 -1（半截形态）。
function findClose(s, from) {
  const i = s.indexOf(TOOL_CLOSE, from)
  return i < 0 ? -1 : i + TOOL_CLOSE.length
}

// 围栏形态：``` 之后（可带 tool_call / toolcall / xml 之类语言标记）必须紧跟 <tool_call>。
// 否则是普通代码块（如 ```js），让调用方按原文处理。
function tryFence(s, i) {
  if (!s.startsWith('```', i)) return null
  const nl = s.indexOf('\n', i + 3)
  const labelEnd = nl < 0 ? s.length : nl
  const label = s.slice(i + 3, labelEnd).trim().toLowerCase()
  const bodyStart = nl < 0 ? s.length : nl + 1
  // 围栏后必须马上是 tool_call 开标签（容忍前置空行）
  const openAt = s.indexOf(TOOL_OPEN, bodyStart)
  const between = openAt < 0 ? null : s.slice(bodyStart, openAt)
  const okOpen = openAt >= 0 && (between === null || between.trim() === '')
  if (!okOpen) return null
  const closeAt = findClose(s, openAt)
  const fenceClose = s.indexOf('```', closeAt < 0 ? openAt : closeAt)
  const end = fenceClose >= 0 ? fenceClose + 3 : (closeAt >= 0 ? closeAt : s.length)
  return {
    end,
    seg: s.slice(i, end),
    names: toolNames(s.slice(openAt, closeAt < 0 ? s.length : closeAt)),
  }
}

// ---------- JSON 形态（minimax 系）----------
// 与后端 src/agent/infra/llm/tool_text.cpp::jsonToolCall 同口径：
// 对象里同时有「工具名键」(name/function/action) 与「参数键」(arguments/parameters，且必须是对象)。
const JSON_NAME_KEYS = ['name', 'function', 'action']
const JSON_ARG_KEYS = ['arguments', 'parameters']
const JSON_NAME_RE = /"(?:name|function|action)"\s*:/
const JSON_ARG_RE = /"(?:arguments|parameters)"\s*:/

// 从 i（指向 '{'）做括号平衡扫描，返回该对象的结束下标（含 '}'）；未闭合返回 -1。
// 字符串感知：引号内的大括号不计，转义后的字符不计。
function matchJsonBrace(s, i) {
  let depth = 0
  let inStr = false
  let esc = false
  for (let j = i; j < s.length; j += 1) {
    const ch = s[j]
    if (inStr) {
      if (esc) esc = false
      else if (ch === '\\') esc = true
      else if (ch === '"') inStr = false
      continue
    }
    if (ch === '"') inStr = true
    else if (ch === '{') depth += 1
    else if (ch === '}') {
      depth -= 1
      if (depth === 0) return j
    }
  }
  return -1
}

function jsonToolName(obj) {
  if (!obj || typeof obj !== 'object' || Array.isArray(obj)) return ''
  for (const k of JSON_NAME_KEYS) {
    if (typeof obj[k] === 'string' && obj[k]) return obj[k]
  }
  return ''
}

function hasJsonArgs(obj) {
  if (!obj || typeof obj !== 'object') return false
  for (const k of JSON_ARG_KEYS) {
    const v = obj[k]
    if (v && typeof v === 'object' && !Array.isArray(v)) return true
  }
  return false
}

// 围栏形态：```json\n{…}\n``` —— 整段（含围栏）算一个工具调用片段。
// 只认「围栏里只有一个 JSON 工具调用」的情况；普通 ```js 代码块不动。
function jsonFenceSpan(s, start, end) {
  const before = s.slice(0, start)
  const after = s.slice(end)
  // 前面必须是围栏开行（``` 或 ```json），后面必须是围栏闭行
  const bLines = before.split('\n')
  const lastLine = (bLines[bLines.length - 1] || '').trim()
  const okOpen = lastLine === '```' || lastLine.toLowerCase() === '```json'
  if (!okOpen) return null
  const aTrim = after.replace(/^\s+/, '')
  if (!aTrim.startsWith('```')) return null
  const closeRel = aTrim.indexOf('\n')
  const closeLine = (closeRel < 0 ? aTrim : aTrim.slice(0, closeRel)).trim()
  if (closeLine !== '```') return null
  return { start, end: end + (closeRel < 0 ? aTrim.length : closeRel + 1) }
}

// 扫出正文里的 JSON 工具调用片段 → [{start, end, names}]
// 半截（流式中还没闭合）也认：从 '{' 到文末 —— 与 XML 的半截形态同口径。
function scanJsonToolCalls(s) {
  const out = []
  if (!s.includes('{')) return out
  if (!JSON_NAME_RE.test(s)) return out
  let i = 0
  while (i < s.length) {
    const at = s.indexOf('{', i)
    if (at < 0) break
    const end = matchJsonBrace(s, at)
    if (end < 0) {
      // 半截：未闭合且同时含工具名键与参数键 ⇒ 认作工具调用（吞到文末）。
      const tail = s.slice(at)
      if (JSON_NAME_RE.test(tail) && JSON_ARG_RE.test(tail)) {
        out.push({ start: at, end: s.length, names: [] })
      }
      break
    }
    const seg = s.slice(at, end + 1)
    let obj = null
    try { obj = JSON.parse(seg) } catch { obj = null }
    if (obj && hasJsonArgs(obj)) {
      const name = jsonToolName(obj)
      const fenced = jsonFenceSpan(s, at, end + 1)
      out.push(fenced
        ? { start: fenced.start, end: fenced.end, names: name ? [name] : [] }
        : { start: at, end: end + 1, names: name ? [name] : [] })
    }
    i = end + 1
  }
  return out
}

// XML 形态的协议片段 → [{start, end, names}]（与旧 splitToolCalls 的扫描口径逐字一致）
function collectXmlSpans(s) {
  const spans = []
  let i = 0
  while (i < s.length) {
    const fence = tryFence(s, i)
    if (fence) {
      spans.push({ start: i, end: fence.end, names: fence.names })
      i = fence.end
      continue
    }
    if (s.startsWith(TOOL_OPEN, i)) {
      const closeAt = findClose(s, i)
      const end = closeAt < 0 ? s.length : closeAt
      spans.push({
        start: i,
        end,
        names: toolNames(s.slice(i, closeAt < 0 ? s.length : closeAt)),
      })
      i = end
      continue
    }
    i += 1
  }
  return spans
}

// splitToolCalls(text) → [{kind:'text'|'tool', text, names?}]
//   · 顺序即原文顺序；不会凭空改字（text 段是原文切片）
//   · 识别不出任何东西时返回单个 text 段（等价于原样透传，调用方零分支）
export function splitToolCalls(text) {
  const s = typeof text === 'string' ? text : ''
  // XML 与 JSON 两套协议片段合并（按起点排序；重叠时取先出现的那个）
  const spans = collectXmlSpans(s).concat(scanJsonToolCalls(s)).sort((a, b) => a.start - b.start)
  const kept = []
  let lastEnd = -1
  for (const sp of spans) {
    if (sp.start < lastEnd) continue
    kept.push(sp)
    lastEnd = sp.end
  }
  if (!kept.length) return [{ kind: 'text', text: s }]
  const out = []
  let plainStart = 0
  for (const sp of kept) {
    if (sp.start > plainStart) out.push({ kind: 'text', text: s.slice(plainStart, sp.start) })
    out.push({ kind: 'tool', text: s.slice(sp.start, sp.end), names: sp.names })
    plainStart = sp.end
  }
  if (plainStart < s.length) out.push({ kind: 'text', text: s.slice(plainStart) })
  return out.length ? out : [{ kind: 'text', text: s }]
}

// 去掉全部工具调用段，只留正文 —— 给侧栏标题 / 预览用（它们只有一行，
// 塞进 XML 只会让人在列表里看到一堆协议标签）。口径与 splitToolCalls 完全一致，
// 不另写一套判断，免得两处判定漂移。
export function stripToolCalls(text) {
  return splitToolCalls(text)
    .filter((seg) => seg.kind === 'text')
    .map((seg) => seg.text)
    .join('')
}

// 折叠头标题：单个工具名直接写名；多个写「file_write +1」；一个都没有就写通用文案。
// 刻意不显示参数量 —— 界面上不出参数/输出（那是右栏与折叠展开后的内容）。
export function toolBlockTitle(names) {
  const list = (names || []).filter(Boolean)
  if (list.length === 1) return `工具调用 · ${list[0]}`
  if (list.length > 1) return `工具调用 · ${list[0]} +${list.length - 1}`
  return '工具调用'
}
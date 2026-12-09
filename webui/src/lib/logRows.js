// logRows.js —— Z2「日志」页的行模型：库里历史行 ↔ 进程内实时行的统一与合并（两边词表不同）。
// 🔴 DB_LOG_TYPES 必须显式列全（后端 types 缺省只有 tool/mcp），否则看不到 oplogs 与轮次正文。
// 详见 doc/development/2026-10-25_webui_lib_app_file_headers.md

export const DB_LOG_TYPES = ['tool', 'mcp', 'info', 'warn', 'error', 'other', 'think', 'content']
// 从库里取多少行（日志页的历史行上限；= 运行模型里 dbLogs 的容量）。
export const DB_LOG_MAX = 800

// 日志页**渲染**多少行（库内历史 + 实时合并后的上限，只留最新的）。
// 🔴 日志页始终挂载（靠 CSS display:none 切换）⇒ 行数太多会让每次事件都重绘整张表。
export const LOG_PAGE_MAX = 1000

// 库里 toolcalls.status ∈ done|error；实时行用 ok/error ⇒ 归一成 ok/error。
// 🔴 不归一的话「只看告警」会把成功的工具行也算成告警（'done' 既非 ok 也非 pending）。
function normStatus(raw, isTool) {
  const s = String(raw || '')
  if (isTool) return s === 'error' ? 'error' : 'ok'
  if (s === 'error') return 'error'
  if (s === 'loop') return 'loop'
  return 'ok'
}

// 库行 → 日志页行模型（形状与实时行一致：key/ts/round/log_type/status/content）。
// key 用 'hl' 前缀（history-log）：与实时行的 'l…' 不撞，且能被 runmodel 认成历史行。
export function dbLogsToLogRows(logs) {
  const rows = []
  const list = Array.isArray(logs) ? logs : []
  for (let i = 0; i < list.length; i += 1) {
    const log = list[i]
    if (!log) continue
    const type = String(log.log_type || '')
    const isTool = type === 'tool' || type === 'mcp'
    const name = isTool ? String(log.tool_name || '') : ''
    // 工具目标 = 后端算好的 target（协议口径：path / cmd / 调度工具的 title）。
    const target = isTool ? String(log.target || '') : ''
    rows.push({
      key: `hl${i}`,
      ts: Number(log.ts_ms) || 0,
      round: Number(log.round) || 0,
      log_type: isTool ? type : (type === 'think' || type === 'content' ? type : 'other'),
      status: normStatus(log.status, isTool),
      // 工具行正文 = 「工具名 · 目标」，与实时行同形（库里没有工具描述，用目标兜底）。
      content: isTool ? `${name}${target ? ' · ' + target : ''}` : String(log.content || ''),
      name,
      target,
    })
  }
  return rows
}

// 行的业务键：同一件事在库里与实时各有一份时，靠它配对。
//   工具行 → 轮次 + 工具名 + 目标（同轮里调同一个工具多次也能靠出现序号区分）
//   正文行 → 轮次 + 类型（每轮一份）
export function logRowKey(row) {
  //   其余   → 类型 + 轮次 + 正文前 120 字
  if (!row) return ''
  if (row.log_type === 'tool' || row.log_type === 'mcp') {
    return `${row.log_type}|${row.round}|${row.name || ''}|${row.target || ''}`
  }
  if (row.log_type === 'think' || row.log_type === 'content') {
    return `${row.log_type}|${row.round}`
  }
  return `${row.log_type}|${row.round}|${String(row.content || '').slice(0, 120)}`
}

// 合并：库里的历史行 + 进程内实时行。
// 语义 = 历史在前、实时在后；同一业务键配对上的实时行丢弃（留库里那份更全的）。
// 同一键出现多次时按出现序号一一配对（一轮里两次调同一工具不会被误删）。
export function mergeLogRows(history, live) {
  const hist = Array.isArray(history) ? history.filter((r) => r && r.key) : []
  const liveRows = Array.isArray(live) ? live.filter((r) => r && r.key) : []
  if (!hist.length) return liveRows
  const groups = new Map()
  for (const r of hist) {
    const k = logRowKey(r)
    if (!groups.has(k)) groups.set(k, 0)
    groups.set(k, groups.get(k) + 1)
  }
  const used = new Map()
  const out = hist.slice()
  for (const r of liveRows) {
    const k = logRowKey(r)
    const total = groups.get(k) || 0
    const n = used.get(k) || 0
    // 有历史对应 ⇒ 丢实时行
    if (n < total) { used.set(k, n + 1); continue }
    out.push(r)
  }
  // 按时刻升序（历史快照整体早于实时行，但轮次正文的实时行是**下一轮开始时**才补写的，
  // 时刻可能落在历史行之后 ⇒ 排序保证表格按时间读）。
  const sorted = out.sort((a, b) => (a.ts || 0) - (b.ts || 0))
  return sorted.length > LOG_PAGE_MAX ? sorted.slice(sorted.length - LOG_PAGE_MAX) : sorted
}

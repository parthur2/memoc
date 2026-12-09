// roundUsage.js —— 轮次 token 用量（roundlist.usage JSON）的解析 / 上下文占比 / 明细表。
// 🔴 分母（模型上下文上限）= usage.limits.context —— 那是**模型配置**里的
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export function parseUsage(raw) {
  const s = typeof raw === 'string' ? raw.trim() : ''
  if (!s) return null
  try {
    const o = JSON.parse(s)
    return o && typeof o === 'object' && !Array.isArray(o) ? o : null
  } catch (e) {
    return null
  }
}

// 压缩标签行（roundlist.rtype=1）的 compress 统计段。
// 段里的两个百分比**都相对「压缩前的完整上下文」**（字节口径）：
// 没有 compress 段 / 段缺数字 ⇒ 返回 null（界面只显示「压缩上下文」，**不编数**）。
export function parseCompress(raw) {
  //   material_pct = 被压素材（被替换掉的工具输出）占压缩前上下文的百分比
  //   summary_pct  = 摘要占压缩前上下文的百分比
  const u = parseUsage(raw)
  if (!u || !u.compress || typeof u.compress !== 'object') return null
  const c = u.compress
  const num = (k) => (typeof c[k] === 'number' && Number.isFinite(c[k]) ? c[k] : 0)
  const ctxBytes = num('ctx_bytes')
  return {
    ctxBytes,
    materialBytes: num('material_bytes'),
    summaryBytes: num('summary_bytes'),
    materialPct: num('material_pct'),
    summaryPct: num('summary_pct'),
    targets: num('targets'),
    known: ctxBytes > 0,
  }
}

// 取嵌套数字（actual.context / limits.context 这种两层结构）；取不到 → 0。
function n(obj, key) {
  const v = obj && typeof obj[key] === 'number' ? obj[key] : 0
  return Number.isFinite(v) ? v : 0
}

// 本轮上下文占用：used = 实际占用，limit = 模型上下文上限，ratio = used/limit（0..1）。
export function contextUsage(u) {
  if (!u) return { used: 0, limit: 0, ratio: 0, known: false }
  const actual = u.actual || {}
  const limits = u.limits || {}
  const used = n(actual, 'context')
  const limit = n(limits, 'context')
  return { used, limit, ratio: limit > 0 ? used / limit : 0, known: limit > 0 }
}

// 数字格式化：按 1024 进位（与模型库页「xxxK 上下文」同口径）。
export function fmtTokens(v) {
  const x = typeof v === 'number' && Number.isFinite(v) ? v : 0
  if (x >= 1024 * 1024) return (x / (1024 * 1024)).toFixed(x % (1024 * 1024) ? 2 : 0) + 'M'
  if (x >= 1024) return (x / 1024).toFixed(x % 1024 ? 1 : 0) + 'K'
  return String(Math.round(x))
}

// 百分比（ratio 0..1 → '2.2%'）；未知上限 → '—'。
export function fmtPct(ratio, known) {
  if (!known) return '—'
  const p = (ratio || 0) * 100
  if (p > 0 && p < 0.1) return '<0.1%'
  return (p >= 10 ? p.toFixed(1) : p.toFixed(2)) + '%'
}

// 毫秒 → '2.69s'（不足 1 秒走 ms）。
export function fmtMs(ms) {
  const x = typeof ms === 'number' && Number.isFinite(ms) ? ms : 0
  if (x <= 0) return '—'
  return x < 1000 ? Math.round(x) + 'ms' : (x / 1000).toFixed(2) + 's'
}

// 该字段是不是本地估算（est_fields 列出的都是估算值）。
export function isEst(u, key) {
  const list = u && Array.isArray(u.est_fields) ? u.est_fields : []
  return list.indexOf(key) >= 0
}

// 徽标行内文案：'ctx 5.7K / 256K · 2.2%'（上限未知 → 只显示实际占用）。
export function ctxBadgeText(u) {
  const c = contextUsage(u)
  if (!u || !c.used) return ''
  const left = 'ctx ' + fmtTokens(c.used)
  if (!c.known) return left
  return left + ' / ' + fmtTokens(c.limit) + ' · ' + fmtPct(c.ratio, c.known)
}

// 明细表：分组行 [{group, label, value, sub, pct}]，供悬浮面板逐行渲染。
export function usageRows(u) {
  if (!u) return []
  const actual = u.actual || {}
  const limits = u.limits || {}
  const est = (k) => (isEst(u, k) ? '估算' : '')
  const rows = []
  const add = (group, label, value, sub, pct) => rows.push({ group, label, value, sub: sub || '', pct: pct || '' })
  const c = contextUsage(u)
  add('上下文占用', '实际占用', fmtTokens(c.used) + (c.known ? ' / ' + fmtTokens(c.limit) : ''),
    c.known ? '输入+输出' : '上限未知', c.known ? fmtPct(c.ratio, true) : '—')
  const inUsed = n(actual, 'input')
  const inLimit = n(limits, 'input')
  add('上下文占用', '输入', fmtTokens(inUsed) + (inLimit ? ' / ' + fmtTokens(inLimit) : ''),
    inLimit ? 'prompt' : '', inLimit ? fmtPct(inUsed / inLimit, true) : '—')
  const outUsed = n(actual, 'output')
  const outLimit = n(limits, 'output')
  add('上下文占用', '输出', fmtTokens(outUsed) + (outLimit ? ' / ' + fmtTokens(outLimit) : ''),
    'completion', outLimit ? fmtPct(outUsed / outLimit, true) : '—')
  add('Token 明细', '输入', fmtTokens(n(u, 'prompt_tokens')), 'prompt_tokens')
  add('Token 明细', '输出', fmtTokens(n(u, 'completion_tokens')), 'completion_tokens')
  add('Token 明细', '合计', fmtTokens(n(u, 'total_tokens')), 'total_tokens')
  add('Token 明细', '缓存命中', fmtTokens(n(u, 'cached_tokens')), 'cached_tokens')
  add('Token 明细', '用户消息', fmtTokens(n(u, 'user_tokens')), est('user_tokens'))
  add('Token 明细', '工具占用', fmtTokens(n(u, 'tool_tokens')),
    '入参 ' + fmtTokens(n(u, 'tool_call_tokens')) + ' + 结果 ' + fmtTokens(n(u, 'tool_result_tokens')), est('tool_tokens'))
  add('耗时', '首字延迟', fmtMs(n(u, 'ttft_ms')), 'ttft_ms')
  add('耗时', '解码', fmtMs(n(u, 'decode_ms')), 'decode_ms')
  add('耗时', '轮次耗时', fmtMs(n(u, 'latency_ms')), 'latency_ms')
  add('来源', '数据来源', u.source === 'estimate' ? '本地估算' : '服务端真值', String(u.source || ''))
  const estFields = Array.isArray(u.est_fields) ? u.est_fields : []
  add('来源', '估算字段', estFields.length ? String(estFields.length) + ' 项' : '无',
    estFields.join(', '))
  return rows
}

// logDetail.js —— 日志页「轮次详情」的字段文本口径（纯函数；展示与复制同源）。

// 字段值 → 文本（null / undefined 归一成空串，其余按原样转字符串）。
export function cellText(v) {
  return v == null ? '' : String(v)
}

// 一次工具调用 → 一段文本（序号 + 名称 + 成败 + 耗时 + 入参 + 返回 + 失败原因）。
// 参数：t = 一次工具调用（toolcalls 表一行的形状）；idx = 本轮内的序号（1 起）。返回：多行文本。
export function toolCallBlock(t, idx) {
  const c = t || {}
  const ms = Number(c.durations_ms) || 0
  const ok = c.status !== 'error'
  const head = `[${idx}] ${cellText(c.tool_name) || '（无名工具）'} · ${ok ? '成功' : '失败'}${ms ? ' · ' + ms + 'ms' : ''}`
  const lines = [head]
  lines.push('入参 ' + (cellText(c.input) || '（空）'))
  lines.push('返回 ' + (cellText(c.output) || '（空）'))
  const err = cellText(c.errormsg)
  if (err) lines.push('错误 ' + err)
  return lines.join('\n')
}

// 一轮的全部工具调用 → 文本（各次调用之间空一行；没有调用 ⇒ 空串）。
// 参数：tools = 该轮的工具调用数组。返回：整轮工具调用文本。
export function toolCallsText(tools) {
  const list = Array.isArray(tools) ? tools : []
  return list.map((t, i) => toolCallBlock(t, i + 1)).join('\n\n')
}

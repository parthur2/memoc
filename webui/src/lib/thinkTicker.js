// thinkTicker.js —— 思考块「单行跑马灯」的纯逻辑（不碰 DOM，可单测）。
// 场景：思考内容一边流一边显示，但**只占一行**。行内从左侧逐字出现（打字机），
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export function initTicker() {
  return { winStart: 0, winLen: 0 }
}

// 追加 n 个字符到当前窗口（打字机：继续从左侧往后长）。
export function tickerAppend(t, n) {
  const d = Number(n) || 0
  if (d <= 0) return t
  return { winStart: t.winStart, winLen: t.winLen + d }
}

// 行尾满 ⇒ 清空当前行，从左侧重新开始（下一段重新打字）。
export function tickerReset(t) {
  return { winStart: t.winStart + t.winLen, winLen: 0 }
}

// 全文被整体替换（非追加）⇒ 整段重放。
export function tickerReplay(len) {
  return { winStart: 0, winLen: Math.max(0, Number(len) || 0) }
}

// 当前行显示的文本。
export function tickerShown(t, text) {
  const s = typeof text === 'string' ? text : ''
  return s.slice(t.winStart, t.winStart + t.winLen)
}

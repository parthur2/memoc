// viewerFont.js —— 文档/代码**查看区**的统一字号（真源 = registry.db base_config 的 ui.viewer_font_px）。
//   · 「最小号设置到 registry.db 的 base_config 表中，最小 13.5px」—— 下限 13.5px。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import { readUiConfig } from './uiconfig'

export const VIEWER_FONT_KEY = 'ui.viewer_font_px'
export const VIEWER_FONT_MIN = 13.5
export const VIEWER_FONT_MAX = 32
export const VIEWER_FONT_DEFAULT = 13.5

// 钳位：解析失败 ⇒ 默认值；低于下限 ⇒ 抬到下限；高于上限 ⇒ 压到上限。
export function clampViewerFont(v) {
  const n = parseFloat(v)
  if (!Number.isFinite(n)) return VIEWER_FONT_DEFAULT
  return Math.min(VIEWER_FONT_MAX, Math.max(VIEWER_FONT_MIN, n))
}

let cache = null

// 当前字号（px）。未加载过时返回默认值。
export function viewerFontPx() {
  return cache === null ? VIEWER_FONT_DEFAULT : cache
}

// 把字号写进 CSS 变量（--viewer-font）。
export function applyViewerFont(px) {
  if (typeof document === 'undefined') return
  document.documentElement.style.setProperty('--viewer-font', `${clampViewerFont(px)}px`)
}

// 从后端读一次真值并应用（桥不可用 / 读失败 ⇒ 用默认值，不静默假装读到了）。
export async function loadViewerFont() {
  try {
    const res = await readUiConfig()
    const values = (res && typeof res === 'object' && res.values) || {}
    cache = clampViewerFont(values[VIEWER_FONT_KEY])
  } catch (_) {
    cache = VIEWER_FONT_DEFAULT
  }
  applyViewerFont(cache)
  return cache
}

// railExpand.js —— 左栏「项目组」展开/收缩状态的持久化（读 + 写 + 纯函数口径）
// 🔴 坏数据降级：读到的不是对象 / 值不是布尔 ⇒ **忽略该键**（不编造状态、不抛错）。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import { readUiConfig, writeUiConfig } from './uiconfig'

// 配置键（与后端 ui_config.cpp 的 kKnownKeys 逐字一致）。
export const RAIL_EXPANDED_KEY = 'ui.rail_expanded'

// 组 id → 是否展开。非法输入一律降级成空对象（不抛错）。
export function parseRailExpanded(raw) {
  const out = {}
  if (typeof raw !== 'string' || !raw.trim()) return out
  let obj
  try {
    obj = JSON.parse(raw)
  } catch (_) {
    return out
  }
  if (!obj || typeof obj !== 'object' || Array.isArray(obj)) return out
  for (const k of Object.keys(obj)) {
    const v = obj[k]
    // 只认布尔
    if (typeof v !== 'boolean') continue
    // 组 id 必须是整数
    if (!/^-?\d+$/.test(k)) continue
    out[k] = v
  }
  return out
}

// 反向：{组id: 是否展开} → JSON 字符串（键排序 ⇒ 输出稳定，便于比对与去重）。
export function serializeRailExpanded(map) {
  if (!map || typeof map !== 'object') return ''
  const keys = Object.keys(map).filter((k) => typeof map[k] === 'boolean' && /^-?\d+$/.test(k))
  if (!keys.length) return ''
  keys.sort((a, b) => Number(a) - Number(b))
  const parts = keys.map((k) => `${JSON.stringify(k)}:${map[k] ? 'true' : 'false'}`)
  return `{${parts.join(',')}}`
}

// 组是否展开：显式记忆优先，否则走默认规则。
//   · defaultOpen 由调用方给（项目组：单项目 ⇒ true；多项目 ⇒ false；inbox ⇒ false）
export function isRailGroupOpen(overrides, id, defaultOpen) {
  if (!overrides) return !!defaultOpen
  const key = String(id)
  if (Object.prototype.hasOwnProperty.call(overrides, key)) return overrides[key] === true
  return !!defaultOpen
}

// 读后端记忆（一次）。桥不可用 / 读失败 ⇒ 空对象（= 没有记忆，走默认规则）。
export async function loadRailExpanded() {
  try {
    const res = await readUiConfig()
    const values = (res && typeof res === 'object' && res.values) || {}
    return parseRailExpanded(values[RAIL_EXPANDED_KEY])
  } catch (_) {
    return {}
  }
}

// 写回后端（一次）。失败不抛（UI 态存不进去不该打断使用）⇒ 返回 ok 布尔。
export async function saveRailExpanded(overrides) {
  const val = serializeRailExpanded(overrides)
  if (!val) return false
  try {
    const res = await writeUiConfig({ [RAIL_EXPANDED_KEY]: val })
    return !!(res && res.ok !== false)
  } catch (_) {
    return false
  }
}

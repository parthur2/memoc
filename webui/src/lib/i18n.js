// i18n.js —— 界面文案多语言（语言值存后端 base_config 的 ui.language；缺 key 回退中文）
import { DICT_ZH } from './i18n_zh'
import { DICT_EN } from './i18n_en'

export const DEFAULT_LANG = 'zh'
export const LANGS = ['zh', 'en']

const DICTS = { zh: DICT_ZH, en: DICT_EN }

let current = DEFAULT_LANG
const listeners = new Set()

/** 当前语言（'zh' / 'en'）。 */
export function getLang() {
  return current
}

/** 切语言：通知所有订阅者（组件据此重渲染）。非法值回落默认语言。 */
export function setLang(lang) {
  const next = LANGS.includes(lang) ? lang : DEFAULT_LANG
  if (next === current) return current
  current = next
  if (typeof document !== 'undefined') document.documentElement.lang = next
  listeners.forEach((fn) => fn(next))
  return current
}

/** 订阅语言变化；返回退订函数。 */
export function onLangChange(fn) {
  listeners.add(fn)
  return () => listeners.delete(fn)
}

/** 取文案：当前语言没有 ⇒ 回退中文 ⇒ 再回退 key 本身；vars 里的 {name} 会被替换。 */
export function t(key, vars) {
  if (!key) return ''
  const dict = DICTS[current] || DICTS[DEFAULT_LANG]
  const s = dict[key] != null ? dict[key] : DICTS[DEFAULT_LANG][key]
  if (s == null) return key
  if (!vars) return s
  return s.replace(/\{(\w+)\}/g, (m, k) => (vars[k] != null ? String(vars[k]) : m))
}

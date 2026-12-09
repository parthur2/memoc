// useI18n.js —— 订阅语言变化（语言一改，调用方组件重渲染）
import { useEffect, useState } from 'react'
import { getLang, onLangChange } from './i18n'

/** 当前语言码（'zh' / 'en'）；语言变化时返回新值 ⇒ 组件自动重渲染。 */
export function useI18n() {
  const [lang, setLangState] = useState(getLang())
  useEffect(() => onLangChange(setLangState), [])
  return lang
}

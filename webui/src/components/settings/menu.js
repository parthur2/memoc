// settings/menu.js —— 设置对话框的左栏菜单契约（唯一 id 表）
// 🔴 单独成文件：菜单 id 被左栏渲染 / 右侧内容路由 / 外部跳转（`openSettings('models')`）三处引用，各写一份 ⇒ 改一个漏一个最难归因。
// 🔴 只登记**有真实后端**的页；memochat 的 prefs / params / agents 等在 memoc 里**没有后端**，硬做 = 界面说谎 ⇒ 不纳入（doc §20 待拍板）。

export const SETTINGS_MENU = [
  { id: 'general', label: '通用设置', labelKey: 'settings.menu.general', icon: '⚙️' },
  { id: 'models', label: '模型管理', labelKey: 'settings.menu.models', icon: '🔧' },
  { id: 'skills', label: '技能', labelKey: 'settings.menu.skills', icon: '🧩' },
  { id: 'context', label: '上下文', labelKey: 'settings.menu.context', icon: '🧠' },
  { id: 'about', label: '关于', labelKey: 'settings.menu.about', icon: 'ℹ️' },
]

export const SETTINGS_DEFAULT_TAB = 'general'

/** 菜单 id 是否合法（外部跳转时用它兜底，非法则回落默认页，不渲染「未知页面」） */
export function isKnownSettingsTab(id) {
  return SETTINGS_MENU.some((m) => m.id === id)
}

/**
 * 归一化 tab：非法 / 空 ⇒ 默认页。
 *
 * 🔴 不能把非法 id 直接喂给内容路由 —— 那会渲染出「未知页面」白屏。
 */
export function normalizeSettingsTab(id) {
  return isKnownSettingsTab(id) ? id : SETTINGS_DEFAULT_TAB
}

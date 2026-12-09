// auxTools.js —— 辅助区（AuxPane）工具页签的枚举 / 默认值 / 开关纯函数（唯一真源）。
// 🔴 默认页签 = 'steps'（任务步骤，v1.34.3 起）；2026-11-01 起页签条**默认只显示**「任务步骤」，
//    其余四个收进 Z7 图标轨道的「页签启动器」⇒ 点图标才打开。追溯见 doc/product/official/app/aux_panels.md
export const AUX_TOOLS = ['browser', 'steps', 'feed', 'alert', 'download', 'web', 'fileview']

export const AUX_DEFAULT_TOOL = 'steps'

// 默认**打开**（显示在页签条上）的页签：只有「任务步骤」。
export const AUX_DEFAULT_OPEN = ['steps']

// 页签元信息：辅助区页签条与 Z7 启动器共用一份 ⇒ 两处的图标/标题不会漂。
export const AUX_TAB_META = {
  browser: { icon: 'folder', label: '项目浏览', aria: '项目浏览', title: '项目浏览（AuxPane）' },
  steps: { icon: 'steps', label: '任务步骤', aria: '任务步骤', title: '任务步骤（LLM 自报的 <section tp=tasksteps>）' },
  feed: { icon: 'list', label: '工具调用', aria: '工具调用', title: '工具调用（按轮次分组，点击展开）' },
  alert: { icon: 'warn', label: '警告/错误', aria: '警告 / 错误', title: '警告 / 错误' },
  download: { icon: 'download', label: '下载', aria: '下载', title: '下载' },
  // 内置浏览器：🔴 tool key 用 'web' —— 'browser' 已被「项目浏览」占用。
  web: { icon: 'globe', label: '内置浏览器', aria: '内置浏览器', title: '内置浏览器（外部网页 / 本地网页文件）' },
  // 文件查看：markdown 文档里的**文件链接**在这里打开（一个文件一个子 tab）。
  fileview: { icon: 'file', label: '文件查看', aria: '文件查看', title: '文件查看（markdown 文档里的文件链接在这里打开）' },
}

// Z7 图标轨道上的**页签启动器**：点一下 = 切换对应辅助页签（顺序 = 页签条顺序）。
// 🔴 含「任务步骤」：它是默认页签，点启动器只是把它切回激活态（不重复开页签）。
export const AUX_LAUNCHERS = ['browser', 'steps', 'feed', 'alert', 'download', 'web', 'fileview']

// 打开一个页签：已在页签条上 ⇒ 只切激活态；否则追加到末尾。
// 参数：tabs = 已打开的页签数组；active = 当前激活页签；tool = 要打开的页签。
// 返回：{ tabs, active }。
export function openAuxTab(tabs, active, tool) {
  const list = Array.isArray(tabs) ? tabs : []
  return { tabs: list.includes(tool) ? list : [...list, tool], active: tool }
}

// 关闭一个页签：关掉激活页签 ⇒ 激活**相邻**页签（右邻优先，没有则取最后一个）；关到空 ⇒ active = null。
// 参数：tabs = 已打开的页签数组；active = 当前激活页签；tool = 要关的页签。返回：{ tabs, active }。
export function closeAuxTab(tabs, active, tool) {
  const list = Array.isArray(tabs) ? tabs : []
  const idx = list.indexOf(tool)
  if (idx < 0) return { tabs: list, active }
  const next = list.filter((t) => t !== tool)
  if (active !== tool) return { tabs: next, active }
  if (!next.length) return { tabs: next, active: null }
  return { tabs: next, active: next[Math.min(idx, next.length - 1)] }
}

// 轨道启动器的**开关**语义：卡片没开 ⇒ 打开；卡片已开（页签条上有它）⇒ 关闭它。
// 参数：tabs = 已打开的页签数组；active = 当前激活页签；tool = 要切换的页签。返回：{ tabs, active }。
export function toggleAuxTab(tabs, active, tool) {
  const list = Array.isArray(tabs) ? tabs : []
  return list.includes(tool) ? closeAuxTab(list, active, tool) : openAuxTab(list, active, tool)
}

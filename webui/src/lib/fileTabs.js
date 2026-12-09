// fileTabs.js —— aux 区「文件查看」的**子 tab** 运算（纯函数，唯一真源）。
// 覆盖：打开文件（已在开就激活 / 否则追加）、超上限淘汰最早的一个、关掉子 tab 后激活项落到哪、显示名。
// 🔴 上限 10：超了就把**最早打开**的那个关掉再开新的（用户 2026-11-01 口径）。
export const FILE_TAB_MAX = 10

// 路径最后一段 = 文件名（兼容 / 与 \）。
function baseName(p) {
  const s = String(p || '').replace(/\\/g, '/')
  const i = s.lastIndexOf('/')
  return i >= 0 ? s.slice(i + 1) : s
}

// 新子 tab 的 id：现有最大 id + 1。
export function nextFileTabId(tabs) {
  const list = Array.isArray(tabs) ? tabs : []
  let max = 0
  list.forEach((t) => {
    const n = Number(t && t.id)
    if (Number.isFinite(n) && n > max) max = n
  })
  return max + 1
}

// 打开一个文件：已在开 ⇒ 只激活；否则追加到末尾（超上限 ⇒ 淘汰**最早**的那个）。
// 参数：tabs = 现有子 tab 数组；path = 文件绝对路径；name = 显示名（可空）；max = 上限。
// 返回：{ tabs, active, evicted }（evicted = 被淘汰掉的文件路径，空串 = 没淘汰）。
export function addFileTab(tabs, path, name, max = FILE_TAB_MAX) {
  const list = Array.isArray(tabs) ? tabs : []
  const p = String(path || '').trim()
  if (!p) return { tabs: list, active: 0, evicted: '' }
  const hit = list.find((t) => t && t.path === p)
  if (hit) return { tabs: list, active: hit.id, evicted: '' }
  const id = nextFileTabId(list)
  const fresh = { id, path: p, name: String(name || baseName(p)) }
  const next = [...list, fresh]
  let evicted = ''
  const cap = Number(max) > 0 ? Number(max) : FILE_TAB_MAX
  while (next.length > cap) {
    const drop = next.shift()
    evicted = drop ? drop.path : ''
  }
  return { tabs: next, active: id, evicted }
}

// 关掉一个子 tab：关掉的不是激活项 ⇒ 激活不动；关掉激活项 ⇒ 落到**右邻**（右邻也被关了顺延到更右；右边全没了取左边最近的）。
// 参数：tabs = 子 tab 数组；activeId = 当前激活；id = 要关的 id。返回：{ tabs, active }。
export function closeFileTab(tabs, activeId, id) {
  const list = Array.isArray(tabs) ? tabs : []
  const drop = new Set([Number(id)])
  const next = list.filter((t) => !drop.has(Number(t.id)))
  if (!next.length) return { tabs: next, active: 0 }
  if (!drop.has(Number(activeId))) return { tabs: next, active: activeId }
  const oldIdx = list.findIndex((t) => Number(t.id) === Number(activeId))
  for (let i = oldIdx + 1; i < list.length; i++) {
    if (!drop.has(Number(list[i].id))) return { tabs: next, active: list[i].id }
  }
  for (let i = oldIdx - 1; i >= 0; i--) {
    if (!drop.has(Number(list[i].id))) return { tabs: next, active: list[i].id }
  }
  return { tabs: next, active: next[0].id }
}

// 子 tab 的显示名：文件名（同名时补一层目录，避免两个 a.md 看不出区别）。
export function fileTabLabel(tab) {
  const name = String((tab && tab.name) || '').trim() || baseName((tab && tab.path) || '')
  const path = String((tab && tab.path) || '').replace(/\\/g, '/')
  const i = path.lastIndexOf('/')
  if (i < 0) return name
  const dir = path.slice(0, i)
  const j = dir.lastIndexOf('/')
  return j >= 0 ? `${dir.slice(j + 1)}/${name}` : name
}

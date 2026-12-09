// webBrowser.js —— 辅助区「内置浏览器」页签的 URL 规范化 + 浏览历史栈 + 多网址 tab 运算（纯函数，唯一真源）。
// 覆盖：地址栏输入（网址 / 本地路径 / 已是 URL）、本地路径 → 静态服务器/file:// URL、前进/后退历史、
//      网址 tab 的新建 / 关闭 / 批量关闭 / 右键菜单项判定 + 后端 tab 状态合并；纯函数、无需 window 桩。
const WIN_DRIVE = /^[a-zA-Z]:[\\/]/        // Windows 盘符路径（C:\a\b 或 C:/a\b）
const UNC = /^\\\\/                       // UNC 路径（\\server\share）

// 网址 tab 的上限（用户 2026-11-01）：页签条最多排两行 ⇒ 再多就挤没了。
export const WEB_TAB_MAX = 10

// 还能不能再开一颗网址 tab（到上限就拒 ⇒ 前端提示，后端也会兜底拒）。
// 参数：tabs = 现有 tab 数组；max = 上限（可空）。返回：布尔。
export function canAddWebTab(tabs, max = WEB_TAB_MAX) {
  const list = Array.isArray(tabs) ? tabs : []
  const cap = Number(max) > 0 ? Number(max) : WEB_TAB_MAX
  return list.length < cap
}

// 输入是不是「本地路径」：盘符 / UNC / 绝对路径 / 显式相对（./ ../）。
// 带项目根时，**不含主机名特征**的相对路径（dist/index.html）也算本地路径 —— 否则它会被「裸域名」规则吃掉。
// 参数：s = 用户输入的原始字符串；root = 项目根绝对路径（可空）。返回：布尔。
export function isLocalPath(s, root) {
  const t = String(s || '').trim()
  if (!t) return false
  if (WIN_DRIVE.test(t)) return true
  if (UNC.test(t)) return true
  if (t.startsWith('/')) return true
  if (t.startsWith('./') || t.startsWith('../')) return true
  if (t.startsWith('..\\') || t.startsWith('.\\')) return true
  if (root && /[\\/]/.test(t)) {
    const first = t.split(/[\\/]/)[0]
    if (!first.includes('.') && first !== 'localhost' && !first.includes(':')) return true
  }
  return false
}

// 本地路径 → file:// URL（相对路径按项目根解析；项目根也缺 ⇒ 原样返回交给上层报错）。
// 参数：path = 本地路径；root = 项目根绝对路径（可空）。返回：file:// URL 或空串。
export function toFileUrl(path, root) {
  let p = String(path || '').trim()
  if (!p) return ''
  if (!isLocalPath(p)) {
    if (!root) return ''
    p = String(root).replace(/[\\/]+$/, '') + '/' + p.replace(/^[\\/]+/, '')
  }
  const unc = UNC.test(p) || /^\/\//.test(p)
  p = p.replace(/\\/g, '/')
  if (unc) return 'file://' + p.replace(/^\/+/, '')
  if (p.startsWith('/')) return 'file://' + p
  // 相对路径（项目根为空时的兜底）⇒ 不给绝对 file URL（file://relative 会被解析到盘根）。
  if (!p.includes(':')) return ''
  return 'file:///' + p
}

// 地址栏输入 → 可加载的 URL。
// 规则：已是 http(s)/file/about ⇒ 原样；本地路径 ⇒ file:// URL；其余当作网址补 https://。
// 参数：input = 用户输入；root = 项目根绝对路径（相对路径解析用，可空）。返回：URL 字符串。
export function normalizeUrl(input, root) {
  const t = String(input || '').trim()
  if (!t) return ''
  if (/^[a-zA-Z][a-zA-Z0-9+.-]*:\/\//.test(t)) return t
  if (t.startsWith('about:')) return t
  if (isLocalPath(t, root)) return toFileUrl(t, root)
  if (t.startsWith('www.')) return 'https://' + t
  // 裸域名（含点、无空格）⇒ 当网址；否则当搜索词交给默认搜索引擎。
  if (/^[^\s]+\.[^\s]+$/.test(t)) return 'https://' + t
  return 'https://www.bing.com/search?q=' + encodeURIComponent(t)
}

// 本地路径 → 绝对路径：已是绝对路径（盘符 / UNC / 根斜杠）原样返回；否则按项目根拼接。
// 项目根也缺 ⇒ 原样返回（交给上层报错，不猜）。
// 参数：path = 本地路径；root = 项目根绝对路径（可空）。返回：绝对路径或原串。
export function resolveLocalPath(path, root) {
  const p = String(path || '').trim()
  if (!p) return ''
  if (WIN_DRIVE.test(p) || UNC.test(p) || p.startsWith('/')) return p
  const r = String(root || '').trim()
  if (!r) return p
  return r.replace(/[\\/]+$/, '') + '/' + p.replace(/^[\\/]+/, '')
}

// 本地文件 → 可加载 URL：优先走本地静态服务器（避开 file:// 的同源 / fetch 限制）；
// 拿不到服务端（WS 关 / 无桥）⇒ 退回 file:// URL。
// 参数：absPath = 绝对路径；srv = { port, token }（可空）。返回：URL 字符串（空串 = 不可用）。
export function localFileUrl(absPath, srv) {
  const p = String(absPath || '').trim()
  if (!p) return ''
  const port = Number(srv?.port || 0)
  const token = String(srv?.token || '')
  if (port > 0 && token) {
    return `http://127.0.0.1:${port}/static?path=${encodeURIComponent(p)}&token=${encodeURIComponent(token)}`
  }
  return toFileUrl(p)
}

// 输入 → 目标地址：本地路径走静态服务器 / file://，其余按网址规则规范化。
// 参数：input = 用户输入；root = 项目根（相对路径解析）；srv = { port, token }（可空）。返回：URL 字符串。
export function resolveTarget(input, root, srv) {
  const t = String(input || '').trim()
  if (!t) return ''
  if (isLocalPath(t, root)) return localFileUrl(resolveLocalPath(t, root), srv)
  return normalizeUrl(t, root)
}

// 打开一个新地址：截断「当前页之后」的历史，再追加。
// 参数：hist = { list, index }；url = 新地址。返回：新的 { list, index }。
export function pushHistory(hist, url) {
  const list = Array.isArray(hist?.list) ? hist.list.slice() : []
  const index = Number.isInteger(hist?.index) ? hist.index : -1
  if (!url) return { list, index }
  if (list[index] === url) return { list, index }
  const next = list.slice(0, index + 1)
  next.push(url)
  return { list: next, index: next.length - 1 }
}

// 后退：没有可退的历史 ⇒ url 为空串（调用方据此不改地址栏）。
// 参数：hist = { list, index }。返回：{ hist, url }。
export function goBack(hist) {
  const list = Array.isArray(hist?.list) ? hist.list : []
  const index = Number.isInteger(hist?.index) ? hist.index : -1
  if (index <= 0) return { hist, url: '' }
  const next = index - 1
  return { hist: { list, index: next }, url: list[next] }
}

// 前进：已在最后一条 ⇒ url 为空串。
// 参数：hist = { list, index }。返回：{ hist, url }。
export function goForward(hist) {
  const list = Array.isArray(hist?.list) ? hist.list : []
  const index = Number.isInteger(hist?.index) ? hist.index : -1
  if (index < 0 || index >= list.length - 1) return { hist, url: '' }
  const next = index + 1
  return { hist: { list, index: next }, url: list[next] }
}

// 本地目录里哪些条目能直接当网页打开（html/htm；子目录另议）。
// 参数：entries = list_dir 回包的 entries[{n,d,s}]。返回：可打开的条目数组。
export function htmlEntries(entries) {
  const list = Array.isArray(entries) ? entries : []
  return list.filter((e) => {
    if (!e || e.d) return false
    const n = String(e.n || '').toLowerCase()
    return n.endsWith('.html') || n.endsWith('.htm')
  })
}

// ---- 多网址 tab（内置浏览器的页签条 + 右键菜单） ----

// 新 tab 的 id：现有最大 id + 1（id 由前端分配 ⇒ 后端只当不透明键用）。
// 参数：tabs = 网址 tab 数组。返回：新 id（整数）。
export function nextWebTabId(tabs) {
  const list = Array.isArray(tabs) ? tabs : []
  let max = 0
  list.forEach((t) => {
    const n = Number(t && t.id)
    if (Number.isFinite(n) && n > max) max = n
  })
  return max + 1
}

// 新建一个网址 tab（未加载 ⇒ url 为空）。
// 参数：tabs = 现有 tab 数组；url = 首个地址（可空）。返回：新的 tab 对象。
export function newWebTab(tabs, url) {
  return {
    id: nextWebTabId(tabs),
    url: String(url || ''),
    title: '',
    loading: false,
    canBack: false,
    canForward: false,
    hist: { list: [], index: -1 },
  }
}

// 某个 tab 在列表里的下标（找不到 ⇒ -1）。
export function webTabIndex(tabs, id) {
  const list = Array.isArray(tabs) ? tabs : []
  return list.findIndex((t) => Number(t && t.id) === Number(id))
}

// 右键菜单该显示哪些项：右侧 / 左侧 / 其他。
// 🔴 无操作可做的项**不出现**：最左的 tab 没有「关闭左侧标签」，最右的没有「关闭右侧标签」。
// 参数：tabs = tab 数组；id = 被右键的 tab。返回：[{ key, label }]。
export function webTabMenuItems(tabs, id) {
  const list = Array.isArray(tabs) ? tabs : []
  const idx = webTabIndex(list, id)
  if (idx < 0) return []
  const items = []
  if (idx < list.length - 1) items.push({ key: 'right', label: '关闭右侧标签' })
  if (idx > 0) items.push({ key: 'left', label: '关闭左侧标签' })
  if (list.length > 1) items.push({ key: 'others', label: '关闭其他标签' })
  return items
}

// 某个右键动作要关掉哪些 tab 的 id。
// 参数：tabs = tab 数组；id = 被右键的 tab；action = right / left / others。返回：id 数组。
export function webTabIdsToClose(tabs, id, action) {
  const list = Array.isArray(tabs) ? tabs : []
  const idx = webTabIndex(list, id)
  if (idx < 0) return []
  if (action === 'right') return list.slice(idx + 1).map((t) => t.id)
  if (action === 'left') return list.slice(0, idx).map((t) => t.id)
  if (action === 'others') return list.filter((t) => Number(t.id) !== Number(id)).map((t) => t.id)
  return []
}

// 关掉一批 tab 之后剩下的列表与激活项。
// 激活 tab 被关掉 ⇒ 落到**右邻**（右邻也被一起关了就顺延到更右；右边全没了就取左边最近的）。
// 参数：tabs = tab 数组；activeId = 当前激活；ids = 要关的 id 数组。返回：{ tabs, active }。
export function webTabsAfterClose(tabs, activeId, ids) {
  const list = Array.isArray(tabs) ? tabs : []
  const drop = new Set((Array.isArray(ids) ? ids : [ids]).map(Number))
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

// tab 的显示名：优先页面标题 ⇒ 退化到地址 ⇒ 再退化到「新标签页」。
// 参数：tab = tab 对象。返回：字符串。
export function webTabLabel(tab) {
  const title = String((tab && tab.title) || '').trim()
  if (title) return title
  const url = String((tab && tab.url) || '').trim()
  if (url) return url
  return '新标签页'
}

// 把后端推来的**全量 tab 状态**合并进前端镜像：已存在的更新字段，新出现的追加到末尾。
// 🔴 只增不删：关页签由前端自己发起 ⇒ 后端状态晚到时不能把已关的 tab 复活；后端自己开的 tab id 是**负数**。
// 参数：tabs = 前端当前 tab 数组；incoming = 后端推来的 tabs 数组。返回：新的 tab 数组。
export function mergeWebTabs(tabs, incoming) {
  const cur = Array.isArray(tabs) ? tabs : []
  const inc = Array.isArray(incoming) ? incoming : []
  if (!inc.length) return cur
  const out = cur.slice()
  inc.forEach((t) => {
    if (!t || t.id === undefined || t.id === null || t.id === '') return
    const idx = out.findIndex((x) => Number(x.id) === Number(t.id))
    if (idx < 0) {
      out.push({
        id: Number(t.id),
        url: String(t.url || ''),
        title: String(t.title || ''),
        loading: !!t.loading,
        canBack: !!t.canBack,
        canForward: !!t.canForward,
        hist: { list: [], index: -1 },
      })
      return
    }
    const old = out[idx]
    out[idx] = {
      ...old,
      // 后端还没拿到地址时保留前端的（前端先登记、后端后建 ⇒ 短暂为空是正常的）。
      url: t.url ? String(t.url) : (old.url || ''),
      title: String(t.title || ''),
      loading: !!t.loading,
      canBack: !!t.canBack,
      canForward: !!t.canForward,
    }
  })
  return out
}

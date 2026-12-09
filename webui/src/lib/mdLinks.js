// mdLinks.js —— markdown 链接的**分类与定位**（纯函数，唯一真源）。
// 覆盖：链接种类判定（网址 / 本地网页 / 本地文件 / 外部协议 / 页内锚点）+ 相对路径按文档目录解析成绝对路径。
// 🔴 口径：html/url 链接默认走**内置浏览器**；其它本地文件走 aux 区的「文件查看」；外部协议交给系统程序。
const URL_PREFIX = ['http://', 'https://']
const HTML_EXT = /\.(html?|HTML?)$/
const SCHEME_RE = /^[a-z][a-z0-9+.-]*:/i

// file:// URL → 本地路径（file:///C:/a/b.html ⇒ C:/a/b.html；file://srv/share ⇒ srv/share）。
function fileUrlToPath(u) {
  let s = String(u || '').replace(/^file:\/\//i, '')
  if (/^\/[a-zA-Z]:/.test(s)) s = s.slice(1)
  else s = s.replace(/^\/\//, '')
  try { s = decodeURIComponent(s) } catch (_) { /* 编码坏了就按原样用 */ }
  return s
}

// 路径归一：去掉 `.` / `..` 段（相对路径解析后可能带 `..` ⇒ 后端不认）。
function normPath(p) {
  const abs = p.startsWith('/')
  const out = []
  p.split('/').forEach((seg) => {
    if (!seg || seg === '.') return
    if (seg === '..') { out.pop(); return }
    out.push(seg)
  })
  return (abs ? '/' : '') + out.join('/')
}

// 链接分类：kind = 'url' | 'html' | 'file' | 'ext' | 'anchor' | 'none'。
//   url/html = 网址 / 本地网页文件（默认内置浏览器）；file = 其它本地文件（默认文件查看）；ext = 外部协议；anchor = 页内锚点。
// 参数：href = 链接原文。返回：{ kind, url, path }。
export function classifyMdLink(href) {
  const raw = String(href || '').trim()
  if (!raw) return { kind: 'none', url: '', path: '' }
  if (raw.startsWith('#')) return { kind: 'anchor', url: raw, path: '' }
  const lower = raw.toLowerCase()
  for (const p of URL_PREFIX) {
    if (lower.startsWith(p)) return { kind: 'url', url: raw, path: '' }
  }
  if (lower.startsWith('file://')) {
    const path = fileUrlToPath(raw)
    return { kind: HTML_EXT.test(path) ? 'html' : 'file', url: '', path }
  }
  // 🔴 Windows 盘符（C:/x）长得像单字母协议 ⇒ 先判盘符，再判协议。
  if (/^[a-zA-Z]:[\\/]/.test(raw)) {
    const path = raw.replace(/[?#].*$/, '')
    return { kind: HTML_EXT.test(path) ? 'html' : 'file', url: '', path }
  }
  if (SCHEME_RE.test(raw)) return { kind: 'ext', url: raw, path: '' }
  // 剩下的都是路径（相对或绝对）：去掉查询串与锚点再判类型。
  const path = raw.replace(/[?#].*$/, '')
  if (!path) return { kind: 'none', url: '', path: '' }
  return { kind: HTML_EXT.test(path) ? 'html' : 'file', url: '', path }
}

// 取路径所在目录（basePath = 文档**文件**路径；取不到目录 ⇒ 空串）。
export function mdDirOf(basePath) {
  const s = String(basePath || '').replace(/\\/g, '/')
  const i = s.lastIndexOf('/')
  return i > 0 ? s.slice(0, i) : ''
}

// 相对路径 → 绝对路径（按 baseDir 解析；baseDir 空 ⇒ 空串 = 定位不到）。
// 参数：rel = 相对路径；baseDir = 基准目录。返回：绝对路径或空串。
export function resolveMdFilePath(rel, baseDir) {
  const s = String(rel || '').trim().replace(/\\/g, '/')
  if (!s) return ''
  if (/^[a-zA-Z]:\//.test(s) || s.startsWith('/')) return normPath(s)
  const b = String(baseDir || '').replace(/\\/g, '/').replace(/\/+$/, '')
  if (!b) return ''
  return normPath(b + '/' + s)
}

// 本地路径 → file:// URL（给「用默认浏览器打开本地网页」用；后端只认 URL，不认裸路径）。
// 参数：path = 本地绝对路径。返回：file:// URL 或空串。
export function mdFileUrl(path) {
  const s = String(path || '').trim().replace(/\\/g, '/')
  if (!s) return ''
  if (/^file:\/\//i.test(s)) return s
  if (s.startsWith('//')) return 'file:' + s
  const abs = s.startsWith('/') ? s : '/' + s
  return 'file://' + abs
}

// 链接的**默认打开方式**：'builtin'（内置浏览器）| 'fileview'（文件查看）| 'external'（系统程序）| 'none'。
// 参数：kind = classifyMdLink 的 kind。返回：动作 key。
export function mdLinkDefaultAction(kind) {
  if (kind === 'url' || kind === 'html') return 'builtin'
  if (kind === 'file') return 'fileview'
  if (kind === 'ext') return 'external'
  return 'none'
}

// 右键菜单项（按链接种类给；「复制链接地址」永远有）。
// 参数：kind = classifyMdLink 的 kind。返回：[{ key, label }]。
export function mdLinkMenuItems(kind) {
  const items = []
  if (kind === 'url' || kind === 'html') {
    items.push({ key: 'builtin', label: '用内置浏览器打开' })
    items.push({ key: 'external', label: '用默认浏览器打开' })
  } else if (kind === 'file') {
    items.push({ key: 'fileview', label: '在文件查看中打开' })
  } else if (kind === 'ext') {
    items.push({ key: 'external', label: '用默认程序打开' })
  }
  items.push({ key: 'copy', label: '复制链接地址' })
  return items
}

// pbFiles.js —— 项目浏览的「文件类型判定 + 路径工具」纯函数（无 React、无 bridge、无 IO）。
// 🔴 「能不能看」**不靠扩展名白名单**（v1.33.0）：非图片 / 非 markdown 一律当文本读进来，
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
const IMAGE_EXTS = new Set([
  '.png', '.jpg', '.jpeg', '.gif', '.webp', '.bmp', '.ico', '.svg', '.avif', '.tif', '.tiff',
])

// —— 预览类型：markdown ——
const MD_EXTS = new Set(['.md', '.markdown', '.mdown'])

// 预览类型的中文标签（文件头右侧的 kind 徽标）。
export const PREVIEW_KIND_LABEL = {
  text: '文本',
  markdown: 'Markdown',
  image: '图片',
  binary: '二进制',
}

// —— 徽标配色分类（**只管取色**，与预览类型无关）：code / cfg / web / script / doc / other ——
const BADGE_KINDS = {
  code: ['c', 'cc', 'cpp', 'cxx', 'h', 'hpp', 'hxx', 'cs', 'go', 'rs', 'java', 'kt', 'swift'],
  cfg: ['yaml', 'yml', 'json', 'toml', 'ini', 'conf', 'xml', 'env', 'properties'],
  web: ['js', 'jsx', 'ts', 'tsx', 'mjs', 'cjs', 'css', 'scss', 'sass', 'less', 'html', 'htm', 'vue'],
  script: ['py', 'rb', 'sh', 'bat', 'ps1', 'cmd', 'pl', 'lua'],
  doc: ['md', 'txt', 'log', 'csv', 'tsv'],
}
const BADGE_BY_EXT = {}
for (const kind of Object.keys(BADGE_KINDS)) {
  for (const ext of BADGE_KINDS[kind]) BADGE_BY_EXT[ext] = kind
}

// 取扩展名（含点，小写）；无扩展名返回空串。
export function extOf(name) {
  const m = String(name || '').toLowerCase().match(/\.([a-z0-9]+)$/)
  return m ? '.' + m[1] : ''
}

// 是不是 SVG（SVG 走「读源码 + 容错解析」的兜底渲染，见 lib/svgFallback.js）。
export function isSvgName(name) {
  return extOf(name) === '.svg'
}

// 预览类型：'image' | 'markdown' | 'text'。
// 🔴 v1.33.0：**不再用扩展名白名单决定「能不能看」** —— 只要不是图片 / markdown，
//    一律当文本读进来，再按**内容**判二进制（looksBinary）⇒ 「非二进制文件尽量可看」。
export function previewKind(name) {
  const ext = extOf(name)
  if (IMAGE_EXTS.has(ext)) return 'image'
  if (MD_EXTS.has(ext)) return 'markdown'
  return 'text'
}

// 二进制判定（按**内容**，不靠扩展名）：
//   · NUL 字节 = 二进制铁证（UTF-16 / 压缩包 / 可执行文件都有）；
//   · 非法 UTF-8 产生的替换字符 U+FFFD 占比高 = 按字节读出来的乱码；
export function looksBinary(text) {
  //   · 控制字符占比高 = 多半是二进制。
  const s = String(text || '')
  if (!s) return false
  if (s.indexOf('\u0000') >= 0) return true
  const n = Math.min(s.length, 4096)
  if (!n) return false
  let bad = 0
  for (let i = 0; i < n; i++) {
    const c = s.charCodeAt(i)
    if (c === 0xFFFD) bad++
    else if (c < 7 || (c > 14 && c < 32)) bad++
  }
  return bad / n > 0.1
}

// 扩展名 → highlight.js 语言名（表驱动；**没登记的语言按纯文本渲染**，不报错）。
// 用户点名要支持：c++ / c / php / python / js / jsx / nodejs(mjs) / c# / go / rust 等。
const LANG_BY_EXT = {
  // C / C++ / C#
  '.c': 'c', '.h': 'c',
  '.cpp': 'cpp', '.cc': 'cpp', '.cxx': 'cpp', '.hpp': 'cpp', '.hh': 'cpp', '.hxx': 'cpp', '.inl': 'cpp',
  '.cs': 'csharp',
  // JS / TS（nodejs 的 .mjs/.cjs 走 javascript）
  '.js': 'javascript', '.mjs': 'javascript', '.cjs': 'javascript', '.jsx': 'javascript',
  '.ts': 'typescript', '.tsx': 'typescript', '.mts': 'typescript', '.cts': 'typescript',
  // 脚本语言
  '.py': 'python', '.pyw': 'python', '.pyi': 'python',
  '.php': 'php', '.phtml': 'php',
  '.rb': 'ruby', '.lua': 'lua', '.pl': 'perl', '.pm': 'perl', '.r': 'r',
  '.go': 'go', '.rs': 'rust',
  '.java': 'java', '.kt': 'kotlin', '.kts': 'kotlin', '.swift': 'swift',
  '.scala': 'scala', '.dart': 'dart', '.groovy': 'groovy', '.gradle': 'groovy',
  '.ex': 'elixir', '.exs': 'elixir', '.erl': 'erlang', '.hs': 'haskell', '.jl': 'julia',
  '.clj': 'clojure', '.f90': 'fortran', '.m': 'objectivec',
  // 脚本 / 批处理
  '.sh': 'bash', '.bash': 'bash', '.zsh': 'bash', '.fish': 'bash',
  '.ps1': 'powershell', '.psm1': 'powershell', '.bat': 'dos', '.cmd': 'dos',
  // 页面 / 样式
  '.html': 'xml', '.htm': 'xml', '.xml': 'xml', '.svg': 'xml', '.vue': 'xml', '.rss': 'xml',
  '.css': 'css', '.scss': 'scss', '.less': 'less',
  // 数据 / 配置
  '.json': 'json', '.jsonc': 'json', '.yaml': 'yaml', '.yml': 'yaml', '.toml': 'ini',
  '.ini': 'ini', '.conf': 'ini', '.cfg': 'ini', '.env': 'bash', '.sql': 'sql',
  '.csv': 'plaintext', '.tsv': 'plaintext', '.log': 'plaintext', '.txt': 'plaintext',
  // 文档 / 杂项
  '.md': 'markdown', '.markdown': 'markdown', '.tex': 'latex', '.diff': 'diff', '.patch': 'diff',
  '.graphql': 'graphql', '.gql': 'graphql', '.proto': 'protobuf',
  '.dockerfile': 'dockerfile', '.mk': 'makefile', '.cmake': 'cmake',
  '.vim': 'vim', '.asm': 'x86asm', '.s': 'x86asm', '.nasm': 'x86asm',
  '.prisma': 'plaintext', '.sol': 'plaintext', '.lock': 'plaintext', '.toml.lock': 'plaintext',
}

// 文件名（无扩展名）→ 语言。
const LANG_BY_NAME = {
  dockerfile: 'dockerfile', makefile: 'makefile', cmakelists: 'cmake',
  'cmakelists.txt': 'cmake', rakefile: 'ruby', gemfile: 'ruby',
  vagrantfile: 'ruby', jenkinsfile: 'groovy', procfile: 'yaml',
}

// 取高亮语言名（'' = 纯文本）。
export function langOf(name) {
  const n = String(name || '').toLowerCase()
  const ext = extOf(n)
  if (ext && LANG_BY_EXT[ext]) return LANG_BY_EXT[ext]
  if (LANG_BY_NAME[n]) return LANG_BY_NAME[n]
  return ''
}

// 文件树的彩色徽标：{ letter: 扩展名首字母, kind: 配色分类 }。
export function fileBadge(name) {
  const ext = extOf(name).replace('.', '')
  const letter = ext ? ext[0] : (String(name || '?')[0] || '?')
  return { letter, kind: (ext && BADGE_BY_EXT[ext]) || 'other' }
}

// 相对路径 → 绝对路径（项目根已是绝对路径；Windows 盘符写法 D:/... 视为绝对）。
export function absOf(path, root) {
  const s = String(path || '').replace(/\\/g, '/')
  if (!s) return ''
  if (/^[A-Za-z]:\//.test(s) || s.startsWith('/')) return s
  const r = String(root || '').replace(/\\/g, '/').replace(/\/+$/, '')
  return r ? r + '/' + s : s
}

// 绝对路径 → file:/// URL（图片预览直接给 <img>，不走后端读内容）。
export function fileUrl(path) {
  const s = String(path || '').replace(/\\/g, '/')
  if (!s) return ''
  const abs = s.startsWith('/') ? s : '/' + s
  return 'file://' + encodeURI(abs).replace(/#/g, '%23').replace(/\?/g, '%3F')
}

// 目录判定 🔴：后端 list_dir 的 `d` 是**布尔**（v.obj["d"] = boolean(e.d)），
//   老代码按 `d === 1` 判 ⇒ 恒为 false ⇒ 目录全被当文件、子目录永远展不开。
//   这里按「真值」判，兼容布尔 / 1 / "1" 三种口径。
export function isDirEntry(entry) {
  return !!entry && (entry.d === true || entry.d === 1 || entry.d === '1')
}

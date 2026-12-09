// useProjectBrowser.js —— 项目浏览的**状态与数据**（hook）：目录展开/缓存 + 文件预览
// 职责边界：hook 只管「数据与状态」不碰 JSX；组件（ProjectBrowser.jsx）只做「装配 + 空态/错态的呈现」。
// 分层（每个函数 ≤50 行）：本文件 = 组合层，下面两个子 hook 各管一段状态机 —— useDirBrowser（目录树）/ useFilePreview（文件预览）。
import { useCallback, useEffect, useReducer } from 'react'
import { listDir, readTextFile } from '../../../lib/projects'
import { bridgeAvailable } from '../../../lib/bridge'
import { showToast } from '../../../lib/toast'
import { previewKind, langOf, isSvgName } from '../../../lib/pbFiles'
import { resolveSvgSrc } from '../../../lib/svgFallback'

// ---------------- 目录树状态 ----------------
const dirInit = {
  expanded: {},          // path → true
  cache: {},             // path → Entry[]（已加载的子项；undefined = 还没加载）
  loading: {},           // path → true（避免并发双请求）
  failed: {},            // path → { reason, msg }
}

function dirReducer(s, a) {
  switch (a.type) {
    case 'expand/start': return { ...s, loading: { ...s.loading, [a.path]: true }, failed: { ...s.failed, [a.path]: undefined } }
    case 'expand/done':  return { ...s, loading: { ...s.loading, [a.path]: undefined }, cache: { ...s.cache, [a.path]: a.entries }, expanded: { ...s.expanded, [a.path]: true } }
    case 'expand/fail':  return { ...s, loading: { ...s.loading, [a.path]: undefined }, failed: { ...s.failed, [a.path]: a.err } }
    case 'expand/toggle': return { ...s, expanded: { ...s.expanded, [a.path]: !s.expanded[a.path] } }
    case 'collapse/all': return { ...s, expanded: {} }
    default: return s
  }
}

// ---------------- 文件预览状态 ----------------
const fileInit = {
  openFile: null,        // 当前预览的文件（绝对路径）
  openName: '',          // 当前预览的文件名
  openKind: '',          // 当前预览的类型：text / markdown / image
  openLang: '',          // 当前预览的高亮语言（'' = 纯文本；由扩展名查表得出）
  fileText: '',
  fileMeta: null,        // { bytes, truncated }
  fileError: null,       // { reason, msg }
  imgError: null,        // 图片加载失败原因（如实报，不显示空白框）
  imgSrc: '',            // 图片最终用的 src（SVG 走兜底解析后的 data URL）
  imgErrLine: '',        // SVG 兜底也失败时，坏掉的那一行源码（给用户定位用）
}

function fileReducer(s, a) {
  switch (a.type) {
    case 'file/open':  return { ...s, openFile: a.path, openName: a.name, openKind: a.kind, openLang: a.lang || '', fileText: '', fileMeta: null, fileError: null, imgError: null, imgSrc: '', imgErrLine: '' }
    case 'file/done':  return { ...s, fileText: a.text, fileMeta: { bytes: a.bytes, truncated: a.truncated }, fileError: null }
    case 'file/fail':  return { ...s, fileText: '', fileMeta: null, fileError: a.err }
    case 'file/close': return { ...s, openFile: null, openName: '', openKind: '', openLang: '', fileText: '', fileMeta: null, fileError: null, imgError: null, imgSrc: '', imgErrLine: '' }
    case 'img/error':  return { ...s, imgError: a.msg }
    case 'img/svg':    return { ...s, imgSrc: a.src, imgError: a.error || null, imgErrLine: a.errLine || '' }
    default: return s
  }
}

// 列目录失败的提示按错误类型区分：桥不可用 = dev 预览缺口（写死那句只在这个前提下成立）；
//   超时 = 后端未回包（命令未注册 / 后端忙）；其余 = 原样透出 msg。
// 🔴 「dev 预览无文件访问通道」那句只许在 !bridgeAvailable() 时出现 —— 真壳里的 list_dir 超时若也显示这句，会把用户往错误方向带。
function failHint(msg) {
  if (!bridgeAvailable()) return 'dev 预览无文件访问通道（项目浏览需在 memoc 桌面壳内使用）'
  if (/超时$/.test(msg || '')) return '后端 8 秒内未回包（命令未注册或后端忙）。若反复出现请截图反馈。'
  return ''
}

// 目录树：展开 / 折叠 + 条目缓存。
function useDirBrowser(projectId, projectPath) {
  const [s, dispatch] = useReducer(dirReducer, dirInit)

  const toggleDir = useCallback(async (path) => {
    if (s.expanded[path] || s.cache[path]) {
      dispatch({ type: 'expand/toggle', path })
      return
    }
    if (s.loading[path]) return
    dispatch({ type: 'expand/start', path })
    try {
      // 路径传相对项目根（cmdListDir 用 resolvePath 解析；与 read_text_file 同口径）
      // 第一层（path === projectPath）传空字符串：让后端直接用项目根
      const argPath = path === projectPath ? '' : path
      const res = await listDir({ path: argPath, projectId, maxEntries: 2000 })
      dispatch({ type: 'expand/done', path, entries: Array.isArray(res.entries) ? res.entries : [] })
    } catch (e) {
      dispatch({ type: 'expand/fail', path, err: { reason: e?.reason, msg: e?.message || String(e) } })
      showToast(`列目录失败：${e?.message || e}`)
    }
  }, [s.expanded, s.cache, s.loading, projectId, projectPath])

  // 切项目时清展开态（避免 A 项目的展开态泄漏到 B）
  useEffect(() => { dispatch({ type: 'collapse/all' }) }, [projectId])

  return { dir: s, toggleDir }
}

// 文件预览：打开一个文件并读正文（代码/markdown 读文本；图片走 file:/// 直出）。
function useFilePreview(projectId) {
  const [s, dispatch] = useReducer(fileReducer, fileInit)

  // SVG：读源码 → 兜底解析（XML 严格解析失败就退回容错 HTML 解析）→ data URL。
  //   解析不出来 ⇒ 如实报错，并把坏掉的那一行源码带出来（用户能直接定位）。
  const loadSvgSource = useCallback(async (path) => {
    try {
      const res = await readTextFile({ projectId, path })
      if (res.truncated) return
      const r = resolveSvgSrc(res.text || '')
      dispatch({ type: 'img/svg', src: r.src, error: r.error || '', errLine: r.errorLine || '' })
    } catch (e) {
      dispatch({ type: 'img/svg', src: '', error: '读取 SVG 源码失败：' + (e?.message || e), errLine: '' })
    }
  }, [projectId])

  // 搜索命中项可能**不在已展开的树里** ⇒ 这里按绝对路径直接打开，不依赖树的展开状态。
  const openPath = useCallback(async (path, name) => {
    const kind = previewKind(name)
    dispatch({ type: 'file/open', path, name, kind, lang: langOf(name) })
    if (kind === 'image') {
      if (isSvgName(name)) await loadSvgSource(path)
      return
    }
    try {
      const res = await readTextFile({ projectId, path })
      dispatch({ type: 'file/done', text: res.text || '', bytes: res.bytes, truncated: !!res.truncated })
    } catch (e) {
      dispatch({ type: 'file/fail', err: { reason: e?.reason, msg: e?.message || String(e) } })
    }
  }, [projectId])

  const toggleFile = useCallback(async (path, name) => {
    if (s.openFile === path) {
      dispatch({ type: 'file/close' })
      return
    }
    await openPath(path, name)
  }, [s.openFile, openPath])

  const closeFile = useCallback(() => dispatch({ type: 'file/close' }), [])
  const onImgError = useCallback((msg) => dispatch({ type: 'img/error', msg }), [])

  return { file: s, openPath, toggleFile, closeFile, onImgError }
}

// 组合层：把两段状态合成一个 state（组件侧只认这一个）。
export function useProjectBrowser(projectId, projectPath) {
  const { dir, toggleDir } = useDirBrowser(projectId, projectPath)
  const { file, openPath, toggleFile, closeFile, onImgError } = useFilePreview(projectId)

  // 首次加载项目根 —— useEffect 必须无条件执行（与下面 hooks 同段），
  //   不能放在 if 早退之后；否则 hooks 数随 projectId/path 变化 ⇒ React #310。
  const rootLoaded = !!dir.cache[projectPath] || !!dir.loading[projectPath]
  useEffect(() => {
    // 无效态（未选项目 / 项目路径未注册）不发起加载：effect 因 hooks 顺序规则必须在
    // 早退守卫之前声明，但守卫拦不住它 —— 否则挂载即发一条必败的 list_dir
    // （pid=0 + 空 path → 后端回「缺 path（或提供 project_id）」），刚开程序就弹错误 toast。
    if (!projectId || !projectPath) return
    if (!rootLoaded && !dir.failed[projectPath]) toggleDir(projectPath)
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [projectPath])

  // 切项目时关掉上一个项目的预览。
  useEffect(() => { closeFile() }, [projectId])

  const state = { ...dir, ...file }

  // 当前该显示什么：'no-project' | 'no-path' | 'list-failed' | 'loading' | 'ready'
  let status = 'ready'
  if (!projectId) status = 'no-project'
  else if (!projectPath) status = 'no-path'
  else if (dir.failed[projectPath] && !dir.cache[projectPath]) status = 'list-failed'
  else if (!dir.cache[projectPath] && !dir.loading[projectPath]) status = 'loading'

  return {
    state,
    status,
    err: dir.failed[projectPath] || null,
    hint: failHint(dir.failed[projectPath]?.msg),
    toggleDir,
    toggleFile,
    openPath,
    closeFile,
    onImgError,
  }
}

// useWebBrowser.js —— 内置浏览器页签的状态 hook（原生通道 / 降级模式 / 多网址 tab / 本地目录）。
// 组件本体（WebBrowser.jsx）只做组装；纯逻辑（URL 规范化 / tab 运算）在 lib/webBrowser.js。
import { useCallback, useEffect, useRef, useState } from 'react'
import { showToast } from '../../../lib/toast'
import { listDir, pickFiles, pickFolder } from '../../../lib/projects/commands'
import {
  goBack as histBack, goForward as histForward, pushHistory, resolveTarget,
  mergeWebTabs, nextWebTabId, newWebTab, webTabsAfterClose, canAddWebTab, WEB_TAB_MAX,
} from '../../../lib/webBrowser'
import {
  eventServerInfo, installWebBrowserEvents, onWebBrowserEvent,
  webHide, webNav, webOpen, webRect, webSwitch, webClose,
} from '../../../lib/webBrowserBridge'

// 原生窗口没有就位时的兜底矩形（设备像素）。
const FALLBACK_RECT = { x: 0, y: 0, w: 800, h: 600 }

// 原生通道：占位 div 的矩形轮询上报 + C++ 事件订阅。
// 🔴 CEF 不派发 JS resize、也不触发 ResizeObserver ⇒ 只能轮询 getBoundingClientRect。
// 参数：slotRef / onEvent（收到 C++ 事件时的回调）/ enabled。返回：{ reportRect }。
export function useNativeWebSlot(slotRef, onEvent, enabled) {
  // 上报矩形：视口坐标 × devicePixelRatio = 设备像素（C++ 侧再换算成客户区坐标）。
  const reportRect = useCallback(() => {
    const el = slotRef.current
    if (!el) return null
    const r = el.getBoundingClientRect()
    const dpr = (typeof window !== 'undefined' && window.devicePixelRatio) || 1
    const rect = {
      x: Math.round(r.left * dpr),
      y: Math.round(r.top * dpr),
      w: Math.round(r.width * dpr),
      h: Math.round(r.height * dpr),
    }
    webRect(rect).catch(() => {})
    return rect
  }, [slotRef])

  // 轮询上报（页签内容区尺寸变了要同步给原生窗口）。
  useEffect(() => {
    if (!enabled) return undefined
    const t = setInterval(() => reportRect(), 250)
    return () => clearInterval(t)
  }, [reportRect, enabled])

  // 订阅 C++ 推来的事件（web_nav 单个 tab 状态 / web_tabs 全量 tab 状态）。
  useEffect(() => {
    if (!enabled) return undefined
    installWebBrowserEvents()
    return onWebBrowserEvent((ev) => { onEvent(ev) })
  }, [onEvent, enabled])

  // 卸载时隐藏原生窗口（否则它变成孤儿浮在应用上；辅助区关闭 = 组件直接卸载）。
  useEffect(() => () => { webHide().catch(() => {}) }, [])

  return { reportRect }
}

// 原生通道的命令封装（真壳里走 CEF 原生 browser）。
export function useNativeWebControl(reportRect) {
  const open = useCallback((url, tabId) => {
    const rect = reportRect() || FALLBACK_RECT
    return webOpen(url, tabId, rect)
      .then(() => true)
      .catch((e) => { showToast(`打开失败：${e?.message || e}`); return false })
  }, [reportRect])

  const switchTo = useCallback((tabId) => {
    const rect = reportRect() || FALLBACK_RECT
    return webSwitch(tabId, rect).catch(() => {})
  }, [reportRect])

  // 关一批 tab：active = 关完后该激活哪个（前端算好 ⇒ 后端跟随，激活项不会两边错位）。
  const close = useCallback((ids, active) => webClose(ids, active).catch(() => {}), [])

  const nav = useCallback((action, tabId) => { webNav(action, tabId).catch(() => {}) }, [])

  return { open, switchTo, close, nav }
}

// 本地静态服务器信息：端口 + 握手令牌（后端 event_server_info 一次问清）。
// 拿不到（WS 关 / 无桥）⇒ 空对象 ⇒ 本地文件退回 file:// 打开。
export function useStaticServer() {
  const ref = useRef(null)

  // 只问一次（并发调用也只打一次桥）；失败也缓存空值，别每次开文件都问。
  const ensure = useCallback(async () => {
    if (ref.current) return ref.current
    const info = await eventServerInfo().catch(() => null)
    const next = info || { port: 0, token: '' }
    ref.current = next
    return next
  }, [])

  return { ensure }
}

// 降级模式（iframe）的 tab：地址 + 每个 tab 自己的历史栈。
// 参数：tabs = 网址 tab 数组；activeId = 激活 tab；setTabs = 回写。
export function useFallbackTabs(tabs, activeId, setTabs) {
  const tab = tabs.find((t) => Number(t.id) === Number(activeId)) || null
  const [err, setErr] = useState('')
  const [nonce, setNonce] = useState(0)

  // 历史前进/后退（降级模式没有原生 browser ⇒ 自己管栈）。
  const step = useCallback((dir) => {
    if (!tab) return
    const r = dir === 'back' ? histBack(tab.hist) : histForward(tab.hist)
    if (!r.url) return
    setTabs((prev) => prev.map((t) => (Number(t.id) === Number(tab.id)
      ? { ...t, url: r.url, hist: r.hist } : t)))
  }, [tab, setTabs])

  const goBack = useCallback(() => step('back'), [step])
  const goForward = useCallback(() => step('forward'), [step])
  const reload = useCallback(() => setNonce((n) => n + 1), [])

  return { tab, err, setErr, nonce, goBack, goForward, reload }
}

// 降级模式（iframe）的 tab：前端自己管地址与历史（原生模式不需要这一套）。
// 参数：tabs = 网址 tab 数组；tabId = 目标 tab（0 = 新建）；url = 目标地址。
function fallbackOpen(tabs, tabId, url, setTabs, setActiveId) {
  const id = tabId || nextWebTabId(tabs)
  const exists = tabs.some((t) => Number(t.id) === Number(id))
  const fresh = newWebTab(tabs, url)
  const next = exists
    ? tabs.map((t) => (Number(t.id) === Number(id)
      ? { ...t, url, hist: pushHistory(t.hist, url) } : t))
    : [...tabs, { ...fresh, hist: pushHistory(fresh.hist, url) }]
  setTabs(next)
  setActiveId(id)
}

// 在某个 tab 里打开地址（tabId = 0 ⇒ 新建 tab）；到上限就不开新 tab。
export function useWebOpener(args) {
  const { native, nativeCtl, projectPath, ensureStatic, tabs, setTabs, setActiveId } = args

  const openUrl = useCallback(async (tabId, target) => {
    const srv = await ensureStatic()
    const u = resolveTarget(target, projectPath, srv)
    if (!u) { showToast('地址无效：既不是网址也不是本地路径'); return false }
    if (native) {
      // 原生：前端**先**登记 tab（事件按 tabId 回来时要找得到它），再让 C++ 建/加载 browser。
      const id = tabId || nextWebTabId(tabs)
      const exists = tabs.some((t) => Number(t.id) === Number(id))
      // 🔴 到上限就不开新 tab（页签条最多排两行）⇒ 提示用户，别塞成一条细横条。
      if (!exists && !canAddWebTab(tabs)) {
        showToast(`标签页最多 ${WEB_TAB_MAX} 个，关掉一个再开`)
        return false
      }
      setTabs(exists
        ? tabs.map((t) => (Number(t.id) === Number(id) ? { ...t, url: u } : t))
        : [...tabs, { ...newWebTab(tabs, u), url: u }])
      setActiveId(id)
      const ok = await nativeCtl.open(u, id)
      // 后端拒了（上限/失败）⇒ 把刚登记的那颗撤掉，别留一颗点不动的空 tab。
      if (!ok) setTabs((prev) => prev.filter((t) => Number(t.id) !== Number(id)))
      return ok
    }
    fallbackOpen(tabs, tabId, u, setTabs, setActiveId)
    return true
  }, [native, nativeCtl, projectPath, ensureStatic, tabs, setTabs, setActiveId])

  return { openUrl }
}

// 网址 tab 的其它操作：新建 / 切换 / 批量关闭（原生与降级共用同一套语义）。
export function useWebTabRest(args) {
  const { native, nativeCtl, tabs, setTabs, activeId, setActiveId } = args

  // 新建一个空 tab（页签条上的「+」）。
  const newTab = useCallback(async () => {
    if (!canAddWebTab(tabs)) {
      showToast(`标签页最多 ${WEB_TAB_MAX} 个，关掉一个再开`)
      return
    }
    const id = nextWebTabId(tabs)
    setTabs([...tabs, newWebTab(tabs, '')])
    setActiveId(id)
    if (native) await nativeCtl.open('', id)
  }, [native, nativeCtl, tabs, setTabs, setActiveId])

  // 切换到某个 tab。
  const switchTab = useCallback((id) => {
    setActiveId(id)
    if (native) nativeCtl.switchTo(id)
  }, [native, nativeCtl, setActiveId])

  // 关闭一批 tab（单个 × 或右键批量）。
  const closeTabs = useCallback((ids) => {
    const list = (Array.isArray(ids) ? ids : [ids]).map(Number)
    if (!list.length) return
    const next = webTabsAfterClose(tabs, activeId, list)
    setTabs(next.tabs)
    setActiveId(next.active)
    // 激活项跟着发给后端 ⇒ 后端显示的原生窗口与前端高亮的 tab 永远是同一个。
    if (native) nativeCtl.close(list, next.active)
  }, [tabs, activeId, setTabs, setActiveId, native, nativeCtl])

  return { newTab, switchTab, closeTabs }
}

// 网址 tab 的操作合集（打开地址 / 新建 / 切换 / 批量关闭）。
export function useWebTabOps(args) {
  const opener = useWebOpener(args)
  const rest = useWebTabRest(args)
  return { ...opener, ...rest }
}

// 外部请求（markdown 链接）让内置浏览器打开某网址 ⇒ 消费这条请求。
// 参数：req = {url, nonce}（可空）；openUrl = 打开回调；clear = 清掉请求。
export function useWebOpenReq(req, openUrl, clear) {
  const seen = useRef(0)
  useEffect(() => {
    if (!req || !req.url) return
    if (Number(req.nonce) === seen.current) return
    seen.current = Number(req.nonce)
    openUrl(0, req.url)
    clear()
  }, [req, openUrl, clear])
}

// 原生事件回推：web_nav = 单个 tab 的 url / 标题 / 加载态（按 tabId 落到那一个 tab）；
//   web_tabs = 全量 tab 状态（后端自己开的 tab：网页里的链接弹出来的新标签）。
// 参数：setWebTabs = 回写 tab 列表；setWebActive = 回写激活项。返回：onEvent（给 useNativeWebSlot 用）。
export function useWebEvents(setWebTabs, setWebActive) {
  return useCallback((ev) => {
    if (!ev) return
    if (ev.t === 'web_nav') {
      setWebTabs((prev) => prev.map((t) => (Number(t.id) === Number(ev.tabId)
        ? { ...t, url: ev.url || t.url, title: ev.title || '', loading: !!ev.loading,
          canBack: !!ev.canBack, canForward: !!ev.canForward }
        : t)))
      return
    }
    if (ev.t === 'web_tabs') {
      setWebTabs((prev) => mergeWebTabs(prev, ev.tabs))
      if (ev.active !== undefined && ev.active !== null) setWebActive(Number(ev.active))
    }
  }, [setWebTabs, setWebActive])
}

// 页签本体的派生状态与动作（地址栏显示值 / 可否前进后退 / 四个动作）。
export function useWebPanelState(args) {
  const { native, nativeCtl, ops, fb, tab, activeId, draft, setDraft } = args
  const shown = draft || (tab ? tab.url : '')
  const canBack = native ? !!(tab && tab.canBack) : !!(tab && tab.hist && tab.hist.index > 0)
  const canFwd = native
    ? !!(tab && tab.canForward)
    : !!(tab && tab.hist && tab.hist.index < tab.hist.list.length - 1)

  const onGo = useCallback(() => {
    const target = draft || (tab ? tab.url : '')
    setDraft('')
    ops.openUrl(activeId, target)
  }, [draft, tab, activeId, ops, setDraft])

  const back = useCallback(() => {
    if (native) nativeCtl.nav('back', activeId)
    else fb.goBack()
  }, [native, nativeCtl, activeId, fb])

  const forward = useCallback(() => {
    if (native) nativeCtl.nav('forward', activeId)
    else fb.goForward()
  }, [native, nativeCtl, activeId, fb])

  const reload = useCallback(() => {
    if (native) nativeCtl.nav('reload', activeId)
    else fb.reload()
  }, [native, nativeCtl, activeId, fb])

  return { shown, canBack, canFwd, onGo, back, forward, reload }
}

// 本地目录视图：目录内容 + 进入子目录 + 拼出网页文件路径。
export function useLocalDir() {
  const [dir, setDir] = useState('')
  const [entries, setEntries] = useState([])

  // 列目录（后端 list_dir；相对路径按项目根解析，绝对路径原样放行）。
  const loadDir = useCallback(async (p) => {
    const res = await listDir({ path: p })
    setDir(res.path || p)
    setEntries(res.entries || [])
  }, [])

  const enterDir = useCallback((base, name) => {
    loadDir(`${base.replace(/[\\/]+$/, '')}/${name}`).catch((e) => showToast(`进入目录失败：${e?.message || e}`))
  }, [loadDir])

  const pageOf = useCallback((base, name) => `${base.replace(/[\\/]+$/, '')}/${name}`, [])

  return { dir, entries, loadDir, enterDir, pageOf }
}

// 本地文件 / 目录选择：原生对话框（取消 = 无路径，不报错）。
// 参数：open = 打开地址的回调；loadDir = 列目录的回调。返回：{ openLocalFile, openLocalDir }。
export function useLocalPicker(open, loadDir) {
  const openLocalFile = useCallback(async () => {
    try {
      const res = await pickFiles({ title: '选择要打开的网页文件' })
      const p = (res.paths || [])[0]
      if (!p) return
      await open(p)
    } catch (e) {
      showToast(`打开失败：${e?.message || e}`)
    }
  }, [open])

  const openLocalDir = useCallback(async () => {
    try {
      const res = await pickFolder({ title: '选择网页所在目录' })
      if (!res.path) return
      await loadDir(res.path)
    } catch (e) {
      showToast(`打开目录失败：${e?.message || e}`)
    }
  }, [loadDir])

  return { openLocalFile, openLocalDir }
}

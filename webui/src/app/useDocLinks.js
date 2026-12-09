// useDocLinks.js —— markdown 链接的三个动作：开内置浏览器 / 开默认浏览器 / 开「文件查看」。
// 🔴 动作只做「意图」：切辅助页签 + 记一条请求 ⇒ 具体开浏览器 / 读文件由对应组件执行（渲染层不碰桥）。
import { useCallback, useRef } from 'react'
import { openAuxTab } from '../lib/auxTools'
import { addFileTab } from '../lib/fileTabs'
import { openExternalUrl } from '../lib/projects'
import { showToast } from '../lib/toast'

// 参数：app = 壳体状态（aux 页签 + web 请求 + 文件查看的 tab 集合）。
// 返回：{ openBuiltin, openExternal, openFile }（给 MdLinkCtx 的 actions）。
export function useDocLinks(app) {
  const { auxTabs, setAuxTabs, auxTool, setAuxTool, setAuxOpen } = app
  const { setWebReq, fileTabs, setFileTabs, setFileActive } = app
  const seq = useRef(0)

  // 打开某个辅助页签并激活它（页签没开就追加到页签条）。
  const focusAux = useCallback((tool) => {
    const next = openAuxTab(auxTabs, auxTool, tool)
    setAuxTabs(next.tabs)
    setAuxTool(next.active)
    setAuxOpen(true)
  }, [auxTabs, auxTool, setAuxTabs, setAuxTool, setAuxOpen])

  // 用**内置浏览器**打开网址 / 本地网页文件（markdown 里的 html/url 链接的默认动作）。
  const openBuiltin = useCallback((url) => {
    const u = String(url || '').trim()
    if (!u) return
    seq.current += 1
    setWebReq({ url: u, nonce: seq.current })
    focusAux('web')
  }, [focusAux, setWebReq])

  // 用**系统默认浏览器**打开（markdown 右键菜单的显式动作）。
  const openExternal = useCallback((url) => {
    const u = String(url || '').trim()
    if (!u) return
    openExternalUrl(u).catch((e) => showToast(`用默认浏览器打开失败：${e?.message || e}`))
  }, [])

  // 在 aux「文件查看」页签里打开本地文件（超 10 个 ⇒ 淘汰最早的那个）。
  const openFile = useCallback((path) => {
    const p = String(path || '').trim()
    if (!p) return
    const next = addFileTab(fileTabs, p)
    setFileTabs(next.tabs)
    setFileActive(next.active)
    focusAux('fileview')
  }, [fileTabs, focusAux, setFileTabs, setFileActive])

  return { openBuiltin, openExternal, openFile }
}

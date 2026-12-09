// usePbDrawer.js —— 项目浏览「右侧抽屉」的状态与宽度判定（hook）
// 口径（v1.34.4）：辅助区内容盒窄于 PB_DRAWER_MAX_W 时，右侧文件树列从「常驻右列」变成「**右侧抽屉**」—— 鼠标移到面板右缘（.pb-edge 热区）滑出、选中打开文件后自动收起、面板变宽则恢复常驻。
// 🔴 宽度探测必须**三重保障**（CEF 的坑，同 useAuxWidth.js）：resize 事件 + ResizeObserver + 轮询兜底 —— 只靠事件的话抽屉模式永远切不过来。
import { useCallback, useEffect, useState } from 'react'
import { PB_DRAWER_MAX_W } from '../../../lib/pbLayout'

// 轮询兜底周期（ms）。400ms 足够跟手，又不至于把主线程占满。
const POLL_MS = 400

// 抽屉模式判定 + 开关：narrow = 面板窄于阈值（true = 抽屉模式）；open = 抽屉当前是否滑出。
// hostRef 是 **callback ref**（不是 useRef）：面板根节点挂上时才开始测宽度。
// 🔴 为什么不能用 useRef：ProjectBrowser 首次渲染走的是「空态」分支（另一个 .pb 节点，不挂 ref）⇒ ref.current 还是 null ⇒ 永远不进抽屉模式。
export function usePbDrawer() {
  const [narrow, setNarrow] = useState(false)
  const [open, setOpen] = useState(false)
  const [host, setHost] = useState(null)

  useEffect(() => {
    if (!host) return undefined
    const measure = () => setNarrow(host.getBoundingClientRect().width < PB_DRAWER_MAX_W)
    measure()
    // ① ResizeObserver：元素自身尺寸变化（拖中缝、窗口拉宽）时最准。
    let ro = null
    try {
      if (typeof ResizeObserver !== 'undefined') {
        ro = new ResizeObserver(measure)
        ro.observe(host)
      }
    } catch (_) { /* 老内核没有 RO ⇒ 靠 ② 兜底 */ }
    // ② 轮询兜底：CEF 里窗口/容器变了但事件与 RO 都不回调（实测）。
    const timer = setInterval(measure, POLL_MS)
    return () => {
      if (ro) { try { ro.disconnect() } catch (_) { /* ignore */ } }
      clearInterval(timer)
    }
  }, [host])

  // 变宽 ⇒ 恢复常驻右列 ⇒ 抽屉态作废（否则下次变窄时它会莫名其妙地弹出来）。
  useEffect(() => { if (!narrow) setOpen(false) }, [narrow])

  const openDrawer = useCallback(() => setOpen(true), [])
  const closeDrawer = useCallback(() => setOpen(false), [])

  return { narrow, open, hostRef: setHost, openDrawer, closeDrawer }
}

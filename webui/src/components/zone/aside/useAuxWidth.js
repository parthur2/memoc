// useAuxWidth.js —— 辅助区（`.aux`）的**宽度口径**：恢复 / 自适应 / 中缝拖动 / 双击复位
// 宽度只有一个来源：CSS 变量 `--aux-w`（写在 .aux 上）；拖动时直接改内联 flex/width（不重渲），松手后写 localStorage。
// 口径（v1.32.0）：DEFAULT_W 560 / MIN_W 360；用户没拖过中缝时**随窗口自适应**，拖过或双击复位过 ⇒ 固定用用户的值（userSetRef）。
import { useEffect, useRef } from 'react'

export const LS_KEY = 'memoc.aux.width.v2'
export const MIN_W = 360
export const DEFAULT_W = 560
const MAX_RATIO = 0.7        // 主区 70%
const WINDOW_RESERVE = 313   // 左栏 220 + 图标轨 45 + 余量 48
const WINDOW_RATIO = 0.45    // 辅助区占「窗口 - 预留」的比例

// 自适应默认宽：宽窗给 DEFAULT_W；窄窗按「窗口 - 预留」的比例收（不低于 MIN_W）。
export function adaptiveWidth() {
  const avail = Math.max(0, (window.innerWidth || DEFAULT_W + WINDOW_RESERVE) - WINDOW_RESERVE)
  return Math.min(DEFAULT_W, Math.max(MIN_W, Math.round(avail * WINDOW_RATIO)))
}

// 把 width 写进 CSS 变量（拖动连续更新不会触发 React 重渲）
function useAuxWidthVar(rootRef, width) {
  useEffect(() => {
    if (rootRef.current) rootRef.current.style.setProperty('--aux-w', `${width}px`)
  }, [width])
}

// 启动时从 localStorage 恢复一次
function useAuxWidthRestore({ restoredRef, userSetRef, onWidthChange }) {
  useEffect(() => {
    if (restoredRef.current) return
    restoredRef.current = true
    let v = 0
    try { v = parseInt(localStorage.getItem(LS_KEY) || '', 10) } catch (_) { /* ignore */ }
    if (v >= MIN_W && Number.isFinite(v)) { userSetRef.current = true; onWidthChange(v); return }
    // 没存过（首次运行 / 换版作废旧键）：按窗口宽度自适应。
    onWidthChange(adaptiveWidth())
  }, [onWidthChange])
}

// 窗口尺寸变了还没拖过中缝 ⇒ 跟着变（窗口一大就该把宽度让给预览列）。
// 🔴 CEF 的坑（实测）：用 Win32 拉宽窗口时视口确实变了，却**既不派发 JS 的 resize 事件，也不触发 ResizeObserver 回调**
//   （实测两个计数都是 0）⇒ 只靠事件的话辅助区会永远卡在**启动时**算出来的宽度 ⇒ 三重保障：resize 事件 + ResizeObserver + 轮询 window.innerWidth。
function useAuxWidthAutoFollow({ userSetRef, onWidthChange }) {
  useEffect(() => {
    function onResize() {
      if (userSetRef.current) return
      onWidthChange(adaptiveWidth())
    }
    window.addEventListener('resize', onResize)
    let ro = null
    try {
      if (typeof ResizeObserver !== 'undefined' && document.documentElement) {
        ro = new ResizeObserver(() => onResize())
        ro.observe(document.documentElement)
      }
    } catch (_) { /* 老内核没有 ResizeObserver ⇒ 靠 ③ 兜底 */ }
    // ③ 兜底轮询：只读一个属性，代价可忽略；只在宽度真的变了才动手。
    let lastW = window.innerWidth
    const timer = setInterval(() => {
      if (userSetRef.current) return
      if (window.innerWidth === lastW) return
      lastW = window.innerWidth
      onWidthChange(adaptiveWidth())
    }, 500)
    return () => {
      window.removeEventListener('resize', onResize)
      if (ro) { try { ro.disconnect() } catch (_) { /* ignore */ } }
      clearInterval(timer)
    }
  }, [onWidthChange])
}

// 中缝拖动：拿 `[data-splitter]` 节点（Shell.jsx 渲染），挂 pointer 事件。
// 中缝拖动的指针事件处理（一次拖动共用同一份拖动态）。
function createSplitterHandlers({ sp, aux, main, userSetRef, widthRef, onWidthChange }) {
    let dragging = false
    let startX = 0
    let startW = widthRef.current

    function onDown(e) {
      dragging = true
      userSetRef.current = true
      startX = e.clientX
      startW = aux.getBoundingClientRect().width
      sp.classList.add('drag')
      try { sp.setPointerCapture(e.pointerId) } catch (_) { /* ignore */ }
      e.preventDefault()
    }
    function onMove(e) {
      if (!dragging) return
      const w = startW - (e.clientX - startX)
      const rect = main.getBoundingClientRect()
      const max = Math.round(rect.width * MAX_RATIO)
      let clamped = w
      if (clamped < MIN_W) clamped = MIN_W
      if (clamped > max) clamped = max
      aux.style.flex = `0 0 ${clamped}px`
      aux.style.width = `${clamped}px`
      onWidthChange(clamped)
    }
    function onUp(e) {
      if (!dragging) return
      dragging = false
      sp.classList.remove('drag')
      try { sp.releasePointerCapture(e.pointerId) } catch (_) { /* ignore */ }
      try {
        const cur = aux.getBoundingClientRect().width
        localStorage.setItem(LS_KEY, String(Math.round(cur)))
      } catch (_) { /* ignore */ }
    }
    function onDblClick() {
      userSetRef.current = true
      onWidthChange(DEFAULT_W)
      aux.style.flex = ''
      aux.style.width = ''
      try { localStorage.setItem(LS_KEY, String(DEFAULT_W)) } catch (_) { /* ignore */ }
    }

  return { onDown, onMove, onUp, onDblClick }
}

function useAuxWidthSplitter({ rootRef, userSetRef, widthRef, onWidthChange }) {
  useEffect(() => {
    const sp = document.querySelector('[data-splitter]')
    const aux = rootRef.current
    // .main（直接父）
    const main = aux ? aux.parentElement : null
    if (!sp || !aux || !main) return

    const { onDown, onMove, onUp, onDblClick } = createSplitterHandlers({
      sp, aux, main, userSetRef, widthRef, onWidthChange,
    })

    sp.addEventListener('pointerdown', onDown)
    sp.addEventListener('pointermove', onMove)
    sp.addEventListener('pointerup', onUp)
    sp.addEventListener('pointercancel', onUp)
    sp.addEventListener('dblclick', onDblClick)
    return () => {
      sp.removeEventListener('pointerdown', onDown)
      sp.removeEventListener('pointermove', onMove)
      sp.removeEventListener('pointerup', onUp)
      sp.removeEventListener('pointercancel', onUp)
      sp.removeEventListener('dblclick', onDblClick)
    }
  }, [onWidthChange])
}

export function useAuxWidth({ width, onWidthChange }) {
  const rootRef = useRef(null)
  // 用户**显式**设过宽度（拖过中缝 / 双击复位 / 旧版本存过）⇒ 不再自适应，跟随用户。
  const userSetRef = useRef(false)
  const restoredRef = useRef(false)
  const widthRef = useRef(width)
  widthRef.current = width
  useAuxWidthVar(rootRef, width)
  useAuxWidthRestore({ restoredRef, userSetRef, onWidthChange })
  useAuxWidthAutoFollow({ userSetRef, onWidthChange })
  useAuxWidthSplitter({ rootRef, userSetRef, widthRef, onWidthChange })

  return { rootRef }
}
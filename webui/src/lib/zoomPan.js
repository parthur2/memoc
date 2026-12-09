// zoomPan.js —— 「缩放 + 按住拖动平移 + 滚轮缩放」的公共能力（图片 / mermaid 图共用一套）。
//   「扩大svg或者扩大mermaid流程图后，鼠标按住后是移动图像查看位置方便查看，而不是选择」
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import { useCallback, useRef, useState } from 'react'

export const ZOOM_MIN = 0.1
export const ZOOM_MAX = 8
export const ZOOM_STEP = 1.25

// 缩放钳制（非法值退回 100%）。
export function clampZoom(v, min = ZOOM_MIN, max = ZOOM_MAX) {
  const n = Number(v)
  if (!isFinite(n) || n <= 0) return 1
  return Math.min(max, Math.max(min, n))
}

// 按方向步进：dir >= 0 放大，dir < 0 缩小。
export function zoomBy(v, dir, step = ZOOM_STEP, min = ZOOM_MIN, max = ZOOM_MAX) {
  const s = dir >= 0 ? step : 1 / step
  return clampZoom(clampZoom(v, min, max) * s, min, max)
}

// 平移边界：缩放后的内容比容器大出来多少，就允许平移多少（居中假设）。
export function clampPan(pan, el, zoom) {
  const p = pan || { x: 0, y: 0 }
  if (!el) return { x: p.x || 0, y: p.y || 0 }
  const host = el.parentElement
  const ew = el.offsetWidth || 0
  const eh = el.offsetHeight || 0
  const cw = host ? host.clientWidth : 0
  const ch = host ? host.clientHeight : 0
  const maxX = Math.max(0, (ew * zoom - cw) / 2)
  const maxY = Math.max(0, (eh * zoom - ch) / 2)
  return {
    x: Math.min(maxX, Math.max(-maxX, p.x || 0)),
    y: Math.min(maxY, Math.max(-maxY, p.y || 0)),
  }
}

// 拖动多少像素才算「拖了」（低于这个值当作点击）。
const DRAG_THRESHOLD = 4

// 公共 hook：受控的 zoom / pan + 滚轮缩放 + 按住拖动平移。
//   zoom / pan 由调用方持有；onZoom 收到**绝对值**，onPan 收到 {x, y}。

function useZoomPanState() {
  const elRef = useRef(null)
  const wheelElRef = useRef(null)
  const dragRef = useRef(null)
  const draggedRef = useRef(false)
  const [dragging, setDragging] = useState(false)
  return { dragRef, draggedRef, dragging, elRef, setDragging, wheelElRef }
}

function useZoomConfig(props) {
  const { zoom, onZoom, pan, onPan, step = ZOOM_STEP, min = ZOOM_MIN, max = ZOOM_MAX } = props

  // 全部走 ref 读取 ⇒ 下面几个回调的身份是稳定的（不会每帧重挂监听）。
  const zoomRef = useRef(zoom)
  zoomRef.current = zoom
  const panRef = useRef(pan)
  panRef.current = pan
  const onZoomRef = useRef(onZoom)
  onZoomRef.current = onZoom
  const onPanRef = useRef(onPan)
  onPanRef.current = onPan
  const cfgRef = useRef({ step, min, max })
  cfgRef.current = { step, min, max }
  return { cfgRef, onPanRef, onZoomRef, panRef, zoomRef }
}

function useZoomWheel(state, cfg) {
  const { elRef, wheelElRef } = state
  const { cfgRef, onZoomRef, zoomRef } = cfg

  // 滚轮：上滚放大 / 下滚缩小；preventDefault 掉页面滚动。
  const onWheel = useCallback((e) => {
    e.preventDefault()
    const c = cfgRef.current
    const dir = e.deltaY < 0 ? 1 : -1
    onZoomRef.current(zoomBy(zoomRef.current, dir, c.step, c.min, c.max))
  }, [])

  // 回调 ref：元素挂上来就装滚轮监听，换元素/卸载时拆掉。
  const attachRef = useCallback((el) => {
    if (wheelElRef.current) {
      wheelElRef.current.removeEventListener('wheel', onWheel)
      wheelElRef.current = null
    }
    elRef.current = el
    if (el) {
      el.addEventListener('wheel', onWheel, { passive: false })
      wheelElRef.current = el
    }
  }, [onWheel])

  return { attachRef, onWheel }
}

function useZoomDrag(state, cfg) {
  const { dragRef, draggedRef, elRef, setDragging } = state
  const { onPanRef, panRef, zoomRef } = cfg

  const onPointerDown = useCallback((e) => {
    if (e.button !== undefined && e.button !== 0) return
    const el = elRef.current
    if (!el) return
    e.preventDefault()
    draggedRef.current = false
    const p = panRef.current || { x: 0, y: 0 }
    dragRef.current = { id: e.pointerId, x: e.clientX, y: e.clientY, ox: p.x || 0, oy: p.y || 0 }
    setDragging(true)
    try { el.setPointerCapture(e.pointerId) } catch (e2) { /* 老内核不支持就算了 */ }
  }, [])

  const onPointerMove = useCallback((e) => {
    const d = dragRef.current
    if (!d || d.id !== e.pointerId) return
    const dx = e.clientX - d.x
    const dy = e.clientY - d.y
    if (Math.abs(dx) > DRAG_THRESHOLD || Math.abs(dy) > DRAG_THRESHOLD) draggedRef.current = true
    const next = clampPan({ x: d.ox + dx, y: d.oy + dy }, elRef.current, zoomRef.current)
    onPanRef.current(next)
  }, [])

  const endDrag = useCallback((e) => {
    const d = dragRef.current
    if (!d) return
    if (e && e.pointerId !== undefined && d.id !== e.pointerId) return
    dragRef.current = null
    setDragging(false)
  }, [])

  // 「刚才这一下是不是拖动」——用来区分「拖动」与「点击」（点击才进全屏）。
  const consumeDrag = useCallback(() => {
    const v = draggedRef.current
    draggedRef.current = false
    return v
  }, [])

  return { consumeDrag, endDrag, onPointerDown, onPointerMove }
}

export function useZoomPan(props) {
  const { pan, zoom } = props
  const state = useZoomPanState()
  const cfg = useZoomConfig(props)
  const wheel = useZoomWheel(state, cfg)
  const drag = useZoomDrag(state, cfg)

  // transform 组合器：平移 → 缩放 → （调用方再补旋转）。
  const transform = useCallback((extra) => {
    const p = pan || { x: 0, y: 0 }
    const base = `translate(${p.x || 0}px, ${p.y || 0}px) scale(${zoom})`
    return extra ? `${base} ${extra}` : base
  }, [pan, zoom])

  return {
    attachRef: wheel.attachRef,
    bind: { onPointerDown: drag.onPointerDown, onPointerMove: drag.onPointerMove, onPointerUp: drag.endDrag, onPointerCancel: drag.endDrag },
    dragging: state.dragging,
    consumeDrag: drag.consumeDrag,
    transform,
  }
}
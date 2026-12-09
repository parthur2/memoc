// shared/VirtualMsgList.jsx —— 变高消息列表的**虚拟化**渲染（只挂视口附近的一段）。
// 为什么：会话条数无上限 ⇒ 全量挂进 DOM ⇒ 渲染进程被撑爆（2026-11-01 事故）。
// 口径：高度实测缓存（ResizeObserver）；没量过的用估高（冻结均值）⇒ 偏移表是混合值。
import { useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState } from 'react'
import { buildOffsets, diffObserved, heightsStale, indexAt, visibleRange, DEFAULT_ITEM_H, OVERSCAN } from '../../lib/vlist'
import { BOTTOM_EPS } from '../../lib/convScroll'

// 少于这么多条就不虚拟化（短会话走老路 ⇒ 零回归；虚拟列表只在长会话启用）。
export const VIRTUAL_MIN = 60

// 高度表：实测高度按 id 存；ResizeObserver 量到变化就 bump 一版（⇒ 重算偏移表）。
// 🔴 估高**冻结**：量到第一批就用它的均值当估高，之后不再变。
//    估高一变 ⇒ 全部偏移都变 ⇒ 滚动位置跟着漂（实测窗口在 m158↔m171 之间来回跳）。
function useMeasuredHeights(items) {
  const heightsRef = useRef(new Map())
  const estRef = useRef(0)
  const roRef = useRef(null)
  const [version, setVersion] = useState(0)
  // 观察器在**第一次测量前**就要就位（被动 effect：挂载后随第一帧建好，下一次渲染开始量）。
  useEffect(() => {
    if (typeof ResizeObserver === 'undefined') return undefined
    const ro = new ResizeObserver((entries) => {
      let changed = false
      for (const e of entries) {
        const id = e.target.getAttribute('data-vid')
        if (!id) continue
        const h = e.target.offsetHeight
        if (heightsRef.current.get(id) !== h) {
          heightsRef.current.set(id, h)
          changed = true
        }
      }
      if (!changed) return
      if (!estRef.current) {
        let sum = 0
        let n = 0
        for (const h of heightsRef.current.values()) { sum += h; n++ }
        if (n) estRef.current = sum / n
      }
      setVersion((v) => v + 1)
    })
    roRef.current = ro
    return () => ro.disconnect()
  }, [])
  // 换了会话/换了 Agent ⇒ 旧高度表全是死条目 ⇒ 作废（跨会话白占内存）。
  useLayoutEffect(() => {
    if (!heightsStale(heightsRef.current, items)) return
    heightsRef.current.clear()
    estRef.current = 0
    setVersion((v) => v + 1)
  }, [items])
  const heights = useMemo(
    () => items.map((it) => heightsRef.current.get(it.id) || 0), [items, version])
  return { heights, version, roRef, est: estRef.current || DEFAULT_ITEM_H }
}

// 滚动容器是本组件的**祖先** ⇒ React 自底向上挂 ref ⇒ 首次 layout effect 里
//   scrollRef.current 还是 null ⇒ 必须等 passive effect（提交完成后）才拿得到。
function useScrollEl(scrollRef) {
  const [scrollEl, setScrollEl] = useState(null)
  const elRef = useRef(null)
  useEffect(() => {
    const el = scrollRef.current
    if (el && el !== elRef.current) {
      elRef.current = el
      setScrollEl(el)
    }
  })
  return scrollEl
}

// 「贴底」状态：用户想不想看最新（贴底 ⇒ 视口锁死底部；不贴底 ⇒ 别抢他的滚动位置）。
// 🔴 extentRef = 「上一次稳定时」的内容高度：贴底判据必须用它 —— 内容长高那一瞬 scrollTop 还没动，
//    用新高度算离底距离会差几百 px ⇒ 误判成「用户滚上去了」⇒ 跟随彻底停摆（长会话必现）。
function useBottomState(scrollEl) {
  const atBottomRef = useRef(true)
  const extentRef = useRef(0)
  // 是否贴着底：按**上一次的高度**算离底距离（阈值同 Conv 的 BOTTOM_EPS ⇒ 两边判定一致，不互相打架）。
  const atBottomNow = useCallback(() => {
    if (!scrollEl) return true
    const extent = extentRef.current || scrollEl.scrollHeight
    return extent - (scrollEl.scrollTop + scrollEl.clientHeight) < BOTTOM_EPS
  }, [scrollEl])
  return { atBottomRef, extentRef, atBottomNow }
}

// 窗口计算 + 锚点（滚动位置 ↔ 渲染区间的映射）。
function useVirtualWindow({ offsets, items, scrollEl, overscan, version, listRef }) {
  const anchorRef = useRef(null)
  const { atBottomRef, extentRef, atBottomNow } = useBottomState(scrollEl)
  const [range, setRange] = useState(() => {
    const n = items.length
    return { start: Math.max(0, n - 1 - OVERSCAN * 2), end: n - 1 }
  })
  // 视口顶在**内容坐标**里的位置（列表上方还有提示条 ⇒ 要减掉它的偏移）。
  const contentTopOf = useCallback(() => {
    if (!scrollEl || !listRef.current) return 0
    return listRef.current.getBoundingClientRect().top
      - scrollEl.getBoundingClientRect().top + scrollEl.scrollTop
  }, [scrollEl, listRef])
  const syncRange = useCallback(() => {
    if (!scrollEl) return
    const r = visibleRange(offsets, scrollEl.scrollTop - contentTopOf(), scrollEl.clientHeight, overscan)
    if (atBottomNow() && items.length) r.end = items.length - 1
    setRange((prev) => (prev && prev.start === r.start && prev.end === r.end ? prev : r))
  }, [offsets, overscan, contentTopOf, atBottomNow, scrollEl, items.length])
  // 锚点：视口首条（按 id 记）+ 它在内容坐标里的顶。
  const updateAnchor = useCallback(() => {
    if (!scrollEl) return
    const idx = indexAt(offsets, scrollEl.scrollTop - contentTopOf())
    const id = items[idx] ? items[idx].id : null
    anchorRef.current = { id, top: offsets[idx] }
  }, [offsets, items, contentTopOf, scrollEl])
  const handleScroll = useCallback(() => {
    syncRange()
    updateAnchor()
    atBottomRef.current = atBottomNow()
  }, [syncRange, updateAnchor, atBottomNow])
  const scrollToId = useCallback((id) => {
    if (!scrollEl) return
    const idx = items.findIndex((m) => m.id === id)
    if (idx < 0) return
    scrollEl.scrollTop = Math.max(0,
      contentTopOf() + offsets[idx] - Math.floor(scrollEl.clientHeight / 2))
    updateAnchor()
  }, [items, offsets, contentTopOf, updateAnchor, scrollEl])
  useLayoutEffect(() => { syncRange() }, [syncRange, version, items.length])
  return { range, syncRange, updateAnchor, handleScroll, scrollToId,
    anchorRef, atBottomRef, extentRef, atBottomNow }
}

// 贴底（只做一次）+ 滚动监听。
function useScrollEffects({ scrollEl, syncRange, updateAnchor, handleScroll, extentRef }) {
  const stuckRef = useRef(false)
  useEffect(() => {
    if (!scrollEl || stuckRef.current) return
    stuckRef.current = true
    if (scrollEl.scrollTop <= 0 && scrollEl.scrollHeight > scrollEl.clientHeight) {
      scrollEl.scrollTop = scrollEl.scrollHeight
    }
    extentRef.current = scrollEl.scrollHeight
    syncRange()
    updateAnchor()
  }, [scrollEl, syncRange, updateAnchor, extentRef])
  useEffect(() => {
    if (!scrollEl) return undefined
    const onScroll = () => handleScroll()
    scrollEl.addEventListener('scroll', onScroll, { passive: true })
    return () => scrollEl.removeEventListener('scroll', onScroll)
  }, [scrollEl, handleScroll])
}

// 贴底 / 锚点校正：偏移变了（估高被实测修正、新消息追加）就把视口摆回正确的位置。
// 🔴 两条分支：**在底部 ⇒ 贴底**（用户想看最新就别动他）；**不在底部 ⇒ 保住锚点**（别抢他的滚动位置）。
function useAnchorFix({ offsets, items, scrollEl, anchorRef, atBottomRef, extentRef }) {
  useLayoutEffect(() => {
    if (!scrollEl) return
    const prev = anchorRef.current
    const extent = scrollEl.scrollHeight
    const grew = extent > extentRef.current
    // 🔴 先读 scrollHeight（强制浏览器把布局刷到最新）再设 scrollTop：
    //    否则浏览器会拿**旧高度**去钳位 ⇒ 校正被截断 ⇒ 内容停在半路（末尾少一条）。
    const maxTop = Math.max(0, extent - scrollEl.clientHeight)
    if (atBottomRef.current) {
      // 贴着底 ⇒ **一直贴底**：内容长高（新增消息 / 估高被实测修正）都不能把我们带离底部。
      // 贴底位置用**真实滚动范围**（maxTop），不用估高算的位置（估高偏一点就停在半路）。
      if (grew) scrollEl.scrollTop = maxTop
      extentRef.current = extent
      if (prev && prev.id) {
        const idx = items.findIndex((m) => m.id === prev.id)
        if (idx >= 0) anchorRef.current = { id: prev.id, top: offsets[idx] }
      }
      return
    }
    if (!prev || !prev.id) return
    const idx = items.findIndex((m) => m.id === prev.id)
    if (idx < 0) return
    const top = offsets[idx]
    if (top === prev.top) return
    scrollEl.scrollTop = Math.min(maxTop, Math.max(0, scrollEl.scrollTop + (top - prev.top)))
    anchorRef.current = { id: prev.id, top }
  }, [offsets, items, scrollEl, anchorRef, atBottomRef, extentRef])
}

// 观察高度 + 对外接口（按 id 跳到某条消息）。
function useMeasureAndApi({ roRef, listRef, onApi, scrollToId }) {
  // 已观察的节点（id → 元素）：滚出虚拟窗口的必须 unobserve。
  // 🔴 观察器只该看着**当前挂着的**节点 ⇒ 滚走的要摘掉，否则观察集合只增不减
  //    （Chromium 实测会回收脱离节点，但别的引擎策略不同，别依赖浏览器大发慈悲）。
  const observedRef = useRef(new Map())
  useLayoutEffect(() => {
    const ro = roRef.current
    const list = listRef.current
    if (!ro || !list) return
    const now = new Map()
    for (const el of list.querySelectorAll('[data-vid]')) {
      const id = el.getAttribute('data-vid')
      if (id) now.set(id, el)
    }
    const { add, remove } = diffObserved(observedRef.current, now)
    for (const id of remove) {
      const el = observedRef.current.get(id)
      if (el) ro.unobserve(el)
      observedRef.current.delete(id)
    }
    for (const id of add) {
      const el = now.get(id)
      if (!el) continue
      ro.observe(el)
      observedRef.current.set(id, el)
    }
  })
  useEffect(() => {
    if (!onApi) return
    // observedIds 是诊断口：真机/e2e 用它核对「观察集合没随滚动膨胀」。
    onApi({ scrollToId, observedIds: () => [...observedRef.current.keys()] })
  }, [onApi, scrollToId])
}

// 虚拟消息列表：items = [{id, ...}]；renderItem(item, index) ⇒ 节点。
export default function VirtualMsgList({
  items = [], renderItem, scrollRef, overscan = OVERSCAN, onApi,
}) {
  const { heights, version, roRef, est } = useMeasuredHeights(items)
  const scrollEl = useScrollEl(scrollRef)
  const listRef = useRef(null)
  const offsets = useMemo(() => buildOffsets(heights, est), [heights, est])
  const w = useVirtualWindow({ offsets, items, scrollEl, overscan, version, listRef })
  useScrollEffects({ scrollEl, syncRange: w.syncRange, updateAnchor: w.updateAnchor,
    handleScroll: w.handleScroll, extentRef: w.extentRef })
  useAnchorFix({ offsets, items, scrollEl, anchorRef: w.anchorRef, atBottomRef: w.atBottomRef,
    extentRef: w.extentRef })
  useMeasureAndApi({ roRef, listRef, onApi, scrollToId: w.scrollToId })
  const maxIdx = items.length - 1
  const start = w.range ? Math.min(w.range.start, maxIdx) : 0
  const end = w.range ? Math.min(w.range.end, maxIdx) : -1
  const total = offsets[offsets.length - 1] || 0
  return (
    <div className="vlist" ref={listRef} style={{ height: `${total}px` }}>
      {end >= start
        ? items.slice(start, end + 1).map((it, k) => {
          const i = start + k
          return (
            <div key={it.id} className="vlist-item" data-vid={it.id}
              style={{ transform: `translateY(${offsets[i]}px)` }}>
              {renderItem(it, i)}
            </div>
          )
        })
        : null}
    </div>
  )
}

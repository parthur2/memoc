// vlist.js —— 变高列表的**虚拟化**内核（纯函数，可单测）。
// 为什么要有：会话条数无上限 ⇒ 全量挂进 DOM 会撑爆渲染进程（2026-11-01 事故）。
export const DEFAULT_ITEM_H = 120
// 未测量条目的估高（px）；OVERSCAN = 视口上下各多渲染几条（防快速滚动露白）。
export const OVERSCAN = 4

// 高度数组（按 items 顺序）→ 偏移表（offsets[i] = 第 i 条的顶；末位 = 总高）。
export function buildOffsets(heights, defaultH = DEFAULT_ITEM_H) {
  const n = heights.length
  const offsets = new Array(n + 1)
  offsets[0] = 0
  for (let i = 0; i < n; i++) {
    const h = heights[i] > 0 ? heights[i] : defaultH
    offsets[i + 1] = offsets[i] + h
  }
  return offsets
}

// 实测高度的均值（当估高用；比写死常量准得多 ⇒ 顶部插入时的位置校正误差小）。
export function averageHeight(heights) {
  let sum = 0
  let n = 0
  for (const h of heights) {
    if (h > 0) { sum += h; n++ }
  }
  return n ? sum / n : 0
}

// 二分：视口顶 top 落在哪一条上（该条的底边越过 top ⇒ 它是视口首条）。
export function indexAt(offsets, top) {
  const n = offsets.length - 1
  if (n <= 0) return 0
  if (top <= 0) return 0
  let lo = 0
  let hi = n - 1
  while (lo < hi) {
    const mid = (lo + hi) >> 1
    if (offsets[mid + 1] <= top) lo = mid + 1
    else hi = mid
  }
  return lo
}

// 视口 [top, top+vh] ⇒ 要渲染的区间 [start, end]（含 overscan 两端）。
export function visibleRange(offsets, top, vh, overscan = OVERSCAN) {
  const n = offsets.length - 1
  if (n <= 0) return { start: 0, end: -1 }
  const first = indexAt(offsets, top)
  let last = indexAt(offsets, top + Math.max(0, vh))
  if (last < first) last = first
  return {
    start: Math.max(0, first - overscan),
    end: Math.min(n - 1, last + overscan),
  }
}

// 区间里有多少条（自证用：DOM 里到底挂了几条）。
export function rangeCount(range) {
  if (!range || range.end < range.start) return 0
  return range.end - range.start + 1
}

// 观察集合的增量：这一轮新出现的（要 observe）与消失的（要 unobserve）。
// 🔴 必须按**元素身份**比、不能按 id 比：同一条消息滚出窗口再滚回来 ⇒ id 相同但 DOM 节点是新的（只按 id 比 ⇒ 旧节点漏摘）。
// 参数：prev = 上一轮已观察的 Map(id→元素)；next = 这一轮 DOM 里的 Map(id→元素)。返回：{ add, remove }（id 数组）。
export function diffObserved(prev, next) {
  const p = prev || new Map()
  const n = next || new Map()
  const add = []
  const remove = []
  n.forEach((el, id) => { if (p.get(id) !== el) add.push(id) })
  p.forEach((el, id) => { if (n.get(id) !== el) remove.push(id) })
  return { add, remove }
}

// 高度表是否已失效：当前列表的 id 与表里的 id 毫无交集 ⇒ 换会话/换 Agent 了 ⇒ 旧表全是死条目。
// 参数：heights = 实测高度表 Map(id→px)；items = 当前列表。返回：布尔。
export function heightsStale(heights, items) {
  if (!heights || heights.size === 0) return false
  const list = items || []
  if (!list.length) return false
  for (const it of list) if (heights.has(it.id)) return false
  return true
}

// memGuard.js —— 渲染进程内存水位的**接收端**（C++ 看门狗在 RSS 越过降级线时推事件过来）。
// 口径：high=true ⇒ 页面主动降级（收起展开内容 / 缩小轮次窗口），目标是**别走到被 OOM 打死那一步**。
// 🔴 判定归后端（前端看不到渲染进程水位）⇒ 前端只渲染。
import { useSyncExternalStore } from 'react'
import { showToast } from './toast'

// 当前水位状态（high + 峰值 MB）。整体替换 ⇒ 快照引用稳定，useSyncExternalStore 才不会死循环。
let state = { high: false, rssMb: 0 }
const listeners = new Set()

// 读快照（useSyncExternalStore 用）。
export function getMemGuard() {
  return state
}

// 订阅水位变化；返回取消订阅函数。
export function subscribeMemGuard(fn) {
  listeners.add(fn)
  return () => listeners.delete(fn)
}

// 收到水位事件（high 为真/假，rssMb 为渲染进程峰值工作集 MB）。
export function setMemGuard(high, rssMb) {
  const h = !!high
  const mb = Number(rssMb) || 0
  if (state.high === h && state.rssMb === mb) return
  const wasHigh = state.high
  state = { high: h, rssMb: mb }
  for (const fn of listeners) {
    try { fn() } catch (_) { /* 单个订阅者出错不影响其他 */ }
  }
  if (h && !wasHigh) showToast(`渲染进程内存偏高（${mb}MB），已自动收起展开内容`)
  if (!h && wasHigh) showToast(`渲染进程内存已回落（${mb}MB）`)
}

// 装 C++ → JS 的接入口（必须在 React 挂载前装 ⇒ 早期事件不丢）。
export function installMemGuard() {
  if (typeof window === 'undefined') return
  window.__memocMemGuard = (high, rssMb) => setMemGuard(high, rssMb)
  window.__memocMemGuardState = getMemGuard
}

// React 订阅（组件据此降级；high 的**上升沿**才动作，避免反复收起/展开）。
export function useMemGuard() {
  return useSyncExternalStore(subscribeMemGuard, getMemGuard, getMemGuard)
}

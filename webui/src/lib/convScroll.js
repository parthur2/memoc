// convScroll.js —— 对话区滚动跟随判定（纯逻辑；DOM 只给量，判定都在这）。
// 三个问题：离底多远、要不要跟随滚到底、「跳到最新消息」按钮要不要显示。

export const BOTTOM_EPS = 48

// 滚动容器的三个几何量（只取判定要用的，别的一律不碰）。
export function metricsOf(el) {
  return { scrollHeight: el.scrollHeight, scrollTop: el.scrollTop, clientHeight: el.clientHeight }
}

// 离底部还有多远（px）；内容比视口矮时是负数（已经在底部之下）。
export function distToBottom(m) {
  return m.scrollHeight - m.scrollTop - m.clientHeight
}

// 是否贴着底部（阈值内都算在底部，免得像素级抖动就不跟随了）。
export function isAtBottom(m, eps = BOTTOM_EPS) {
  return distToBottom(m) < eps
}

// 要不要跟随滚到底：内容变高 + 用户本来就在底部。
// atBottom = 滚动事件记下的「用户意图在底部」；distBefore = 增长前的离底距离。
export function shouldFollow({ heightGrew, atBottom, distBefore, eps = BOTTOM_EPS }) {
  return heightGrew && atBottom && distBefore < eps
}

// 「跳到最新消息」按钮要不要显示：不在底部，且内容确实溢出（能滚）。
export function shouldShowJump({ atBottom, scrollHeight, clientHeight }) {
  return !atBottom && scrollHeight > clientHeight
}

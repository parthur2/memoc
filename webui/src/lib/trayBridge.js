// trayBridge.js —— 托盘右键菜单 ⇒ 前端动作的接缝（C++ 直接调 window.__memocTrayAction(action)）。
// 与 webBrowserBridge.js 同款：window 上挂一个全局派发器 + 订阅集合（页面活着时随时能收）。

const handlers = new Set()

// 订阅托盘动作（'newTask' = 开一条新任务）。返回退订函数。
export function onTrayAction(fn) {
  handlers.add(fn)
  return () => handlers.delete(fn)
}

// 在 window 上装一次派发器（C++ 调 window.__memocTrayAction('newTask')）。
// 幂等：React 严格模式会双 mount。
export function installTrayBridge() {
  if (typeof window === 'undefined') return
  if (window.__memocTrayActionInstalled) return
  window.__memocTrayActionInstalled = true
  window.__memocTrayAction = (action) => {
    handlers.forEach((h) => {
      try { h(action) } catch (_) { /* 单个订阅者异常不影响其它 */ }
    })
  }
}

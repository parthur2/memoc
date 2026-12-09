// toast.js —— 提示的**唯一**发布点（界面不再弹；全部落 registry.db.toast_log 供查看）。
// 取消 toast 显示 ⇒ 每条提示文案都入库，查看入口 = agent_cli --toast-log。
// 🔴 保留订阅机制：e2e（memguard.test.mjs）靠它断言「提示发过」；生产侧已不再订阅 ⇒ 界面不显示。
import { callGlobalBridge } from './bridge_core'

const listeners = new Set()

// 落库：bridge 未就绪 / 超时都只丢这一条（提示写不进去不该影响主流程）。
function persist(msg, source, category) {
  try {
    const p = callGlobalBridge('log_toast', { message: msg, source, category, level: 'info' }, 3000)
    if (p && typeof p.catch === 'function') p.catch(() => {})
  } catch (_) { /* 桥不可用（vite 预览 / e2e 环境） */ }
}

// 发布一条提示：落库 + 通知订阅者。
// 参数：msg = 提示正文；source = 来源（ui / cli）；category = 分类（默认 toast）。
export function showToast(msg, source = 'ui', category = 'toast') {
  if (!msg) return
  const text = String(msg)
  persist(text, source, category)
  for (const fn of listeners) {
    try { fn(text) } catch (_) { /* 单个订阅者出错不影响其他 */ }
  }
}

// 订阅提示（当前只有 e2e 在用）；返回退订函数。
export function subscribeToast(fn) {
  listeners.add(fn)
  return () => listeners.delete(fn)
}

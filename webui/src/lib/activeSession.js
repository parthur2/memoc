// activeSession.js —— 「刷新前停在哪个会话」的持久化（sessionStorage）。
//      （用户 2026-10-25 报障：刷新后对话接不上，还多出一条空会话）。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
const KEY = 'memoc.activeSessionId'

// 记下当前停在哪个会话（sid 为空 = 没有选中会话 ⇒ 清掉记录）。
export function saveActiveSessionId(sid) {
  try {
    if (!sid) {
      if (typeof sessionStorage !== 'undefined') sessionStorage.removeItem(KEY)
      return
    }
    if (typeof sessionStorage !== 'undefined') sessionStorage.setItem(KEY, String(sid))
  } catch (_) {
    // 隐私模式 / 存储被禁：记不住就算了（冷启动退回「新建默认会话」），不影响主流程。
  }
}

// 读回刷新前停在哪个会话；没有 / 读不到 ⇒ 空串。
export function loadActiveSessionId() {
  try {
    if (typeof sessionStorage === 'undefined') return ''
    return String(sessionStorage.getItem(KEY) || '')
  } catch (_) {
    return ''
  }
}

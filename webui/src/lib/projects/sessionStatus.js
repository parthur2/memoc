// projects/sessionStatus.js —— 会话对话状态的进程级同步（后端每 30 秒一次性推一次）
// 真源 = 后端进程内运行态；库里 conversationlist.status 只是快照 ⇒ 前端按推送自愈。
import { onSessionStatus } from '../wsTransport'

// 把后端推来的「正在对话」清单写进 store（不在清单里 = 不在对话中 ⇒ 全部置 idle）。
export function applySessionStatus(dispatch, runningIds) {
  dispatch({ type: 'session/runtimeAll', runningIds: runningIds || [] })
}

// 订阅后端状态推送（返回 off 函数）。
export function subscribeSessionStatus(dispatch) {
  return onSessionStatus((ids) => applySessionStatus(dispatch, ids))
}

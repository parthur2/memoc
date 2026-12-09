// store.js — per-session 运行时状态集中（把 App.jsx 里散落的 5 个 useRef Map 收成一个结构）
// ⚠ 契约：本 store 里的 status 对应后端**运行态 runtime_state**
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export function createRuntimeStore() {
  const maps = {
    // sid -> { messageId, buf, rafId, acc }
    stream: new Map(),
    // sid -> { idleCount }
    pollState: new Map(),
    // sid -> intervalId
    pollTimer: new Map(),
    // sid -> { requested }
    stopRequests: new Map(),
    // sid -> 'running'|'queued'|'idle'（= 后端运行态 runtime_state，不落库）  ← Z0/Z1 读这个
    status: new Map(),
  }

  // 清单个 sid 的 F2 兜底 timer（幂等；StrictMode 双 mount 必需，见 App.jsx:49-52）
  function clearPollTimer(sid) {
    const t = maps.pollTimer.get(sid)
    if (t !== undefined) { clearInterval(t); maps.pollTimer.delete(sid) }
  }

  // destroy / 卸载时把一个 sid 的所有运行时引用一次清干净（App.jsx:362-379 的收口动作）
  function clearSessionRuntime(sid) {
    clearPollTimer(sid)
    maps.pollState.delete(sid)
    maps.stopRequests.delete(sid)
    maps.stream.delete(sid)
    maps.status.delete(sid)
  }

  function clearAll() {
    for (const [, t] of maps.pollTimer) clearInterval(t)
    for (const m of Object.values(maps)) m.clear()
  }

  function setStatus(sid, status) { maps.status.set(sid, status) }
  function getStatus(sid) { return maps.status.get(sid) || 'idle' }

  // 运行中/排队计数（Z1 StatusBar「运行 4 / 排队 2」用）
  function counts() {
    let running = 0, queued = 0
    for (const s of maps.status.values()) {
      if (s === 'running') running++
      else if (s === 'queued') queued++
    }
    return { running, queued }
  }

  return { maps, clearPollTimer, clearSessionRuntime, clearAll, setStatus, getStatus, counts }
}

// —— reducer 切片（可进 React 的部分）——
//
// shape: { statusBySid: { [sid]: 'running'|'queued'|'idle' } }  （= 运行态 runtime_state，不落库）
//   ⚠ key 是 uipc 事件的 ev.sid（词表唯一来源 ui_event.h；不是 RPC 信封的 sessionId）。
// 与上面 maps.status 同源语义；主控接线时二选一（命令式容器给热路径，reducer 给渲染）。
export const initialRuntimeState = { statusBySid: {} }

export function runtimeReducer(state, action) {
  switch (action.type) {
    case 'status': {
      const { sid, status } = action
      if (state.statusBySid[sid] === status) return state
      return { ...state, statusBySid: { ...state.statusBySid, [sid]: status } }
    }
    case 'drop': {
      const { sid } = action
      if (!(sid in state.statusBySid)) return state
      const next = { ...state.statusBySid }
      delete next[sid]
      return { ...state, statusBySid: next }
    }
    case 'clear':
      return initialRuntimeState
    default:
      return state
  }
}

// —— actions ——
export function statusAction(sid, status) { return { type: 'status', sid, status } }
export function dropAction(sid) { return { type: 'drop', sid } }
export function clearAction() { return { type: 'clear' } }

// projects/selectors.js — 组件只读这些，不直接摸 state 结构
// state 形状见 ./state.js 的 initialProjectState。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export function projectsOfWorkspace(state, workspaceId) {
  const ws = workspaceId ?? state.activeWorkspaceId
  return state.projectOrder
    .map((id) => state.projects[id])
    .filter((p) => p && p.workspace_id === ws)
}

// 某工作区下的项目数（工作区选择器副标题用）
export function projectCountOfWorkspace(state, workspaceId) {
  return state.projectOrder
    .map((id) => state.projects[id])
    .filter((p) => p && p.workspace_id === workspaceId).length
}

export function sessionsOfProject(state, projectId) {
  return state.sessionsByProject[projectId] || []
}

// 某项目下「运行中」会话数（契约 ②：M = runtime_state==='running' 的会话数，派生非落库）
export function runningCountOfProject(state, projectId) {
  return (state.sessionsByProject[projectId] || []).filter((s) => s.runtime_state === 'running').length
}

export function findSession(state, conversationId) {
  for (const list of Object.values(state.sessionsByProject)) {
    const hit = list.find((s) => s.conversation_id === conversationId)
    if (hit) return hit
  }
  return null
}

// projects/state.js — 项目/工作区 store 的初始状态与 reducer
// 与 sessions.js 的 reducer 同构：只有 reducer 能改 state，组件一律经 ../projects.js
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import { runtimeStateOfConvStatus } from './tables'

export const initialProjectState = {
  loading: false,
  error: '',
  workspaces: [],
  activeWorkspaceId: null,
  projects: {},
  projectOrder: [],
  sessionsByProject: {},
  openSessionIds: [],
}

// ============ reducer ============

export function projectReducer(state, action) {
  switch (action.type) {
    case 'load/start':
      return applyLoadStart(state, action)
    case 'load/error':
      return applyLoadError(state, action)
    case 'load':
      return applyLoad(state, action)
    case 'workspaces/load':
      return applyWorkspacesLoad(state, action)
    case 'workspace/select':
      return applyWorkspaceSelect(state, action)
    case 'workspace/add':
      return applyWorkspaceAdd(state, action)
    case 'workspace/rename':
      return applyWorkspaceRename(state, action)
    case 'workspace/remove':
      return applyWorkspaceRemove(state, action)
    case 'project/add':
      return applyProjectAdd(state, action)
    case 'project/update':
      return applyProjectUpdate(state, action)
    case 'project/move':
      return applyProjectMove(state, action)
    case 'project/remove':
      return applyProjectRemove(state, action)
    case 'session/list':
      return applySessionList(state, action)
    case 'session/add':
      return applySessionAdd(state, action)
    case 'session/rename':
      return applySessionRename(state, action)
    case 'session/autoTitle':
      return applySessionAutoTitle(state, action)
    case 'session/delete':
      return applySessionDelete(state, action)
    case 'session/runtime':
      return applySessionRuntime(state, action)
    case 'session/runtimeAll':
      return applySessionRuntimeAll(state, action)
    case 'open/add':
      return applyOpenAdd(state, action)
    case 'open/remove':
      return applyOpenRemove(state, action)
    default:
      return state
  }
}

// —— Reducer 各 case 的处理体（一个 case 一个函数；reducer 只做分派）——

// 开始拉取：置 loading、清错误。
function applyLoadStart(state, action) {
    return { ...state, loading: true, error: '' }
}

// 拉取失败：保住已有的列表，只标错误。
function applyLoadError(state, action) {
    // 首屏拉取失败（桥不可用 / 后端报错）：保住已有的 state，只标错误 —— 不要清空列表，
    // 否则一次瞬时失败会让整个项目树消失。
    return { ...state, loading: false, error: action.error || '加载失败' }
}

// 整批落库：项目列表 / 工作区 / 会话分组 / 打开的页签。
function applyLoad(state, action) {
    const projects = {}
    const order = []
    for (const p of action.projects || []) {
      projects[p.project_id] = p
      order.push(p.project_id)
    }
    const workspaces = action.workspaces || []
    return {
      ...state,
      loading: false,
      error: '',
      workspaces,
      activeWorkspaceId: action.activeWorkspaceId ?? (workspaces[0]?.workspace_id ?? null),
      projects,
      projectOrder: order,
      sessionsByProject: mapSessions(action.sessionsByProject),
      openSessionIds: action.openSessionIds || [],
    }
}

// 会话分组 → 逐行补运行态（落库快照 conversationlist.status=1 ⇒ 对话中）。
function mapSessions(byProject) {
    const out = {}
    for (const [pid, list] of Object.entries(byProject || {})) {
      out[pid] = (list || []).map(withRuntimeState)
    }
    return out
}

// 单行会话：按落库快照补运行态（已有运行态优先 —— 进程级推送比落库快照新）。
function withRuntimeState(session) {
    if (!session || session.runtime_state) return session
    const st = runtimeStateOfConvStatus(session.conv_status)
    return st ? { ...session, runtime_state: st } : session
}

// 只更新工作区列表（不动项目）。
function applyWorkspacesLoad(state, action) {
    const workspaces = action.workspaces || []
    return {
      ...state,
      workspaces,
      activeWorkspaceId: state.activeWorkspaceId ?? (workspaces[0]?.workspace_id ?? null),
    }
}

// 切当前工作区。
function applyWorkspaceSelect(state, action) {
    return { ...state, activeWorkspaceId: action.workspaceId }
}

// 加一个工作区（同 id 幂等不动）。
function applyWorkspaceAdd(state, action) {
    const w = action.workspace
    if (state.workspaces.some((x) => x.workspace_id === w.workspace_id)) return state
    return { ...state, workspaces: [...state.workspaces, w] }
}

// 改工作区名字。
function applyWorkspaceRename(state, action) {
    return {
      ...state,
      workspaces: state.workspaces.map((w) =>
        w.workspace_id === action.workspaceId ? { ...w, name: action.name } : w),
    }
}

// 删工作区：不级联删项目，只从列表移除。
function applyWorkspaceRemove(state, action) {
    // 删工作区不级联删项目：只从列表移除（后端保证删空，前端若被误调也只移除工作区行）
    return {
      ...state,
      workspaces: state.workspaces.filter((w) => w.workspace_id !== action.workspaceId),
      activeWorkspaceId: state.activeWorkspaceId === action.workspaceId
        ? (state.workspaces.find((w) => w.workspace_id !== action.workspaceId)?.workspace_id ?? null)
        : state.activeWorkspaceId,
    }
}

// 加一个项目（同 id 幂等不动）。
function applyProjectAdd(state, action) {
    const p = action.project
    if (state.projects[p.project_id]) return state
    return {
      ...state,
      projects: { ...state.projects, [p.project_id]: p },
      projectOrder: [...state.projectOrder, p.project_id],
      sessionsByProject: { ...state.sessionsByProject, [p.project_id]: [] },
    }
}

// 改项目字段（项目不存在则不动）。
function applyProjectUpdate(state, action) {
    const p = action.project
    if (!state.projects[p.project_id]) return state
    return { ...state, projects: { ...state.projects, [p.project_id]: { ...state.projects[p.project_id], ...p } } }
}

// 换归属：只改 workspace_id（不搬目录、不动 path）。
function applyProjectMove(state, action) {
    // 换归属：只改 workspace_id（不搬目录、不动 path/path_key）
    const { projectId, workspaceId } = action
    if (!state.projects[projectId]) return state
    return {
      ...state,
      projects: { ...state.projects, [projectId]: { ...state.projects[projectId], workspace_id: workspaceId } },
    }
}

// 删项目：连带清掉它的会话分组与打开的页签。
function applyProjectRemove(state, action) {
    const { projectId } = action
    if (!state.projects[projectId]) return state
    const projects = { ...state.projects }
    delete projects[projectId]
    const sessionsByProject = { ...state.sessionsByProject }
    const doomed = new Set((sessionsByProject[projectId] || []).map((s) => s.conversation_id))
    delete sessionsByProject[projectId]
    return {
      ...state,
      projects,
      projectOrder: state.projectOrder.filter((id) => id !== projectId),
      sessionsByProject,
      openSessionIds: state.openSessionIds.filter((cid) => !doomed.has(cid)),
    }
}

// 整批替换某项目的会话列表（按更新时间倒序）。
function applySessionList(state, action) {
    const list = (action.sessions || []).slice().sort((a, b) => b.updated_at - a.updated_at)
    const next = { ...state.sessionsByProject, [action.projectId]: list.map(withRuntimeState) }
    const projects = { ...state.projects }
    if (projects[action.projectId]) {
      projects[action.projectId] = { ...projects[action.projectId], session_count: list.length }
    }
    return { ...state, sessionsByProject: next, projects }
}

// 新建一行会话（同 conversation_id 幂等不动）。
function applySessionAdd(state, action) {
    // 新建一行会话（create_session_in_project 的回包整行）。已存在同 conversation_id → 幂等不动。
    const s = action.session
    const list = state.sessionsByProject[action.projectId] || []
    if (list.some((x) => x.conversation_id === s.conversation_id)) return state
    const next = [s, ...list]
    const projects = { ...state.projects }
    if (projects[action.projectId]) {
      projects[action.projectId] = { ...projects[action.projectId], session_count: next.length }
    }
    return { ...state, sessionsByProject: { ...state.sessionsByProject, [action.projectId]: next }, projects }
}

// 改会话标题并锁定标题。
function applySessionRename(state, action) {
    const list = (state.sessionsByProject[action.projectId] || []).map((s) =>
      s.conversation_id === action.conversationId ? { ...s, title: action.title, title_locked: 1 } : s)
    return { ...state, sessionsByProject: { ...state.sessionsByProject, [action.projectId]: list } }
}

// LLM 自动标题：只填空标题，不锁定、不覆盖用户改过的。
function applySessionAutoTitle(state, action) {
    // LLM 自动标题（session_meta 广播）→ Rail 侧栏即时换标题。
    // 与 session/rename 的区别：不置 title_locked（自动标题不锁，用户之后仍可手改）；
    // 事件不带 project_id → 按 conversation_id 全列表匹配；且只填空标题（用户手改/已有标题不覆盖）。
    let changed = false
    const sessionsByProject = { ...state.sessionsByProject }
    for (const [pid, list] of Object.entries(state.sessionsByProject)) {
      if (!(list || []).some((s) => s.conversation_id === action.conversationId)) continue
      sessionsByProject[pid] = list.map((s) => {
        if (s.conversation_id !== action.conversationId || (s.title && s.title.trim()) || !action.title) return s
        changed = true
        return { ...s, title: action.title }
      })
      if (changed) break
    }
    return changed ? { ...state, sessionsByProject } : state
}

// 删一行会话，并把它移出打开的页签。
function applySessionDelete(state, action) {
    const list = (state.sessionsByProject[action.projectId] || []).filter(
      (s) => s.conversation_id !== action.conversationId)
    const projects = { ...state.projects }
    if (projects[action.projectId]) {
      projects[action.projectId] = { ...projects[action.projectId], session_count: list.length }
    }
    return {
      ...state,
      sessionsByProject: { ...state.sessionsByProject, [action.projectId]: list },
      projects,
      openSessionIds: state.openSessionIds.filter((cid) => cid !== action.conversationId),
    }
}

// 运行态变更（running / queued / idle，不落库）。
function applySessionRuntime(state, action) {
    // 运行态变更（不落库）：running / queued / idle
    const { projectId, conversationId, runtimeState } = action
    const list = (state.sessionsByProject[projectId] || []).map((s) =>
      s.conversation_id === conversationId ? { ...s, runtime_state: runtimeState } : s)
    return { ...state, sessionsByProject: { ...state.sessionsByProject, [projectId]: list } }
}

// 批量运行态（进程级快照）：清单里的会话标 running，其余标 idle（自愈陈旧值）。
function applySessionRuntimeAll(state, action) {
    const running = new Set(action.runningIds || [])
    let changed = false
    const sessionsByProject = {}
    for (const [pid, list] of Object.entries(state.sessionsByProject)) {
      sessionsByProject[pid] = (list || []).map((s) => {
        const want = running.has(s.conversation_id) ? 'running' : 'idle'
        if (s.runtime_state === want) return s
        changed = true
        return { ...s, runtime_state: want }
      })
    }
    return changed ? { ...state, sessionsByProject } : state
}

// 加一个打开的页签。
function applyOpenAdd(state, action) {
    if (state.openSessionIds.includes(action.conversationId)) return state
    return { ...state, openSessionIds: [...state.openSessionIds, action.conversationId] }
}

// 关页签 ≠ 删会话：只从工作集移出。
function applyOpenRemove(state, action) {
    // 关页签 ≠ 删会话（§3.1）：只从工作集移出
    return { ...state, openSessionIds: state.openSessionIds.filter((cid) => cid !== action.conversationId) }
}


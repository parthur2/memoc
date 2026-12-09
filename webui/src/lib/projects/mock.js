// projects/mock.js — 浏览器 dev 预览用的假数据与假 bridge
// 🔴 仅当 bridgeAvailable() 为假（vite dev / 无 CEF 壳）时被 commands.js 选中。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md

const MIN = 60 * 1000
const DAY = 24 * 60 * MIN
const now = () => Date.now()
const pathKeyOf = (p) => (p || '').replace(/\\/g, '/').toLowerCase().replace(/\/+$/, '')

const MOCK_WORKSPACES = [
  { workspace_id: 1, name: '默认', sort_order: 0, created_at: now() - 400 * DAY, last_open_at: now() - 1 * MIN },
  { workspace_id: 2, name: '团队', sort_order: 1, created_at: now() - 120 * DAY, last_open_at: now() - 3 * DAY },
]

function mockProject(project_id, workspace_id, display_name, path, missing = false) {
  return {
    project_id, workspace_id, display_name, path, path_key: pathKeyOf(path),
    root_dir: String(project_id), session_count: 0,
    created_at: now() - 200 * DAY, last_open_at: now() - 2 * DAY,
    last_session_at: now() - 1 * DAY, missing: missing ? 1 : 0,
  }
}

const MOCK_PROJECTS = [
  mockProject(1, 1, 'memoc', 'D:\\ai\\ai\\memoc'),
  mockProject(2, 1, 'memochat', 'D:\\ai\\ai\\memochat'),
  mockProject(3, 1, 'memowgpu', 'D:\\ai\\ai\\memowgpu'),
  mockProject(4, 2, 'memoweb', 'D:\\work\\team\\memoweb'),
  mockProject(5, 2, 'memoserver', 'D:\\work\\team\\memoserver', true),
]

// conversation_id 用 'c-<n>' 占位；后端是 agent_cli --uuid 的同值（storage §4.4）
// runtime_state 不落库（契约 ②）；state 是落库的生命周期态
function mockSession(id, projectId, title, runtimeState, ageMs, roundCount = 1, state = 'active') {
  const t = now() - ageMs
  const project = MOCK_PROJECTS.find((p) => p.project_id === projectId)
  return {
    session_id: id,
    conversation_id: `c-${id}`,
    project_id: projectId,
    title,
    title_locked: 0,
    agent_name: 'memoc-agent',
    cwd: project ? project.path : '',
    state,
    exit_code: state === 'error' ? 1 : null,
    round_count: roundCount,
    created_at: t,
    updated_at: t,
    closed_at: state === 'closed' ? t : null,
    // running | queued | idle（不落库）
    runtime_state: runtimeState,
  }
}

const MOCK_SESSIONS = {
  1: [
    mockSession(1004, 1, 'TUI 多会话改造', 'running', 2 * MIN, 2),
    mockSession(1003, 1, 'SSE 空日志定位', 'idle', 2 * DAY, 3),
    mockSession(1002, 1, 'XML 工具调用具名参数', 'idle', 3 * DAY, 4),
    mockSession(1001, 1, '构建链收口', 'idle', 5 * DAY, 1, 'error'),
  ],
  2: [
    mockSession(2003, 2, '会话分页', 'queued', 1 * DAY, 1),
    mockSession(2002, 2, '工具卡分类与展示档', 'idle', 9 * DAY, 6),
    mockSession(2001, 2, '记录面板分页', 'idle', 12 * DAY, 2, 'closed'),
  ],
  3: [
    mockSession(3002, 3, 'UI 移植缺口审计', 'idle', 4 * DAY, 3),
    mockSession(3001, 3, 'egui 布局几何', 'idle', 6 * DAY, 1),
  ],
  4: [
    mockSession(4001, 4, '官网改版', 'idle', 8 * DAY, 1),
  ],
  5: [],
}

function withCounts(projects, sessions) {
  return projects.map((p) => ({ ...p, session_count: (sessions[p.project_id] || []).length }))
}

export const mockBridge = {
  // 后端命令名: list_projects（第 5 参传 '__global__' 哨兵）
  async list_projects() {
    return {
      workspaces: MOCK_WORKSPACES,
      activeWorkspaceId: MOCK_WORKSPACES[0].workspace_id,
      projects: withCounts(MOCK_PROJECTS, MOCK_SESSIONS),
      sessionsByProject: MOCK_SESSIONS,
      openSessionIds: ['c-1004', 'c-1002', 'c-2003'],
    }
  },
  // 后端命令名: list_workspaces（第 5 参传 '__global__' 哨兵）
  async list_workspaces() {
    return MOCK_WORKSPACES.map((w) => ({ ...w }))
  },
  // 后端命令名: add_workspace（第 5 参传 '__global__' 哨兵）
  async add_workspace({ name }) {
    const workspace_id = Math.max(...MOCK_WORKSPACES.map((w) => w.workspace_id)) + 1
    return { workspace_id, name: name || '新工作区', sort_order: workspace_id, created_at: now(), last_open_at: now() }
  },
  // 后端命令名: rename_workspace（第 5 参传 '__global__' 哨兵）
  async rename_workspace({ workspaceId, name }) {
    return { ok: true, workspace_id: workspaceId, name }
  },
  // 后端命令名: delete_workspace（第 5 参传 '__global__' 哨兵）
  // 返回：{ ok:true } | { ok:false, reason:'default_workspace'|'not_empty'|'not_found', project_count? }
  async delete_workspace({ workspaceId }) {
    if (workspaceId === 1) return { ok: false, reason: 'default_workspace' }
    const w = MOCK_WORKSPACES.find((x) => x.workspace_id === workspaceId)
    if (!w) return { ok: false, reason: 'not_found' }
    const project_count = MOCK_PROJECTS.filter((p) => p.workspace_id === workspaceId).length
    if (project_count > 0) return { ok: false, reason: 'not_empty', project_count }
    return { ok: true }
  },
  // 后端命令名: add_project（第 5 参传 '__global__' 哨兵）
  async add_project({ path, displayName, workspaceId }) {
    const project_id = Math.max(...MOCK_PROJECTS.map((p) => p.project_id)) + 1
    const name = displayName || (path || '').split(/[\\/]/).filter(Boolean).pop() || '新项目'
    return {
      project_id, workspace_id: workspaceId ?? 1, display_name: name, path, path_key: pathKeyOf(path),
      root_dir: String(project_id), session_count: 0,
      created_at: now(), last_open_at: now(), last_session_at: null, missing: 0,
    }
  },
  // 后端命令名: rename_project { project_id, name }（第 5 参传 '__global__' 哨兵）
  // ★ 只改 display_name（registry 独立列），**不动 path/path_key** —— 否则破坏全局 UNIQUE
  async rename_project({ projectId, name }) {
    return { ok: true, project_id: projectId, display_name: name }
  },
  // 后端命令名: move_project { project_id, workspace_id }（第 5 参传 '__global__' 哨兵）
  // ★ 只 UPDATE registry.workspace_id；不搬目录、不动 path；**不自动切工作区**
  //   前端移动成功后需 Toast「已移动到「<目标工作区名>」」（+ 可选「切换过去」链接）——见 Rail TODO
  async move_project({ projectId, workspaceId }) {
    return { ok: true, project_id: projectId, workspace_id: workspaceId }
  },
  // 后端命令名: delete_project { project_id }（第 5 参传 '__global__' 哨兵）
  async delete_project({ projectId }) {
    return { ok: true, project_id: projectId }
  },
  // 后端命令名: reveal_project { project_id }（第 5 参传 '__global__' 哨兵）—— 在资源管理器中打开（双击项目名触发）
  // C++: ShellExecuteW(nullptr, L"open", <registry.path>, ...)；missing=1 → 不调、直接 ok:false
  async reveal_project({ projectId }) {
    const p = MOCK_PROJECTS.find((x) => x.project_id === projectId)
    // skeleton：不真接；Q1 后改 callBridge('reveal_project', ...)
    if (p && p.missing) return { ok: false, reason: 'missing' }
    return { ok: true, project_id: projectId, path: p ? p.path : '' }
  },
  // 后端命令名: project_stats（第 5 参传 '__global__' 哨兵）—— 删项目确认框用（§3.3）
  async project_stats({ projectId }) {
    const list = MOCK_SESSIONS[projectId] || []
    return {
      project_id: projectId,
      sessions: list.length,
      messages: list.reduce((n, s) => n + s.round_count * 2, 0),
      sizeMb: Number((list.length * 1.6 + 0.4).toFixed(1)),
      dbPath: `<storage.root>\\workspace\\${projectId}\\project.db`,
    }
  },
  // 后端命令名: list_sessions_db（第 5 参传 '__global__' 哨兵）
  async list_sessions_db({ projectId }) {
    return (MOCK_SESSIONS[projectId] || []).map((s) => ({ ...s }))
  },
  // 后端命令名: delete_session（第 5 参传 '__global__' 哨兵）—— 硬删，连库记录一起删（storage §4.4 trigger）
  async delete_session({ conversationId }) {
    return { ok: true, conversation_id: conversationId }
  },
  // 后端命令名: rename_session（第 5 参传 '__global__' 哨兵）
  async rename_session({ conversationId, title }) {
    return { ok: true, conversation_id: conversationId, title }
  },
  // 后端命令名: create_session_in_project（第 5 参传 '__global__' 哨兵）—— dev 预览用假行
  async create_session_in_project({ projectId, conversationId, title }) {
    const t = now()
    const project = MOCK_PROJECTS.find((p) => p.project_id === projectId)
    return {
      session_id: t, conversation_id: conversationId, project_id: projectId,
      title: title || '', title_locked: 0, agent_name: 'memoc-agent',
      cwd: project ? project.path : '', state: 'active', exit_code: null,
      round_count: 0, created_at: t, updated_at: t, runtime_state: 'idle',
    }
  },
  // 后端命令名: load_session_history（第 5 参传 '__global__' 哨兵）—— dev 预览无真历史，回空
  async load_session_history() {
    return []
  },
  // 后端命令名: load_session_logs —— dev 预览无真日志行，回空（与 load_session_history 同口径；
  // **不编假工具行**：假行会被当成真执行结果渲染在对话流里）
  async load_session_logs({ projectId, conversationId }) {
    return { ok: true, project_id: projectId || 0, conversation_id: conversationId || '', logs: [] }
  },
  // 后端命令名: load_session_tasksteps —— dev 预览无真步骤清单，回空（**不编假步骤**：
  // 假步骤会被当成 LLM 自报的真实清单显示在「任务步骤」面板里）
  async load_session_tasksteps({ projectId, conversationId }) {
    return { ok: true, project_id: projectId || 0, conversation_id: conversationId || '', tasksteps: '' }
  },
  // 后端命令名: load_session_tree —— dev 预览无真会话树，回空（**不编假轮次/假工具**：
  // 假数据会被当成真实执行历史显示在「日志」页的层级树里）
  async load_session_tree({ projectId, conversationId }) {
    return { ok: true, project_id: projectId || 0, conversation_id: conversationId || '',
             messages: [], rounds: [], tools: [], events: [] }
  },
  // 后端命令名: load_session_subagents —— dev 预览无真子 Agent 对话，回空（**不编假子 Agent**：
  // 假记录会被当成真实执行历史显示在调度工具卡里）
  async load_session_subagents({ projectId, conversationId }) {
    return { ok: true, project_id: projectId || 0, conversation_id: conversationId || '', agents: [] }
  },
  // 后端命令名: load_session_msgdetail —— dev 预览无真消息详情，回空（**不编假方框**：
  // 假数据会被当成真实执行历史显示在日志页的方框区里）
  async load_session_msgdetail({ projectId, conversationId, messageId }) {
    return { ok: true, project_id: projectId || 0, conversation_id: conversationId || '',
      message_id: messageId || 0, message: null, rounds: [], agents: [] }
  },
}

// ============ 命令封装（对齐 sessions.js 的 createSession / destroySession 风格）============

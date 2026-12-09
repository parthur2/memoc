// projects/tables.js — 命令名表 + 状态点映射（Z0 段A/B/C 共用）
// ⚠ 下列命令都**不属于任何会话**：bridge.js 的 callBridge 第 5 参（sessionId）**不能传空串**
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export const PROJECT_COMMANDS = {
  listProjects: 'list_projects',
  addProject: 'add_project',
  renameProject: 'rename_project',
  moveProject: 'move_project',
  deleteProject: 'delete_project',
  revealProject: 'reveal_project',
  projectStats: 'project_stats',
  listSessionsDb: 'list_sessions_db',
  deleteSession: 'delete_session',
  renameSession: 'rename_session',
  createSessionInProject: 'create_session_in_project',
  loadSessionHistory: 'load_session_history',
  loadSessionLogs: 'load_session_logs',
  // 会话编辑态（conversationlist.config 的 $.composer / $.model_id；不新增列、不刷 lastupdate）
  saveSessionDraft: 'save_session_draft',
  loadSessionDraft: 'load_session_draft',
  setSessionModel: 'set_session_model',
  // 原生文件多选对话框（Composer 附件入口；有真路径才能持久化草稿）
  pickFiles: 'pick_files',
  // 清空「未指定项目」（inbox，pid=0）的会话组 —— Rail inbox 组的「清空」入口
  clearInbox: 'clear_inbox',
  // 原生目录选择对话框（项目选择器「新增项目」）；C++ cmdPickFolder，用户取消回 path:""
  pickFolder: 'pick_folder',
}
export const WORKSPACE_COMMANDS = {
  listWorkspaces: 'list_workspaces',
  addWorkspace: 'add_workspace',
  renameWorkspace: 'rename_workspace',
  // delete_workspace：只删空工作区；workspace_id=1 不可删；不级联删项目
  deleteWorkspace: 'delete_workspace',
}

// ============ 状态点（Z0 段B/段C 共用）============
//
// 见契约 ②：生命周期态（落库）与运行态（事件）是两个来源。
export const STATUS_META = {
  error: { key: 'error', glyph: '⚠', label: '错误', cls: 'err' },
  running: { key: 'running', glyph: '●', label: '运行中', cls: 'run' },
  queued: { key: 'queued', glyph: '⏳', label: '排队', cls: 'queue' },
  idle: { key: 'idle', glyph: '✓', label: '空闲', cls: 'idle' },
  closed: { key: 'closed', glyph: '✓', label: '已关闭', cls: 'closed' },
}

// 会话 → 状态元信息。优先级：error > running > queued > idle（closed 归入 idle 之后的灰色态）
export function sessionStatusMeta(session) {
  if (!session) return STATUS_META.idle
  if (session.state === 'error') return STATUS_META.error
  if (session.runtime_state === 'running') return STATUS_META.running
  if (session.runtime_state === 'queued') return STATUS_META.queued
  if (session.state === 'closed') return STATUS_META.closed
  return STATUS_META.idle
}

// 落库快照 conversationlist.status → 运行态：只有 1（对话中）算「在对话」。
// 原始定义见 src/storage/product/bridge/agent_api/session_lifecycle.h:22
//   （status=2 closed;1 active;0 suspended）—— 0 与 2 都不是「对话中」⇒ 不画动态图标。
export function runtimeStateOfConvStatus(convStatus) {
  return Number(convStatus) === 1 ? 'running' : ''
}

// ============ state shape ============
//
//   {
//     loading: bool,
//     error: string,
//     workspaces: [{ workspace_id, name, sort_order, created_at, last_open_at }],
//     activeWorkspaceId: number|null,
//     projects: { [project_id]: ProjectRow },
//     projectOrder: [project_id, ...],
//     sessionsByProject: { [project_id]: [SessionRow, ...] },
//     openSessionIds: [conversation_id, ...],   // 「已打开」工作集（不持久化，见契约 ③）
//   }
//
// ProjectRow（= registry 行 + 前端派生）：
//   { project_id, workspace_id, path, path_key, display_name, root_dir,
//     session_count, created_at, last_open_at, last_session_at, missing }
// SessionRow（= project.db 的 conversationlist 行 + 运行态）：
//   { session_id, conversation_id, project_id, title, title_locked, agent_name, cwd,
//     state(active|closed|error), exit_code, round_count, created_at, updated_at, closed_at,
//     runtime_state?(running|queued|idle) }   // runtime_state 不落库

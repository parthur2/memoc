// projects/commandsWorkspace.js —— 工作区 / 项目命令（list_projects / add_project / …）。
// 真源在后端：project_bridge 的命令表；前端只做参数搬运 + dispatch 状态。
// 失败一律 throwIfFailed 抛出（带 C++ 回的 msg），由调用方弹 toast。

import { mockBridge } from './mock'
import { callOrMock, throwIfFailed, HEAVY_LOAD_TIMEOUT_MS } from './commandsBase'

// 后端命令名: list_projects（第 5 参传 '__global__' 哨兵）
// → { ok, workspaces[], activeWorkspaceId, projects[], sessionsByProject{}, openSessionIds[] }
// openSessionIds 后端恒回 []（契约③：已打开工作集不持久化，窗口存活期内前端自己维护）。
export async function listProjects({ dispatch }) {
  dispatch({ type: 'load/start' })
  try {
    const res = await callOrMock('list_projects', {}, () => mockBridge.list_projects(), HEAVY_LOAD_TIMEOUT_MS)
    throwIfFailed(res, 'list_projects')
    dispatch({ type: 'load', ...res })
    return res
  } catch (e) {
    dispatch({ type: 'load/error', error: String((e && e.message) || e) })
    throw e
  }
}

// 后端命令名: list_workspaces（第 5 参传 '__global__' 哨兵）
export async function listWorkspaces({ dispatch }) {
  const res = await callOrMock('list_workspaces', {}, () => mockBridge.list_workspaces())
  const workspaces = Array.isArray(res) ? res : (res && res.workspaces) || []
  dispatch({ type: 'workspaces/load', workspaces })
  return workspaces
}

// 后端命令名: add_workspace { name }（第 5 参传 '__global__' 哨兵）
export async function addWorkspace({ dispatch, name }) {
  const res = await callOrMock('add_workspace', { name }, () => mockBridge.add_workspace({ name }))
  throwIfFailed(res, 'add_workspace')
  const workspace = res.workspace || res
  dispatch({ type: 'workspace/add', workspace })
  return workspace
}

// 后端命令名: rename_workspace { workspace_id, name }（第 5 参传 '__global__' 哨兵）
export async function renameWorkspace({ dispatch, workspaceId, name }) {
  const res = await callOrMock('rename_workspace', { workspace_id: workspaceId, name },
    () => mockBridge.rename_workspace({ workspaceId, name }))
  throwIfFailed(res, 'rename_workspace')
  dispatch({ type: 'workspace/rename', workspaceId, name })
}

// 后端命令名: delete_workspace { workspace_id }（第 5 参传 '__global__' 哨兵）
// 返回**原样结果**，不吞错误（也不 throw —— ok:false 是业务态）：调用方据 reason 弹不同提示：
//   'default_workspace' → 「默认工作区不可删除」
export async function deleteWorkspace({ dispatch, workspaceId }) {
  //   'not_empty'         → 「该工作区还有 N 个项目，请先移出或删除」
  //   'not_found'         → 「工作区不存在」
  const res = await callOrMock('delete_workspace', { workspace_id: workspaceId },
    () => mockBridge.delete_workspace({ workspaceId }))
  if (res && res.ok) dispatch({ type: 'workspace/remove', workspaceId })
  return res
}

// 后端命令名: add_project { path, display_name, workspace_id }（第 5 参传 '__global__' 哨兵）
// 路径已注册（path_key 判重）时后端返回**既有项目行**，不会重复建 —— 前端按新行处理即可。
export async function addProject({ dispatch, path, displayName, workspaceId }) {
  const res = await callOrMock('add_project',
    { path, display_name: displayName, workspace_id: workspaceId },
    () => mockBridge.add_project({ path, displayName, workspaceId }))
  throwIfFailed(res, 'add_project')
  const project = res.project || res
  dispatch({ type: 'project/add', project })
  return project
}

// 后端命令名: rename_project { project_id, name }（第 5 参传 '__global__' 哨兵）
// ★ 只改 display_name；**不要**在改名后同步 path/path_key（会破坏全局 UNIQUE）
export async function renameProject({ dispatch, projectId, name }) {
  const res = await callOrMock('rename_project', { project_id: projectId, name },
    () => mockBridge.rename_project({ projectId, name }))
  throwIfFailed(res, 'rename_project')
  dispatch({ type: 'project/update', project: { project_id: projectId, display_name: name } })
}

// 后端命令名: move_project { project_id, workspace_id }（第 5 参传 '__global__' 哨兵）
// ★ 只更新 registry.workspace_id；不搬目录、不动 path（磁盘布局不变）
export async function moveProject({ dispatch, projectId, workspaceId }) {
  const res = await callOrMock('move_project', { project_id: projectId, workspace_id: workspaceId },
    () => mockBridge.move_project({ projectId, workspaceId }))
  throwIfFailed(res, 'move_project')
  dispatch({ type: 'project/move', projectId, workspaceId })
}

// 后端命令名: delete_project { project_id }（第 5 参传 '__global__' 哨兵）—— 硬删
// 返回原样结果（含 warning 字段）—— 后端目录进回收站被占用时降级为 ok+warning，
//   调用方（Rail.deleteProjectFlow）拿 warning 做 toast 提示，不再把降级当失败。
export async function deleteProject({ dispatch, projectId }) {
  const res = await callOrMock('delete_project', { project_id: projectId },
    () => mockBridge.delete_project({ projectId }))
  throwIfFailed(res, 'delete_project')
  dispatch({ type: 'project/remove', projectId })
  return res
}

// 后端命令名: reveal_project { project_id }（第 5 参传 '__global__' 哨兵）—— 在资源管理器中打开
// 非 Windows 平台后端回 reason:'unsupported'（如实说，不假装成功）。
// 🔴 返回**原样结果**不 throw：reason 是给用户看的提示依据。
export async function revealProject({ projectId }) {
  // C++: ShellExecuteW(open, registry.path)；missing=1 → { ok:false, reason:'missing' }（前端据此 Toast）
  return callOrMock('reveal_project', { project_id: projectId },
    () => mockBridge.reveal_project({ projectId }))
}

// 后端命令名: project_stats { project_id }（第 5 参传 '__global__' 哨兵）
// → { project_id, sessions, messages, bytes, sizeMb, dbPath }
export async function projectStats({ projectId }) {
  return callOrMock('project_stats', { project_id: projectId },
    () => mockBridge.project_stats({ projectId }))
}

// 后端命令名: set_active_workspace { workspace_id }（哨兵同上）
// —— Rail 段A 切工作区时同步后端：pid=0（inbox）的路由要落到**当前选中**工作区的未指定项目库
//    （C++ DbManager::project(0) ⇒ <root>/<ws>/0/project.db）。只发数、不改前端 state（那由 reducer 管）。
export async function setActiveWorkspace({ workspaceId }) {
  const res = await callOrMock('set_active_workspace', { workspace_id: workspaceId },
    () => ({ ok: true, workspace_id: workspaceId }))
  throwIfFailed(res, 'set_active_workspace')
  return res
}

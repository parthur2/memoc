// Rail.jsx — Z0 Rail 容器（三层：工作区 → 项目 → 会话 + 「未指定项目」组）
//
// 带：Z0（宽 var(--side-w) = 220px，背景 var(--panel-alt)，右侧 hairline）。
import { useEffect, useReducer, useRef, useState } from 'react'
import {
  projectReducer,
  initialProjectState,
  listProjects,
  addProject,
  renameProject,
  moveProject,
  deleteProject,
  revealProject,
  deleteSession,
  renameSession,
  createSessionInProject,
  clearInbox,
  setActiveWorkspace,
  deleteWorkspace,
  addWorkspace,
  renameWorkspace,
  projectsOfWorkspace,
  projectCountOfWorkspace,
  subscribeSessionStatus,
} from '../../../lib/projects'
import { makeSessionId } from '../../../lib/sessions'
import { bridgeChatCancel, onAnyChatEvent } from '../../../lib/bridge'   // 删项目前取消打开中会话的聊天
import { showToast } from '../../../lib/toast'
import ProjectTree from './ProjectTree'
import ProjectPickerModal from '../overlays/ProjectPickerModal'
import ProjectView from './ProjectView'
import PromptModal from '../overlays/PromptModal'
import { Icon } from '../shared/icons'
// 样式统一在 src/main.jsx 引入（本文件不 import '../../../styles/zone.scss'）：
// 挂在组件上会让「样式是否进产物」取决于该组件是否被引用。

// Rail 的本地状态（reducer + 弹层开关）与派生值（工作区行 / 项目 / inbox 会话）。
function useRailState(controlledSessionId) {
  const [state, dispatch] = useReducer(projectReducer, initialProjectState)
  const [wsMenuOpen, setWsMenuOpen] = useState(false)
  const [activeProjectId, setActiveProjectId] = useState(null)
  const [localSessionId, setLocalSessionId] = useState(null)
  const [pickerOpen, setPickerOpen] = useState(false)
  // §5.6 项目详情浮层
  const [projectViewId, setProjectViewId] = useState(null)
  // 输入弹层（重命名会话/项目/工作区 + 新建工作区）。
  // shape：{ kind: 'session'|'project'|'workspace-rename'|'workspace-add', session?, projectId?, workspaceId?, value?, title? }
  const [prompt, setPrompt] = useState(null)
  const [busy, setBusy] = useState(false)
  const activeSessionId = controlledSessionId ?? localSessionId
  const activeWorkspace = state.workspaces.find((w) => w.workspace_id === state.activeWorkspaceId) || null
  const projects = projectsOfWorkspace(state)
  // inbox 组（key "0"，C++ list_projects 固定回这个键）—— 置底渲染为「未指定项目」
  const inboxSessions = state.sessionsByProject[0] || []
  return {
    state, dispatch, wsMenuOpen, setWsMenuOpen, activeProjectId, setActiveProjectId,
    localSessionId, setLocalSessionId, pickerOpen, setPickerOpen, projectViewId, setProjectViewId,
    prompt, setPrompt, busy, setBusy,
    activeWorkspace, projects, inboxSessions, activeSessionId,
  }
}

// Rail 的启动副作用（拉列表 / 订阅标题广播 / 草稿后重拉）。
function useRailEffects({ dispatch, refreshTick }) {
  // 启动拉一次项目（真实 IPC；失败时 state.error 有值，见下方错误条）
  useEffect(() => {
    listProjects({ dispatch }).catch(() => { /* 错误已进 state.error，这里只是不产生 unhandled rejection */ })
  }, [])

  // session_meta 广播（后端 LLM 自动标题落库后发一次）⇒ 左栏会话行立刻换标题。
  // ⚠ Rail 持**独立** project store（不是 App 的 homeStore，见 useAppState.js:88 的注释），
  //   App 侧 homeDispatch 到不了这里 ⇒ 必须自己订阅进程级事件通道（零轮询、零 IPC 往返）。
  useEffect(() => {
    return onAnyChatEvent((ev) => {
      if (ev && ev.t === 'session_meta' && ev.title) {
        dispatch({ type: 'session/autoTitle', conversationId: ev.sid, title: ev.title })
      }
    })
  }, [])

  // 会话对话状态：后端每 30 秒经 WS 一次性推「正在对话」的清单 ⇒ 左栏动态图标。
  useEffect(() => subscribeSessionStatus(dispatch), [dispatch])

  // App 侧草稿落库（materializeDraft → session/add 只进 homeStore）后 tick+1，
  // 本组件重拉 list_projects —— 左栏（项目组 + inbox 组）立即出现新会话行，不用手动刷新。
  const refreshTickRef = useRef(0)
  useEffect(() => {
    if (refreshTick > refreshTickRef.current) {
      refreshTickRef.current = refreshTick
      listProjects({ dispatch }).catch(() => {})
    }
  }, [refreshTick])
}

// 工作区流：切工作区 / 新建 / 重命名。
function railWorkspaceActions(ctx) {
  const { state, dispatch, setWsMenuOpen, setActiveProjectId, setPrompt, onWorkspaceChanged } = ctx
  function selectWorkspace(workspaceId) {
    dispatch({ type: 'workspace/select', workspaceId })
    setWsMenuOpen(false)
    setActiveProjectId(null)
    // 同步后端 activeWorkspace（pid=0 inbox 的路由 dbCh(0) 依赖它）。
    // settle 成功后再①重拉本组件列表、②通知 App 重拉 homeStore —— 顺序很重要：
    // 后端 list_projects 回的是 db::activeWorkspace() 真值，必须等 set_active_workspace
    // 写入完成后再拉，否则 App 拿到的还是旧工作区（Composer 下拉过滤就错了）。
    // 失败 toast（前端切换已生效，只是 inbox / 下拉数据可能过期）。
    setActiveWorkspace({ workspaceId })
      .then(() => {
        listProjects({ dispatch }).catch(() => {})
        onWorkspaceChanged && onWorkspaceChanged(workspaceId)
      })
      .catch((e) => showToast(`切换工作区同步失败：${(e && e.message) || e}`))
  }
  function addWorkspaceFlow() {
    setPrompt({ kind: 'workspace-add', title: '新建工作区', label: '工作区名称', value: '' })
  }
  function renameWorkspaceFlow(workspaceId) {
    const w = state.workspaces.find((x) => x.workspace_id === workspaceId)
    if (!w) return
    setPrompt({
      kind: 'workspace-rename', workspaceId, title: '重命名工作区',
      label: '工作区名称', value: w.name || '',
    })
  }
  return { selectWorkspace, addWorkspaceFlow, renameWorkspaceFlow }
}

// 工作区流：删工作区（只删空的）。
function railWorkspaceDeleteAction(ctx) {
  const { state, dispatch, setActiveProjectId } = ctx
  // 删工作区（只删空的；默认工作区 id=1 不可删；后端拒绝**不吞**，按 reason 提示）
  async function deleteWorkspaceFlow(workspaceId) {
    // 默认工作区：界面上该项已 disabled，这里再兜一层
    if (workspaceId === 1) return
    let res
    try {
      res = await deleteWorkspace({ dispatch, workspaceId })
    } catch (e) {
      showToast(`删除失败：${(e && e.message) || e}`)
      return
    }
    if (res.ok) {
      if (state.activeWorkspaceId === workspaceId) {
        setActiveProjectId(null)
        // 默认切到剩余的第一个工作区（与 reducer 'workspace/remove' 同一套回退逻辑），
        // 并同步后端 activeWorkspace（inbox 路由依赖）+ 重拉列表。
        const remaining = state.workspaces.filter((w) => w.workspace_id !== workspaceId)
        const nextWs = remaining[0]?.workspace_id
        if (nextWs != null) {
          dispatch({ type: 'workspace/select', workspaceId: nextWs })
          setActiveWorkspace({ workspaceId: nextWs })
            .then(() => listProjects({ dispatch }))
            .catch(() => { /* toast 由 selectWorkspace 同款路径兜底，这里静默 */ })
        }
      }
      showToast('已删除工作区')
      return
    }
    const msg = res.reason === 'default_workspace' ? '默认工作区不可删除'
      : res.reason === 'not_empty' ? `该工作区还有 ${res.project_count ?? ''} 个项目，请先移出或删除`
        : '工作区不存在'
    showToast(msg)
  }
  return { deleteWorkspaceFlow }
}

// 项目流：重命名 / 资源管理器打开 / 移动。
function railProjectActions(ctx) {
  const { state, dispatch, setPrompt, activeProjectId, setActiveProjectId } = ctx
  function renameProjectFlow(projectId) {
    const p = state.projects[projectId]
    if (!p) return
    // ★ 只改 display_name（registry 独立列），不动 path/path_key
    setPrompt({
      kind: 'project', projectId, title: '重命名项目',
      label: '项目显示名', value: p.display_name || '',
    })
  }
  // 双击项目名 = 在资源管理器中打开（后端 ShellExecuteW 打开 registry.path）
  async function revealProjectFlow(projectId) {
    let res
    try {
      res = await revealProject({ projectId })
    } catch (e) {
      showToast(`打开失败：${(e && e.message) || e}`)
      return
    }
    if (!res || res.ok !== false) return
    // ok:false 是**业务态**：后端明确没做这件事，逐种如实说（不吞、也不谎报成功）
    const msg = res.reason === 'missing' ? '项目路径已不存在'
      : res.reason === 'not_found' ? '项目不存在'
        : res.reason === 'unsupported' ? '当前平台未实现「在资源管理器中打开」'
          : '打开资源管理器失败'
    showToast(msg)
  }
  // move_project：移动成功后**不自动切工作区**（移动=整理归类，强行切上下文很突兀）。
  // 🔴 必须给反馈，否则项目从段B 消失会被误认为被删。反馈用 .toast
  //   —— 它是 pointer-events:none，**放不了「切换过去」链接**（缺口已登记）。
  async function moveProjectFlow(projectId, workspaceId) {
    const target = state.workspaces.find((w) => w.workspace_id === workspaceId)
    try {
      await moveProject({ dispatch, projectId, workspaceId })
    } catch (e) {
      showToast(`移动失败：${(e && e.message) || e}`)
      return
    }
    // 项目离开当前工作区，清焦点
    if (activeProjectId === projectId) setActiveProjectId(null)
    showToast(target ? `已移动到「${target.name}」` : '已移动')
  }
  return { renameProjectFlow, revealProjectFlow, moveProjectFlow }
}

// 项目流：删除项目（直接删）/ 新增项目。
function railProjectAddAction(ctx) {
  const { state, dispatch, setPickerOpen, newSession, activeSessionId, controlledSessionId, activeProjectId, setActiveProjectId } = ctx
  async function deleteProjectFlow(projectId) {
  // —— 删除：**直接执行，无确认弹窗**（用户两次强调）——
  // 删除前先**取消该项目下打开中会话的聊天** —— agent_cli worker 持有 project.db
  //   句柄，不先取消的话目录进回收站会失败（Windows 无法移动带打开句柄的目录）。
  //   bridgeChatCancel 幂等（会话不在聊则 no-op）；不弹确认、不改变「直接删」的交互。
    const p = state.projects[projectId]
    try {
      const sessions = state.sessionsByProject[projectId] || []
      const openSids = sessions
        .map((s) => s.conversation_id)
        .filter((cid) => cid === activeSessionId || cid === controlledSessionId)
      for (const cid of openSids) {
        try { await bridgeChatCancel(cid) } catch (_) { /* 尽力取消，失败不阻断删除 */ }
      }
      const res = await deleteProject({ dispatch, projectId })
      if (res && res.warning) showToast(res.warning)
      else showToast(`已删除项目「${p?.display_name || ''}」（库记录与日志目录已一并删除）`)
    } catch (e) {
      showToast(`删除失败：${(e && e.message) || e}`)
      return
    }
    if (activeProjectId === projectId) setActiveProjectId(null)
  }
  async function addProjectFlow({ path, displayName, alsoCreate }) {
    // 新项目落在**当前工作区**（一个项目恰属一个工作区）
    let p
    try {
      p = await addProject({ dispatch, path, displayName, workspaceId: state.activeWorkspaceId })
    } catch (e) {
      showToast(`添加失败：${(e && e.message) || e}`)
      return
    }
    setPickerOpen(false)
    // 传 p：addProject 的 dispatch 还没 render 到 state.projects，靠 preset 拿真名/真路径。
    if (alsoCreate) newSession(p.project_id, p)
  }
  return { deleteProjectFlow, addProjectFlow }
}

// 会话流：选中 / 重命名 / 删除。
function railSessionActions(ctx) {
  const { dispatch, state, activeSessionId, controlledSessionId, setLocalSessionId, setActiveProjectId, setPrompt, onOpenSession } = ctx
  function selectSession(session) {
    setLocalSessionId(session.conversation_id)
    setActiveProjectId(session.project_id || null)
    // 把项目名/路径一并带给宿主（Z1 的 project 徽标、Z5 的项目权限 chip、Z6 的项目路径都读它）。
    // 只读 state 里已有的项目对象，不改任何数据。inbox（pid=0）无注册行 → 固定名「未指定项目」。
    const p = state.projects[session.project_id]
    onOpenSession && onOpenSession({
      ...session,
      project_name: session.project_id === 0 ? '未指定项目' : p?.display_name,
      project_path: session.project_id === 0 ? '' : p?.path,
    })
  }
  function renameSessionFlow(session) {
    setPrompt({
      kind: 'session', session, title: '重命名会话',
      label: '会话标题', value: session.title || '',
    })
  }
  async function deleteSessionFlow(session) {
    try {
      // 🔴 先停掉正在跑的会话：agent 还在往该 convId 写行，先删库的话它会把数据
      //    写成孤儿行（convId 已不在 conversationlist 里）。同 deleteProjectFlow 的处理。
      const cid = session.conversation_id
      if (cid === activeSessionId || cid === controlledSessionId) {
        try { await bridgeChatCancel(cid) } catch (_) { /* 尽力取消，失败不阻断删除 */ }
      }
      // session.project_id=0（inbox 会话）合法 —— C++ 会话类命令已放开 pid=0。
      await deleteSession({ dispatch, projectId: session.project_id, conversationId: cid })
    } catch (e) {
      showToast(`删除失败：${(e && e.message) || e}`)
      return
    }
    showToast(`已删除会话「${session.title || ''}」`)
  }
  return { selectSession, renameSessionFlow, deleteSessionFlow }
}

// 会话流：在项目下新建会话（真落库）。
function railSessionNewAction(ctx) {
  const { dispatch, state, activeSessionId, controlledSessionId, setLocalSessionId, setActiveProjectId, onNewSession } = ctx
  //   右侧「项目浏览」直接报「项目路径未注册（registry.path 为空）」—— 而库里 path 是对的）。
  async function newSession(projectId, presetProject = null) {
  // 入口①：项目行 hover ＋ ⇒ 在该项目下开新会话（1 步）—— **真落库**。
  //
  // 🔴 conversation_id 由前端生成，且必须与 App 的 session store 用**同一个** id：
  //   两边若各生成一个，点开该会话时 chat_start 带的是另一个 sid，同一会话在库里落成两行。
  //   故这里用 sessions.js::makeSessionId()（`<wid>_<uuid>`），再把同一个 cid 交给 onNewSession。
  // 后端回**整行**（agent_name / cwd / created_at 等只有库里有真值的字段），不在前端编。
  // projectId=0 = 未指定项目（inbox，C++ 落 <root>/<wsId>/0/project.db）。
  // 🔴 presetProject：调用方手里**已经有**那一行项目对象时必须传进来（新增项目后立刻建会话）。
  //   `state.projects` 是上一次 render 的快照，addProject 的 dispatch 要等下一次 render 才可见；
  //   在同一 tick 里紧跟 newSession 读 state 会读到空 ⇒ project_name/project_path 丢失
  //   （2026-10-17 端到端实测：新增项目勾「同时建会话」进来，头部只有「project 20」没有项目名，
    const cid = makeSessionId()
    let s
    try {
      s = await createSessionInProject({ dispatch, projectId, conversationId: cid })
    } catch (e) {
      showToast(`新建会话失败：${(e && e.message) || e}`)
      return
    }
    const convId = s?.conversation_id || cid
    dispatch({ type: 'open/add', conversationId: convId })
    setLocalSessionId(convId)
    setActiveProjectId(projectId || null)
    const p = presetProject || state.projects[projectId]
    onNewSession && onNewSession(projectId, {
      ...s, project_id: projectId,
      project_name: projectId === 0 ? '未指定项目' : p?.display_name,
      project_path: projectId === 0 ? '' : p?.path,
    })
  }
  return { newSession }
}

// 会话流：清空「未指定项目」组。
function railSessionClearAction(ctx) {
  const { dispatch, inboxSessions, activeSessionId, controlledSessionId } = ctx
  // 清空「未指定项目」组（clear_inbox）：后端逐条真删（会话行 + 5 张子表行），回 deleted/failed 计数。
  async function clearInboxFlow() {
    try {
      // 同 deleteSessionFlow：先停掉**正在跑的 inbox 会话**（别的项目的会话不动）。
      const inboxCids = new Set(inboxSessions.map((s) => s.conversation_id))
      for (const cid of [activeSessionId, controlledSessionId]) {
        if (!cid || !inboxCids.has(cid)) continue
        try { await bridgeChatCancel(cid) } catch (_) { /* 尽力取消，失败不阻断清空 */ }
      }
      const res = await clearInbox({ dispatch })
      const n = res?.deleted ?? 0
      showToast(`已清空未指定项目会话（删除 ${n} 条${res?.failed ? `，失败 ${res.failed} 条` : ''}）`)
    } catch (e) {
      showToast(`清空失败：${(e && e.message) || e}`)
    }
  }
  return { clearInboxFlow }
}

// 输入弹层：按 kind 分发到重命名 / 新建命令。
function railPromptAction(ctx) {
  const { dispatch, state, prompt, setPrompt, setBusy } = ctx
  // 输入弹层确认 → 按 kind 分发到对应命令。值没变则不发包（避免无意义的库写入 + toast 噪声）。
  async function doPrompt(text) {
    if (!prompt) return
    setBusy(true)
    try {
      if (prompt.kind === 'session') {
        const s = prompt.session
        if (text !== (s.title || '')) {
          await renameSession({ dispatch, projectId: s.project_id, conversationId: s.conversation_id, title: text })
          showToast('已重命名会话')
        }
      } else if (prompt.kind === 'project') {
        const p = state.projects[prompt.projectId]
        if (text !== (p?.display_name || '')) {
          await renameProject({ dispatch, projectId: prompt.projectId, name: text })
          showToast('已重命名项目')
        }
      } else if (prompt.kind === 'workspace-add') {
        await addWorkspace({ dispatch, name: text })
        showToast(`已新建工作区「${text}」`)
      } else if (prompt.kind === 'workspace-rename') {
        await renameWorkspace({ dispatch, workspaceId: prompt.workspaceId, name: text })
        showToast('已重命名工作区')
      }
    } catch (e) {
      showToast(`操作失败：${(e && e.message) || e}`)
    } finally {
      setBusy(false)
      setPrompt(null)
    }
  }
  return { doPrompt }
}

// Rail 的动作集合：各业务流拼成一个 actions 对象（子组件只认这一个入口）。
function railActions(st, props) {
  const ctx = {
    ...st, controlledSessionId: props.controlledSessionId, onOpenSession: props.onOpenSession,
    onNewSession: props.onNewSession, onWorkspaceChanged: props.onWorkspaceChanged,
  }
  const sessionNew = railSessionNewAction(ctx)
  return {
    ...railWorkspaceActions(ctx), ...railWorkspaceDeleteAction(ctx),
    ...railProjectActions(ctx), ...railProjectAddAction({ ...ctx, newSession: sessionNew.newSession }),
    ...railSessionActions(ctx), ...sessionNew, ...railSessionClearAction(ctx),
    ...railPromptAction(ctx),
  }
}

// 头：工作区选择器（"显示/隐藏 Rail" 按钮在 AppBar 左区）。
function RailHead(props) {
  const { st, actions } = props
  const { state, wsMenuOpen, setWsMenuOpen, activeWorkspace } = st
  return (
    <div className="z-rail-head">
      <div className="z-rail-head-row">
        {/* ===== 段 A：工作区选择器 ===== */}
        <div className="z-ws-wrap">
          <button
            className="z-ws"
            aria-haspopup="listbox"
            aria-expanded={wsMenuOpen}
            onClick={() => setWsMenuOpen((v) => !v)}
            title={activeWorkspace ? `${activeWorkspace.name} 工作区` : '选择工作区'}
          >
            <span className="z-ws-av">{(activeWorkspace?.name || 'ws').slice(0, 2)}</span>
            <span className="z-ws-tx">
              <b>{activeWorkspace?.name || '未选择工作区'}</b>
              <span>{activeWorkspace ? `${projectCountOfWorkspace(state, activeWorkspace.workspace_id)} 个项目` : '—'}</span>
            </span>
            <Icon name="chevDown" size={14} className={`z-ws-cx${wsMenuOpen ? ' open' : ''}`} />
          </button>
          {wsMenuOpen && (
            <WorkspaceMenu
              state={state}
              onSelect={actions.selectWorkspace}
              onRename={(id) => { setWsMenuOpen(false); actions.renameWorkspaceFlow(id) }}
              onDelete={actions.deleteWorkspaceFlow}
              onAdd={() => { setWsMenuOpen(false); actions.addWorkspaceFlow() }}
            />
          )}
        </div>
      </div>
    </div>
  )
}

// 工作区下拉：工作区列表 + 「新建工作区」入口。
function WorkspaceMenu(props) {
  const { state, onSelect, onRename, onDelete, onAdd } = props
  return (
    <div className="z-ws-menu" role="listbox" aria-label="工作区列表">
      {state.workspaces.map((w) => (
        <WorkspaceMenuItem
          key={w.workspace_id}
          w={w}
          state={state}
          isDefault={w.workspace_id === 1}
          onSelect={onSelect}
          onRename={onRename}
          onDelete={onDelete}
        />
      ))}
      {/* 新建工作区（唯一入口）。 */}
      <button
        className="z-ws-add"
        onClick={() => { onAdd() }}
      >
        <Icon name="plus" size={13} />
        <span>新建工作区</span>
      </button>
    </div>
  )
}

// 工作区下拉里的一行：选中 / 重命名 / 删除。
function WorkspaceMenuItem(props) {
  const { w, state, isDefault, onSelect, onRename, onDelete } = props
  return (
    <div className={`z-ws-item${w.workspace_id === state.activeWorkspaceId ? ' on' : ''}`}>
      <button
        className="z-ws-pick"
        role="option"
        aria-selected={w.workspace_id === state.activeWorkspaceId}
        onClick={() => onSelect(w.workspace_id)}
      >
        <span className="z-ws-av sm">{(w.name || 'ws').slice(0, 2)}</span>
        <span className="z-ws-tx">
          <b>{w.name}</b>
          <span>{projectCountOfWorkspace(state, w.workspace_id)} 个项目</span>
        </span>
        {w.workspace_id === state.activeWorkspaceId && <Icon name="ok" size={14} />}
      </button>
      {/* 重命名工作区（设计稿未画此入口）。 */}
      <button
        className="z-mini z-ws-del"
        title="重命名工作区"
        aria-label="重命名工作区"
        onClick={() => { onRename(w.workspace_id) }}
      >
        <Icon name="compose" size={12} />
      </button>
      {/* 删除项：默认工作区 disabled + tooltip */}
      <button
        className="z-mini z-ws-del"
        disabled={isDefault}
        title={isDefault ? '默认工作区不可删除' : '删除工作区（仅可删空工作区）'}
        aria-label={isDefault ? '默认工作区不可删除' : '删除工作区'}
        onClick={() => onDelete(w.workspace_id)}
      >
        <Icon name="trash" size={12} />
      </button>
    </div>
  )
}

// 体：段B（新建任务 + 项目树 + 未指定项目组）。
function RailBody(props) {
  const { st, actions, onNewTask } = props
  const { state, projects, inboxSessions, activeProjectId, activeSessionId } = st
  const { setActiveProjectId, setPickerOpen, setProjectViewId } = st
  return (
    <div className="z-rail-body">
      {state.error ? <div className="z-rail-err" role="alert">项目列表加载失败：{state.error}</div> : null}
      <button
        className="z-new-task"
        onClick={() => onNewTask && onNewTask()}
        title="新建任务：先开一条未绑定项目的草稿，发送前在输入框下方选择项目"
      >
        <Icon name="plus" size={13} />
        <span>新建任务</span>
      </button>
      <ProjectTree
        projects={projects}
        sessionsByProject={state.sessionsByProject}
        inboxSessions={inboxSessions}
        workspaces={state.workspaces}
        activeWorkspaceId={state.activeWorkspaceId}
        activeProjectId={activeProjectId}
        activeSessionId={activeSessionId}
        onSelectProject={setActiveProjectId}
        onNewSession={actions.newSession}
        onSelectSession={actions.selectSession}
        onRenameProject={actions.renameProjectFlow}
        onDeleteProject={actions.deleteProjectFlow}
        onRevealProject={actions.revealProjectFlow}
        onMoveProject={actions.moveProjectFlow}
        onRenameSession={actions.renameSessionFlow}
        onDeleteSession={actions.deleteSessionFlow}
        onClearInbox={actions.clearInboxFlow}
        onAddProject={() => setPickerOpen(true)}
        onOpenProject={(pid) => setProjectViewId(pid)}
      />
    </div>
  )
}

// 脚：全局入口（降级为一行）。
//     设置页 = SettingsModal（左侧菜单 + 右侧设置页：通用设置 / 模型管理 / 关于）。
//     与 AppBar 的设置按钮**同一个浮层**（App.jsx 的 settingsOpen），不是两套。
function RailFoot(props) {
  const { onSettings } = props
  return (
    <div className="z-rail-foot">
      <button
        className="z-foot-row"
        title="设置（主题 / 只读配置项）"
        onClick={() => onSettings && onSettings()}
      >
        <Icon name="settings" size={14} className="z-foot-ic" />
        <span>设置</span>
        <span className="z-foot-note">主题 / config.yaml</span>
      </button>
    </div>
  )
}

// Overlay：项目选择器（入口③）+ 项目详情 + 重命名 / 新建输入弹层。
function RailOverlays(props) {
  const { st, actions } = props
  const { state, pickerOpen, setPickerOpen, projectViewId, setProjectViewId } = st
  const { prompt, setPrompt, busy, setActiveProjectId } = st
  return (
    <>
      <ProjectPickerModal
        open={pickerOpen}
        projects={Object.values(state.projects)}
        onPick={(p) => { setActiveProjectId(p.project_id); actions.newSession(p.project_id, p); setPickerOpen(false) }}
        onAdd={actions.addProjectFlow}
        onClose={() => setPickerOpen(false)}
        busy={busy}
      />
      <ProjectView
        open={!!projectViewId}
        project={projectViewId != null ? state.projects[projectViewId] : null}
        sessions={projectViewId != null ? (state.sessionsByProject[projectViewId] || []) : []}
        onClose={() => setProjectViewId(null)}
        onReveal={actions.revealProjectFlow}
        onDelete={(pid) => { setProjectViewId(null); actions.deleteProjectFlow(pid) }}
        onNewSession={(pid) => { setProjectViewId(null); actions.newSession(pid) }}
        onOpenSession={(s) => { setProjectViewId(null); actions.selectSession(s) }}
      />
      <PromptModal
        open={!!prompt}
        title={prompt?.title}
        label={prompt?.label}
        initialValue={prompt?.value || ''}
        confirmText={prompt?.kind === 'workspace-add' ? '创建' : '保存'}
        busy={busy}
        onConfirm={actions.doPrompt}
        onClose={() => !busy && setPrompt(null)}
      />
    </>
  )
}
export default function Rail({
  onToggleCollapsed,
  activeSessionId: controlledSessionId,
  onOpenSession,
  onNewSession,
  onNewTask,          // 段B 顶部「＋ 新建任务」→ App 打开草稿会话（Composer 选项目）
  onWorkspaceChanged, // 切工作区后通知 App 重拉 homeStore（Composer 项目下拉同源过滤）
  refreshTick = 0,    // App 草稿落库成功后 +1 → 本组件重拉 list_projects（左栏立即出现新会话）
  onSettings,
}) {
// 左栏要么 268px，要么 0px（display:none）：本组件不自持折叠状态，
//   切换完全由调用方控制 Rail 是否渲染（App.jsx 不传时 = 隐藏）。
//   onToggleCollapsed 是"显示/隐藏" 按钮的回调（AppBar 沿用）。
//   窄窗自动隐藏由 App.jsx 判（`railOpen && !railNarrow`，<600 收），不走 .z-rail.collapsed 类。
  const st = useRailState(controlledSessionId)
  useRailEffects({ dispatch: st.dispatch, refreshTick })
  const actions = railActions(st, { controlledSessionId, onOpenSession, onNewSession, onWorkspaceChanged })
  return (
    <aside className="z-rail" aria-label="Z0 Rail">
      <RailHead st={st} actions={actions} />
      <RailBody st={st} actions={actions} onNewTask={onNewTask} />
      <RailFoot onSettings={onSettings} />
      <RailOverlays st={st} actions={actions} />
    </aside>
  )
}

// 数据（全部来自 lib/projects.js，本组件持 useReducer）：
//   state.workspaces[].workspace_id / .name / .sort_order / .last_open_at  ← 段A 工作区选择器
//   state.activeWorkspaceId                                    ← 段A 高亮 & 段B 过滤依据
//   projectsOfWorkspace(state) → project 行                    ← 段B（ProjectTree）
//   sessionsByProject[project_id][]                            ← 段B 展开的会话子项
//   sessionsByProject[0]（= inbox，未指定项目）                ← 段B 置底组
//
// 【交互口径（用户拍板）】
//   · 段B 顶部「＋ 新建任务」：打开**草稿会话**（未绑定项目），发送前在 Composer
//     下拉里选项目（含「未指定项目」）；选中即 create_session_in_project 落库。
//   · 项目行 hover 三钮：＋ 新增对话 / 🗑 删除（**直接删，无确认弹窗**）/ ⋯ 菜单。
//   · 删除项目 / 删除会话 / 清空 inbox 均**直接执行，不弹确认框**（用户两次强调）。
//   · 切工作区时同步后端 set_active_workspace（pid=0 inbox 的路由依赖它），并重拉列表。
//
// 【两条数据路径】（给接线人，勿当死代码）：
//   · 真实路径：C++ src/midware/project_bridge.cpp —— 命令名见 lib/projects.js
//     的 PROJECT_COMMANDS / WORKSPACE_COMMANDS；库是 registry.db + 每项目 project.db
//     （inbox 会话落 <root>/<wsId>/0/project.db）。
//   · 演示路径：lib/projects.js 的 mockBridge（内置假数据），**仅在浏览器 dev 预览**用
//     （bridgeAvailable() 为假时）。memoc.exe 内永远走真实路径。
//
// 【反馈口径】本组操作的结果一律用设计稿的 `.toast`（lib/toast.js 的 showToast）——
//   它是 pointer-events:none 的纯展示浮层，所以「带操作链接的提示」做不到（缺口已登记）。

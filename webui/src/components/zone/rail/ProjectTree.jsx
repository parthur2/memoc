// ProjectTree.jsx — Z0 段B「项目树」（项目 → 会话 两级树 + 「未指定项目」置底组）
// 交互口径（用户拍板）：项目行 hover 三钮（＋ 新增对话 / 🗑 **直接删，无确认** / ⋯ 菜单）；每组会话**默认显示 10 条**，「更多（N）」展开全部；未指定项目组置底（无 ⋯ 菜单）。
// 🔴 展开策略：本工作区**有几个项目就展开几层**；仅 1 个项目时不做单子节点缩进、该项目默认展开（但仍可折叠，v1.19.0）；展开状态**跨重启保留**（真源 = registry.db base_config 的 ui.rail_expanded，见 lib/railExpand.js）。
import { useEffect, useRef, useState } from 'react'
import { Icon, StatusDot } from '../shared/icons'
import { isRailGroupOpen, loadRailExpanded, saveRailExpanded } from '../../../lib/railExpand'

function fmtTime(ts) {
  if (!ts) return ''
  const d = new Date(ts)
  const now = new Date()
  if (d.toDateString() === now.toDateString()) {
    return d.toLocaleTimeString('zh-CN', { hour12: false, hour: '2-digit', minute: '2-digit' })
  }
  const days = Math.floor((now - d) / 86400000)
  if (days < 1) return '昨天'
  if (days < 30) return `${days} 天前`
  return d.toLocaleDateString('zh-CN', { month: '2-digit', day: '2-digit' })
}

const MENU_W = 190
// 每组默认显示的会话条数（用户拍板「默认显示10条对话，点击更多可以显示全部」）
const DEFAULT_VISIBLE = 10

// 会话行（项目组与 inbox 组共用一份渲染，避免两条入口各写一遍必然走样）
function SessionRow({ s, activeSessionId, onSelectSession, onRenameSession, onDeleteSession }) {
  return (
    <div
      className={`z-it${s.conversation_id === activeSessionId ? ' on' : ''}`}
      onClick={() => onSelectSession && onSelectSession(s)}
      title={s.title}
    >
      <StatusDot session={s} />
      <span className="z-it-nm">{s.title || '未命名会话'}</span>
      <span className="z-it-tm">{fmtTime(s.updated_at)}</span>
      {s.runtime_state === 'running' && (
        <Icon name="spin" size={11} className="z-it-run" title="对话中" />
      )}
      <span className="z-it-acts">
        <button
          className="z-mini"
          title="重命名会话"
          aria-label="重命名会话"
          onClick={(e) => { e.stopPropagation(); onRenameSession && onRenameSession(s) }}
        >
          <Icon name="compose" size={12} />
        </button>
        <button
          className="z-mini"
          title="删除会话（直接删，无确认）"
          aria-label="删除会话"
          onClick={(e) => { e.stopPropagation(); onDeleteSession && onDeleteSession(s) }}
        >
          <Icon name="trash" size={12} />
        </button>
      </span>
    </div>
  )
}

// 一组会话行：默认前 DEFAULT_VISIBLE 条 + 「更多（N）」展开全部
function SessionRows({ groupId, list, moreSet, toggleMore, ...rowProps }) {
  if (!list.length) return <div className="z-empty-hint sm">暂无会话</div>
  const showAll = moreSet.has(groupId)
  const visible = showAll ? list : list.slice(0, DEFAULT_VISIBLE)
  const hidden = list.length - visible.length
  return (
    <>
      {visible.map((s) => (
        <SessionRow key={s.conversation_id} s={s} {...rowProps} />
      ))}
      {hidden > 0 && (
        <div
          className="z-it more"
          onClick={(e) => { e.stopPropagation(); toggleMore(groupId) }}
          title={`还有 ${hidden} 条，点击全部显示`}
        >
          <Icon name="chevDown" size={13} className="z-it-ic" />
          <span className="z-it-nm">更多（{hidden}）</span>
        </div>
      )}
    </>
  )
}
// 展开/收缩：**用户显式设定过的组**（组 id → 是否展开）。没设过的组走默认规则。
// 真源 = base_config 的 ui.rail_expanded（启动读一次 / 点一下写回）。
function useRailExpanded(single) {
  const [overrides, setOverrides] = useState({})
  const overridesRef = useRef(overrides)
  overridesRef.current = overrides
  // 用户是否已经点过 chevron（点过 ⇒ 后端读回来的记忆**不再覆盖**用户刚才的操作）
  const touchedRef = useRef(false)
  // 启动读一次后端记忆（桥不可用 / 读失败 ⇒ 空对象 = 走默认规则，不报错）。
  useEffect(() => {
    let alive = true
    loadRailExpanded().then((m) => {
      if (!alive) return
      // 🔴 读取是异步的：用户可能已经点过 chevron ⇒ 这时读回来的旧记忆会**盖掉**用户的操作。
      if (!touchedRef.current) setOverrides(m)
    })
    return () => { alive = false }
  }, [])

  // 写回：点一下就存（防抖 300ms 合并连点）—— 不等「关闭 app 时」再写，
  // 那样进程被强杀/崩溃就丢了。
  const saveTimer = useRef(null)
  useEffect(() => () => {
    if (saveTimer.current) clearTimeout(saveTimer.current)
  }, [])
  function persist(next) {
    overridesRef.current = next
    if (saveTimer.current) clearTimeout(saveTimer.current)
    saveTimer.current = setTimeout(() => {
      saveTimer.current = null
      saveRailExpanded(overridesRef.current)
    }, 300)
  }
  // 某组当前是否展开：显式记忆优先，否则默认（项目组：单项目默认展开，多项目默认折叠；
  // inbox 组默认折叠）。记忆尚未读回来时也走默认 ⇒ 不闪。
  function openOf(id) {
    if (id === 0) return isRailGroupOpen(overrides, 0, false)
    return isRailGroupOpen(overrides, id, single)
  }

  function toggle(projectId) {
    touchedRef.current = true
    const next = { ...overridesRef.current, [String(projectId)]: !openOf(projectId) }
    setOverrides(next)
    persist(next)
  }
  return { openOf, toggle }
}

// 「更多」展开集合（组 id：项目 pid 或 0=inbox）；一次性展开，不收起（折叠随 chevron）
function useMoreGroups() {
  const [moreSet, setMoreSet] = useState(() => new Set())
  function toggleMore(groupId) {
    setMoreSet((prev) => {
      const next = new Set(prev)
      next.add(groupId)
      return next
    })
  }
  return { moreSet, toggleMore }
}

// ⋯ 菜单：{ projectId, x, y, mode:'main'|'move' }
function useProjectMenu() {
  const [menu, setMenu] = useState(null)
  // ⋯ 菜单：点击别处 / Esc / 滚动 关闭
  useEffect(() => {
    if (!menu) return undefined
    const close = () => setMenu(null)
    const onKey = (e) => { if (e.key === 'Escape') close() }
    document.addEventListener('mousedown', close)
    document.addEventListener('keydown', onKey)
    window.addEventListener('scroll', close, true)
    return () => {
      document.removeEventListener('mousedown', close)
      document.removeEventListener('keydown', onKey)
      window.removeEventListener('scroll', close, true)
    }
  }, [menu])
  function openMenu(e, projectId) {
    e.preventDefault()
    e.stopPropagation()
    const r = e.currentTarget.getBoundingClientRect()
    setMenu({
      projectId,
      x: Math.max(8, Math.min(r.right - MENU_W, window.innerWidth - MENU_W - 8)),
      y: r.bottom + 4,
      mode: 'main',
    })
  }
  return { menu, setMenu, openMenu }
}

// 段头：项目数 + 「＋ 添加项目」入口。
function TreeHead(props) {
  const { ctx } = props
  return (
    <div className="z-sec">
      项目
      <span className="z-sec-n">{ctx.projects.length}</span>
      {ctx.onAddProject && (
        <button className="z-sec-add" title="添加项目" aria-label="添加项目"
          onClick={() => ctx.onAddProject()}>
          <Icon name="plus" size={12} />添加项目
        </button>
      )}
    </div>
  )
}

// 项目行（名字 / 会话数 / 展开钮）。
function ProjectRow(props) {
  const { p, list, open, ctx } = props
  const focused = p.project_id === ctx.activeProjectId
  // 契约②：M（运行数）= runtime_state==='running' 的会话数（派生，不落库）
  const running = list.filter((s) => s.runtime_state === 'running').length
  return (
    <div
      className={`z-prj${focused ? ' on' : ''}${p.missing ? ' missing' : ''}`}
      onClick={() => ctx.onSelectProject && ctx.onSelectProject(p.project_id)}
      title={p.missing ? `目录不存在：${p.path}` : p.path}
    >
      <button
        className={`z-cx${open ? ' open' : ''}`}
        onClick={(e) => { e.stopPropagation(); ctx.toggle(p.project_id) }}
        aria-label={open ? '折叠项目' : '展开项目'}
        title={open ? '折叠' : '展开'}
      >
        <Icon name="chev" size={12} strokeWidth={2} />
      </button>
      <span className="z-prj-sq">{(p.display_name || '?').slice(0, 2).toLowerCase()}</span>
      <span className="z-prj-nm">{p.display_name}</span>
      {p.missing
        ? <span className="z-prj-miss" title="目录不存在"><Icon name="warn" size={12} /></span>
        : <span className="z-prj-n">{p.session_count ?? list.length} 会话{running ? ` · ${running} 运行` : ''}</span>}
      <ProjectActions p={p} ctx={ctx} />
    </div>
  )
}

// hover 三钮：＋ 新增对话（单击直达）/ 🗑 删除项目（直接删）/ ⋯ 菜单
function ProjectActions(props) {
  const { p, ctx } = props
  const pid = p.project_id
  return (
    <span className="z-prj-acts">
      <button
        className="z-mini"
        onClick={(e) => { e.stopPropagation(); ctx.onNewSession && ctx.onNewSession(pid) }}
        title={`对 ${p.display_name} 开新会话`}
        aria-label={`对 ${p.display_name} 开新会话`}
      >
        <Icon name="plus" size={12} />
      </button>
      <button
        className="z-mini"
        onClick={(e) => { e.stopPropagation(); ctx.onDeleteProject && ctx.onDeleteProject(pid) }}
        title={`删除项目「${p.display_name}」（直接删，连库记录与日志目录）`}
        aria-label={`删除项目：${p.display_name}`}
      >
        <Icon name="trash" size={12} />
      </button>
      <button
        className={`z-mini${ctx.menu && ctx.menu.projectId === pid ? ' on' : ''}`}
        onClick={(e) => ctx.openMenu(e, pid)}
        title="更多操作"
        aria-label="更多操作"
        aria-haspopup="menu"
        aria-expanded={!!(ctx.menu && ctx.menu.projectId === pid)}
      >
        <Icon name="more" size={14} />
      </button>
    </span>
  )
}

// 一个项目组：项目行 + 该项目下的会话列表。
function ProjectGroup(props) {
  const { p, ctx } = props
  const pid = p.project_id
  const list = ctx.sessionsByProject[pid] || []
  // 显式记忆优先，否则默认（单项目默认展开，可折叠）
  const open = ctx.openOf(pid)
  return (
    <div className="z-prj-group">
      <ProjectRow p={p} list={list} open={open} ctx={ctx} />
      {open && (
        <div className={`z-sess${ctx.single ? ' flat' : ''}`}>
          <SessionRows
            groupId={pid}
            list={list}
            moreSet={ctx.moreSet}
            toggleMore={ctx.toggleMore}
            {...ctx.rowProps}
          />
        </div>
      )}
    </div>
  )
}

// 未指定项目组的行（无 ⋯ 菜单：inbox 只保留删除会话能力）。
function InboxRow(props) {
  const { ctx, open } = props
  return (
    <div
      className={`z-prj${ctx.activeProjectId === 0 ? ' on' : ''}`}
      onClick={() => ctx.onSelectProject && ctx.onSelectProject(0)}
      title="未指定项目的会话（系统默认分类）"
    >
      <button
        className={`z-cx${open ? ' open' : ''}`}
        onClick={(e) => { e.stopPropagation(); ctx.toggle(0) }}
        aria-label={open ? '折叠未指定项目' : '展开未指定项目'}
        title={open ? '折叠' : '展开'}
      >
        <Icon name="chev" size={12} strokeWidth={2} />
      </button>
      <span className="z-prj-sq">未</span>
      <span className="z-prj-nm">未指定项目</span>
      <span className="z-prj-n">
        {ctx.inboxSessions.length} 会话{ctx.inboxSessions.some((s) => s.runtime_state === 'running') ? ' · 1+ 运行' : ''}
      </span>
      <span className="z-prj-acts">
        <button
          className="z-mini"
          onClick={(e) => { e.stopPropagation(); ctx.onNewSession && ctx.onNewSession(0) }}
          title="在未指定项目下开新会话"
          aria-label="在未指定项目下开新会话"
        >
          <Icon name="plus" size={12} />
        </button>
        <button
          className="z-mini"
          disabled={!ctx.inboxSessions.length}
          onClick={(e) => { e.stopPropagation(); ctx.onClearInbox && ctx.onClearInbox() }}
          title="清空未指定项目的全部会话（直接删，无确认）"
          aria-label="清空未指定项目的全部会话"
        >
          <Icon name="trash" size={12} />
        </button>
      </span>
    </div>
  )
}

// 未指定项目组（置底）。
function InboxGroup(props) {
  const { ctx } = props
  const open = ctx.openOf(0)
  return (
    <div className="z-prj-group inbox">
      <InboxRow ctx={ctx} open={open} />
      {open && (
        <div className="z-sess">
          <SessionRows
            groupId={0}
            list={ctx.inboxSessions}
            moreSet={ctx.moreSet}
            toggleMore={ctx.toggleMore}
            {...ctx.rowProps}
          />
        </div>
      )}
    </div>
  )
}

// ⋯ 菜单（左键显式按钮触发，非右键）
function ProjectMenu(props) {
  const { ctx } = props
  return (
    <div
      className="z-prj-menu"
      style={{ left: ctx.menu.x, top: ctx.menu.y, width: MENU_W }}
      role="menu"
      onMouseDown={(e) => e.stopPropagation()}
    >
      {ctx.menu.mode === 'main' ? <ProjectMenuMain ctx={ctx} /> : <ProjectMenuMove ctx={ctx} />}
    </div>
  )
}

// ⋯ 菜单主档：新建 / 重命名 / 资源管理器 / 移动 / 详情 / 删除。
function ProjectMenuMain(props) {
  const { ctx } = props
  const { menu, setMenu } = ctx
  return (
    <>
      <button role="menuitem" onClick={() => { ctx.onNewSession && ctx.onNewSession(menu.projectId); setMenu(null) }}>
        <Icon name="plus" size={13} />创建新对话
      </button>
      <button role="menuitem" onClick={() => { ctx.onRenameProject && ctx.onRenameProject(menu.projectId); setMenu(null) }}>
        <Icon name="compose" size={13} />重命名
      </button>
      <button role="menuitem" onClick={() => { ctx.onRevealProject && ctx.onRevealProject(menu.projectId); setMenu(null) }}>
        <Icon name="external" size={13} />在资源管理器中打开
      </button>
      <button role="menuitem" onClick={() => setMenu((m) => ({ ...m, mode: 'move' }))}>
        <Icon name="folder" size={13} />移动到…
      </button>
      <button role="menuitem" onClick={() => { ctx.onOpenProject && ctx.onOpenProject(menu.projectId); setMenu(null) }}>
        <Icon name="file" size={13} />项目详情
      </button>
      <span className="z-menu-sep" />
      <button role="menuitem" className="danger" onClick={() => { ctx.onDeleteProject && ctx.onDeleteProject(menu.projectId); setMenu(null) }}>
        <Icon name="trash" size={13} />删除项目
      </button>
    </>
  )
}

// ⋯ 菜单「移动到…」档：列出其它工作区。
function ProjectMenuMove(props) {
  const { ctx } = props
  const { menu, setMenu } = ctx
  return (
    <>
      <div className="z-menu-head">移动到…（不自动切换工作区）</div>
      {ctx.workspaces.filter((w) => w.workspace_id !== ctx.activeWorkspaceId).map((w) => (
        <button
          key={w.workspace_id}
          role="menuitem"
          onClick={() => { ctx.onMoveProject && ctx.onMoveProject(menu.projectId, w.workspace_id); setMenu(null) }}
        >
          <Icon name="folder" size={13} />{w.name}
        </button>
      ))}
      <span className="z-menu-sep" />
      <button role="menuitem" onClick={() => setMenu((m) => ({ ...m, mode: 'main' }))}>
        ← 返回
      </button>
    </>
  )
}
export default function ProjectTree({
  projects = [],
  sessionsByProject = {},
  inboxSessions = [],      // 未指定项目组（sessionsByProject[0]，Rail 已取好）
  workspaces = [],
  activeWorkspaceId,
  activeProjectId,
  activeSessionId,
  onSelectProject,
  onNewSession,
  onSelectSession,
  onRenameProject,
  onDeleteProject,
  onRevealProject,
  onMoveProject,
  onRenameSession,
  onDeleteSession,
  onClearInbox,            // 清空未指定项目组（直接执行，无确认）
  onAddProject,
  onOpenProject,           // §5.6 点项目名进入「项目详情」
  emptyHint = '该工作区下还没有项目。',
}) {
  // 单项目 ⇒ 默认展开（但**可折叠**）；inbox 组恒不参与 single 判定
  const single = projects.length === 1
  const { openOf, toggle } = useRailExpanded(single)
  const { moreSet, toggleMore } = useMoreGroups()
  const { menu, setMenu, openMenu } = useProjectMenu()
  // 组渲染共用参数（项目组与 inbox 组同一套行渲染/展开逻辑）
  const rowProps = { activeSessionId, onSelectSession, onRenameSession, onDeleteSession }
  const ctx = {
    projects, sessionsByProject, inboxSessions, workspaces, activeWorkspaceId, activeProjectId,
    activeSessionId, onSelectProject, onNewSession, onSelectSession, onRenameProject,
    onDeleteProject, onRevealProject, onMoveProject, onRenameSession, onDeleteSession,
    onClearInbox, onAddProject, onOpenProject, emptyHint,
    single, openOf, toggle, moreSet, toggleMore, menu, setMenu, openMenu, rowProps,
  }
  return (
    <div className="z-prjtree">
      <TreeHead ctx={ctx} />
      {projects.length === 0 && <div className="z-empty-hint">{emptyHint}</div>}
      {projects.map((p) => <ProjectGroup key={p.project_id} p={p} ctx={ctx} />)}
      {onClearInbox && <InboxGroup ctx={ctx} />}
      {menu && <ProjectMenu ctx={ctx} />}
    </div>
  )
}

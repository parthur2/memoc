// HomePage.jsx — HomeView（冷启动 / 无项目时，设计稿 §5.3）；带：主内容区，Z0 Rail 仍在
// 数据：最近项目来自 registry.db（list_projects 直出）；卡片 = 名称 / 路径 / N 会话 / 最后使用时间 / ＋ 新对话；「＋ 添加项目」复用 Rail 的 ProjectPickerModal。
// 命令条 = 输入一条指令 → 在**最近使用的项目**下开新会话并发送；诚实口径：不伪造示例项目（显示空态 + 添加项目入口），加载失败显示错误（不静默空列表）。
import { useState } from 'react'
import { Icon } from '../shared/icons'
import ProjectPickerModal from '../overlays/ProjectPickerModal'

function fmtTime(ts) {
  if (!ts) return '从未'
  const d = new Date(ts)
  if (Number.isNaN(d.getTime())) return '—'
  const now = new Date()
  if (d.toDateString() === now.toDateString()) {
    return d.toLocaleTimeString('zh-CN', { hour12: false, hour: '2-digit', minute: '2-digit' })
  }
  const days = Math.floor((now - d) / 86400000)
  if (days < 1) return '昨天'
  if (days < 30) return `${days} 天前`
  return d.toLocaleDateString('zh-CN', { month: '2-digit', day: '2-digit' })
}

// 首页顶部的品牌区（标题 / 副标题）。
function HomeHero() {
  return (
    <div className="home-hero">
      <div className="home-logo">◆</div>
      <div className="home-hero-t">你的本地 AI 工作台</div>
      <div className="home-hero-s">项目即目录，对话即工作</div>
    </div>
  )
}

// 单个项目卡片：名称 / 路径 / 会话数 / 最后使用时间 / ＋ 新对话。
function ProjectCard(props) {
  const { project: p, onOpenProject, onNewSession } = props
  return (
    <div
      className={`home-card${p.missing ? ' missing' : ''}`}
      onClick={() => onOpenProject && onOpenProject(p)}
      role="button"
      tabIndex={0}
      onKeyDown={(e) => { if (e.key === 'Enter') onOpenProject && onOpenProject(p) }}
      title={p.missing ? `目录不存在：${p.path}` : p.path}
    >
      <span className="home-card-sq">{(p.display_name || '?').slice(0, 2).toLowerCase()}</span>
      <span className="home-card-tx">
        <b>{p.display_name}</b>
        <span className="home-card-path" title={p.path}>{p.path}</span>
        <span className="home-card-meta">
          {p.missing
            ? <><Icon name="warn" size={11} /> 目录不存在</>
            : <>{p.session_count ?? 0} 会话 · {fmtTime(p.last_session_at || p.last_open_at)}</>}
        </span>
      </span>
      <button
        className="z-btn"
        onClick={(e) => { e.stopPropagation(); onNewSession && onNewSession(p) }}
        title={`对 ${p.display_name} 开新对话`}
      >
        <Icon name="plus" size={12} /> 新对话
      </button>
    </div>
  )
}

// 「最近项目」列表：加载态 / 错误 / 空态 / 卡片列表（四选一）。
function ProjectList(props) {
  const { projects, loading, error, onRetry, onOpenProject, onNewSession } = props
  if (loading) {
    return <div className="home-empty">正在加载项目…</div>
  }
  if (error) {
    return (
      <div className="home-err" role="alert">
        项目列表加载失败：{error}
        <button className="z-btn" onClick={() => onRetry && onRetry()}>重试</button>
      </div>
    )
  }
  if (projects.length === 0) {
    return (
      <div className="home-empty">
        还没有项目。点上面「添加项目」把一个目录登记进来，或下面直接输入指令
        （需先添加项目才能建会话）。
      </div>
    )
  }
  return (
    <div className="home-cards">
      {projects.map((p) => (
        <ProjectCard
          key={p.project_id}
          project={p}
          onOpenProject={onOpenProject}
          onNewSession={onNewSession}
        />
      ))}
    </div>
  )
}

// 「最近项目」小节：小节标题 + 「添加项目」按钮 + 项目列表。
function HomeProjects(props) {
  const { projects, loading, error, onRetry, onOpenProject, onNewSession, onAdd } = props
  return (
    <>
      <div className="home-sec-h">
        最近项目
        <span className="sp" />
        <button className="z-btn" onClick={onAdd}>
          <Icon name="plus" size={12} /> 添加项目
        </button>
      </div>
      <ProjectList
        projects={projects}
        loading={loading}
        error={error}
        onRetry={onRetry}
        onOpenProject={onOpenProject}
        onNewSession={onNewSession}
      />
    </>
  )
}

// 底部命令条：在最近使用的项目下开新会话并发送（输入文本由本组件自持）。
function HomeCommandBar(props) {
  const { recent, busy, onCommand } = props
  const [text, setText] = useState('')

  function send() {
    const t = text.trim()
    if (!t || !recent) return
    setText('')
    onCommand && onCommand(recent, t)
  }

  return (
    <div className="home-cmd">
      <div className="home-cmd-wrap">
        <input
          type="text"
          className="home-cmd-in"
          value={text}
          placeholder="给 Agent 一条指令…"
          disabled={!recent || busy}
          onChange={(e) => setText(e.target.value)}
          onKeyDown={(e) => { if (e.key === 'Enter') send() }}
        />
        <button className="z-btn primary" onClick={send} disabled={!recent || !text.trim() || busy}>
          <Icon name="send" size={13} /> 发送
        </button>
      </div>
      <p className="home-cmd-note">
        {recent
          ? <>这条消息会在「{recent.display_name}」（最近使用）下开一个新会话。</>
          : '还没有项目 —— 先添加一个项目，命令条才有落点。'}
      </p>
    </div>
  )
}

// 底部的项目选择弹层（新增项目 = 原生目录对话框）。
function HomeProjectPicker(props) {
  const { open, projects, busy, setBusy, onNewSession, onAddProject, onClose } = props
  return (
    <ProjectPickerModal
      open={open}
      projects={projects}
      onPick={(p) => { onClose(); onNewSession && onNewSession(p) }}
      onAdd={async (payload) => {
        setBusy(true)
        try { await onAddProject && onAddProject(payload) } finally { setBusy(false); onClose() }
      }}
      onClose={onClose}
      busy={busy}
    />
  )
}

export default function HomePage({
  projects = [],
  loading = false,
  error = '',
  onRetry,
  onReveal,
  onOpenProject,
  onNewSession,
  onCommand,
  onAddProject,
}) {
  const [pickerOpen, setPickerOpen] = useState(false)
  const [busy, setBusy] = useState(false)
  // 最近使用的一个（传给命令条）
  const recent = projects[0] || null

  return (
    <div className="home" data-page="home">
      <HomeHero />

      <HomeProjects
        projects={projects}
        loading={loading}
        error={error}
        onRetry={onRetry}
        onOpenProject={onOpenProject}
        onNewSession={onNewSession}
        onAdd={() => setPickerOpen(true)}
      />

      <HomeCommandBar
        recent={recent}
        busy={busy}
        onCommand={onCommand}
      />

      <HomeProjectPicker
        open={pickerOpen}
        projects={projects}
        busy={busy}
        setBusy={setBusy}
        onNewSession={onNewSession}
        onAddProject={onAddProject}
        onClose={() => setPickerOpen(false)}
      />
    </div>
  )
}

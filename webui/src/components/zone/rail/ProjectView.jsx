// ProjectView.jsx — 项目详情（设计稿 §5.6「点 Rail 项目名进入」）；带：Overlay（浮层）
// 数据：项目行（display_name / path / session_count / created_at / last_session_at / missing）来自 Rail 已有的 registry 状态（list_projects 直出），**不在前端拼**；会话列表同样来自 Rail。
// 🔴 缺口如实标注，不画点了没反应的按钮：① 日志目录体积无后端命令 ⇒ 显示 —；② 会话行「体积」列无单会话体积数据源 ⇒ 不渲染该列（「立即清扫」按钮已按用户要求移除）。
import { useEffect, useState } from 'react'
import Modal from '../overlays/Modal'
import { Icon, StatusDot } from '../shared/icons'
import { projectStats, purgeDeletedSessions } from '../../../lib/projects'
import { showToast } from '../../../lib/toast'

function fmtTime(ts) {
  if (!ts) return '—'
  const d = new Date(ts)
  if (Number.isNaN(d.getTime())) return '—'
  return d.toLocaleString('zh-CN', { hour12: false, year: 'numeric', month: '2-digit', day: '2-digit', hour: '2-digit', minute: '2-digit' })
}
function fmtBytes(n) {
  const b = Number(n) || 0
  if (b < 1024) return `${b} B`
  if (b < 1024 * 1024) return `${(b / 1024).toFixed(1)} KB`
  return `${(b / 1024 / 1024).toFixed(1)} MB`
}
// 项目详情的本地状态：统计（project_stats）与「清理残留数据」。
function useProjectViewState(open, pid) {
  const [stats, setStats] = useState(null)
  const [statErr, setStatErr] = useState('')
  // 「清理残留数据」：一键直执行（不确认 —— 用户 2026-10-17 要求）。
  const [purging, setPurging] = useState(false)
  const [purgeResult, setPurgeResult] = useState(null)
  useEffect(() => {
    if (!open || !pid) return undefined
    let alive = true
    setStats(null)
    setStatErr('')
    projectStats({ projectId: pid })
      .then((res) => { if (alive) setStats(res || null) })
      .catch((e) => { if (alive) setStatErr(String((e && e.message) || e)) })
    return () => { alive = false }
  }, [open, pid])
  // 清理残留数据：硬删软删会话（is_delete=1）的 messagelist/roundlist/toolcalls/oplogs/subagentlist
  // 行 **以及 conversationlist 会话行本身**（后端单事务、子表先删行最后删）。
  // is_delete=0 的正常会话一行不动。pid=0 时后端按 inbox 库处理。
  async function purge() {
    setPurging(true)
    setPurgeResult(null)
    try {
      const r = await purgeDeletedSessions({ projectId: pid })
      setPurgeResult(r)
      showToast(`清理完成：${r.total ?? 0} 行（会话 ${r.conversationlist ?? 0} · 消息 ${r.messagelist ?? 0} · 轮次 ${r.roundlist ?? 0} · 工具 ${r.toolcalls ?? 0}）`)
    } catch (e) {
      showToast(`清理失败：${(e && e.message) || e}`)
    } finally {
      setPurging(false)
    }
  }
  return { stats, statErr, purging, purgeResult, purge }
}

// 概览行（路径 / 会话数 / 创建时间 / 磁盘占用 / 数据库）。
function ProjectMetaList(props) {
  const { project, sessions, running, queued, bytes, dbPath, onReveal, pid } = props
  return (
      <ul className="pv-meta">
        <li><label>路径</label><span className="pv-path" title={project.path}>{project.path || '—'}</span>
          <button className="z-btn" onClick={() => onReveal && onReveal(pid)}>
            <Icon name="external" size={12} /> 在资源管理器打开
          </button>
        </li>
        <li><label>会话</label><span>{project.session_count ?? sessions.length} 个（运行 {running} · 排队 {queued}）</span>
          <span className="pv-gap" title="最后更新取 registry.last_session_at">最后更新 {fmtTime(project.last_session_at)}</span>
        </li>
        <li><label>创建</label><span>{fmtTime(project.created_at)}</span>
          <span className="pv-gap" title="project_stats 只统计项目库（project.db）字节；日志目录体积无后端命令">磁盘占用 项目库 {bytes != null ? fmtBytes(bytes) : '—'} · 日志 —（缺口）</span>
        </li>
        <li><label>数据库</label><span className="pv-path" title={dbPath}>{dbPath || '—'}</span></li>
      </ul>
  )
}

// 动作区（清理残留数据 / 新会话 / 删除项目）。
function ProjectActionBar(props) {
  const { pid, purging, purgeResult, onNewSession, onDelete, onPurge } = props
  return (
      <div className="pv-acts">
        {/* 清理残留数据：一键直执行（用户 2026-10-17 明确「不需要确认」）——
            硬删软删会话（is_delete=1）的 messagelist/roundlist/toolcalls/oplogs/subagentlist
            行 **以及 conversationlist 会话行本身**（后端单事务、子表先删行最后删）。
            is_delete=0 的正常会话一行不动。pid=0 时后端按 inbox 库处理。 */}
        <button
          className="z-btn"
          disabled={purging}
          title="硬删已删除会话（is_delete=1）的会话行与消息/轮次/工具/日志/子Agent行；正常会话不受影响"
          onClick={onPurge}
        >
          {purging ? '清理中…' : '清理残留数据'}
        </button>
        {purgeResult ? (
          <span className="sweep-ok">
            已清理 {purgeResult.total ?? 0} 行（会话 {purgeResult.conversationlist ?? 0} · 消息 {purgeResult.messagelist ?? 0} · 轮次 {purgeResult.roundlist ?? 0} · 工具 {purgeResult.toolcalls ?? 0} · 日志 {purgeResult.oplogs ?? 0} · 子Agent {purgeResult.subagentlist ?? 0}）
          </span>
        ) : null}
        <span className="sp" />
        <button className="z-btn" onClick={() => onNewSession && onNewSession(pid)}>
          <Icon name="plus" size={12} /> 新会话
        </button>
        <button className="z-btn danger" onClick={() => onDelete && onDelete(pid)}>
          <Icon name="trash" size={12} /> 删除项目
        </button>
      </div>
  )
}

// 会话表：自增 ID · 标题 · 轮次 · 最后更新 · 状态
function ProjectSessionTable(props) {
  const { sessions, onOpenSession } = props
  return (
    <>
      <div className="pv-sess-h">会话<span className="pv-n">{sessions.length}</span></div>
      <div className="pv-sess">
        <div className="pv-row head">
          <span>ID</span><span>标题</span><span>轮次</span><span>最后更新</span><span>状态</span>
        </div>
        {sessions.length === 0 ? (
          <div className="pv-empty">该项目下还没有会话</div>
        ) : (
          sessions.map((s) => (
            <div
              key={s.conversation_id}
              className="pv-row"
              role="button"
              tabIndex={0}
              onClick={() => onOpenSession && onOpenSession(s)}
              onKeyDown={(e) => { if (e.key === 'Enter') onOpenSession && onOpenSession(s) }}
              title={`打开会话：${s.title || s.conversation_id}`}
            >
              <span className="pv-id" title={s.session_id}>{s.session_id ?? '—'}</span>
              <span className="pv-ttl">{s.title || '未命名会话'}</span>
              <span>{s.round_count ?? 0}</span>
              <span>{fmtTime(s.updated_at)}</span>
              <span><StatusDot session={s} /></span>
            </div>
          ))
        )}
      </div>
    </>
  )
}
export default function ProjectView({ open, project, sessions = [], onClose, onReveal, onDelete, onOpenSession, onNewSession }) {
  const pid = project?.project_id
  const st = useProjectViewState(open, pid)
  if (!project) return null
  const running = sessions.filter((s) => s.runtime_state === 'running').length
  const queued = sessions.filter((s) => s.runtime_state === 'queued').length
  const bytes = st.stats?.bytes
  const dbPath = st.stats?.dbPath || ''
  return (
    <Modal
      open={open}
      title={`项目：${project.display_name || ''}`}
      subtitle={project.path}
      onClose={onClose}
      width={620}
      footer={<button className="z-btn" onClick={onClose}>关闭</button>}
    >
      <ProjectMetaList
        project={project}
        sessions={sessions}
        running={running}
        queued={queued}
        bytes={bytes}
        dbPath={dbPath}
        onReveal={onReveal}
        pid={pid}
      />
      {st.statErr ? <p className="pv-err">统计读取失败：{st.statErr}</p> : null}
      <ProjectActionBar
        pid={pid}
        purging={st.purging}
        purgeResult={st.purgeResult}
        onPurge={st.purge}
        onNewSession={onNewSession}
        onDelete={onDelete}
      />
      <ProjectSessionTable sessions={sessions} onOpenSession={onOpenSession} />
    </Modal>
  )
}
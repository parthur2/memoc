// TabBar.jsx — Z2 TabBar（高 var(--crumb-h) = 38px）
// 类名取设计稿 .ae-tabs / .tab / .tab .num / .ae-tabs .sp 段；两页与设计稿同序同名：对话 / 日志（角标 = 进程内收集的日志条数）。
// ★ 右侧「Agent 工具栏」：主 Agent（红）+ 子 Agent（蓝）方框；点谁，对话区就显示谁的对话记录。
import { Icon } from '../shared/icons'
import AgentToolBar from './AgentToolBar'

const TABS = [
  { key: 'chat', label: '对话' },
  { key: 'log', label: '日志', count: 'logs' },
]

export default function TabBar({ page, onPage, counts, compact, subAgents, selAgent, onSelectAgent }) {
  return (
    <div className="ae-tabs" role="tablist" aria-label="Z2 TabBar">
      {TABS.map((t) => (
        <button
          key={t.key}
          role="tab"
          aria-selected={page === t.key}
          className={`tab${page === t.key ? ' on' : ''}`}
          onClick={() => onPage(t.key)}
        >
          {t.label}
          {t.count ? <span className="num">{counts[t.count] ?? 0}</span> : null}
        </button>
      ))}
      {compact ? (
        <div className="cmpt-note">
          <Icon name="warn" size={12} />
          Compact：Z3R 已并入「日志」页，Z0/Z7 收起
        </div>
      ) : null}
      <span className="sp" />
      {/* ★ Agent 工具栏：只在「对话」页显示（日志页有自己的一套方框区）。 */}
      {page === 'chat' ? (
        <AgentToolBar subAgents={subAgents} selAgent={selAgent} onSelect={onSelectAgent} />
      ) : null}
    </div>
  )
}

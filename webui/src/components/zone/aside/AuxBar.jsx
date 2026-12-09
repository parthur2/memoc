// AuxBar.jsx —— 辅助区顶部的 34px 工具栏（已打开的页签 + 「在资源管理器中打开」）
// 🔴 2026-11-01：页签条只画**已打开**的页签（默认只有「任务步骤」），每颗页签带关闭按钮；
//    其余页签从 Z7 图标轨道的启动器点开。末位按钮只在「项目浏览」页签下可用。
import { Icon } from '../shared/icons'
import { AUX_TAB_META } from '../../../lib/auxTools'

// 工具栏上的单个页签（图标 + 标题 + 徽标 + 关闭按钮）。
// 关闭按钮是**独立**的 button（不能塞进页签 button 里：嵌套可点元素 + 点 × 会顺带切页签）。
function AuxTab({ tab, active, title, icon, label, badgeClass, badge, onClick, onClose }) {
  return (
    <span className={`aux-tab${active ? ' on' : ''}`} data-aux={tab}>
      <button className="aux-tab-m" type="button" title={title} aria-pressed={active} onClick={onClick}>
        <Icon name={icon} />
        {label}
        {badge != null && <span className={badgeClass}>{badge}</span>}
      </button>
      <button
        className="aux-tab-x"
        type="button"
        title={`关闭「${label}」`}
        aria-label={`关闭 ${label}`}
        onClick={onClose}
      >
        <Icon name="x" size={9} />
      </button>
    </span>
  )
}

// 末位按钮：在资源管理器里打开项目目录（只在「项目浏览」页签下可用）。
function RevealProjectButton({ tool, projectId, onRevealProject }) {
  return (
    <button
      className="mini"
      type="button"
      title={tool === 'browser' && projectId ? '在资源管理器中打开项目目录' : (tool === 'browser' ? '未选择项目' : '切到项目浏览后可用')}
      aria-label="在资源管理器中打开"
      disabled={tool !== 'browser' || !projectId || !onRevealProject}
      onClick={() => tool === 'browser' && onRevealProject && onRevealProject()}
    >
      <Icon name="external" />
    </button>
  )
}

// 已打开的页签（tabs 里没有的页签不画 ⇒ 默认只显示「任务步骤」）。
function AuxTabs({ tabs, tool, onToolChange, badges, onTabClose }) {
  return (
    <>
      {tabs.map((t) => {
        const meta = AUX_TAB_META[t]
        if (!meta) return null
        return (
          <AuxTab
            key={t}
            tab={t}
            active={tool === t}
            title={meta.title}
            icon={meta.icon}
            label={meta.label}
            badgeClass={t === 'alert' ? 'bdg w' : 'bdg'}
            badge={badges[t]}
            onClick={() => onToolChange(t)}
            onClose={() => onTabClose(t)}
          />
        )
      })}
    </>
  )
}

export default function AuxBar({ tool, onToolChange, tabs, onTabClose, projectId, onRevealProject, feed, alerts, downloadActive }) {
  const badges = {
    feed: (feed && feed.length) || 0,
    alert: (alerts && alerts.length) || 0,
    download: downloadActive || 0,
  }
  return (
    <div className="aux-bar">
      <span className="aux-bar-h">工具</span>
      <AuxTabs tabs={tabs} tool={tool} onToolChange={onToolChange} badges={badges} onTabClose={onTabClose} />
      <span className="sp" />
      <RevealProjectButton
        tool={tool}
        projectId={projectId}
        onRevealProject={onRevealProject}
      />
    </div>
  )
}

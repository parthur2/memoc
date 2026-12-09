// TraceBar.jsx — Z4 TraceBar（高 26px，在 Z5 Composer 之上）
// 类名取设计稿 .trace / .rd / .sep / .ok / .w / .sp / .tg 段；定位 = 时间线（按轮次先后、可点），ToolFeed = 清单（按类别分组、独立滚动）。
// 数据真源 = ui_event.h 的 tool 事件序列（runmodel.js 的 trace[]，只存已完成的工具步骤）；失败步骤的失败原因放在 ✗ 后面（来自 tool 事件的 out，截断）。
import { fmtMs, truncate } from '../../../lib/logclassify'

export default function TraceBar({ round, trace, collapsed, onToggle }) {
  const last = trace.length ? trace[trace.length - 1] : null
  return (
    <div className="trace" aria-label="Z4 TraceBar">
      <span className="rd">r{round || 0}</span>
      <span className="sep">│</span>
      {collapsed ? (
        // 折叠态：只报「跑了几步 / 几步失败」
        <span>
          {trace.length} 步
          {trace.some((t) => !t.ok) ? ` · ${trace.filter((t) => !t.ok).length} 失败` : ''}
        </span>
      ) : trace.length === 0 ? (
        <span>本轮还没有工具调用</span>
      ) : (
        trace.map((t, i) => (
          <span key={t.key}>
            {i > 0 ? <span className="sep">→</span> : null}{' '}
            {t.name}{' '}
            {t.ok ? <span className="ok">✓</span> : <span className="w">✗</span>}
            {t.ms ? ` ${fmtMs(t.ms)}` : ''}
            {!t.ok && t.out ? ` ${truncate(t.out, 40)}` : ''}
          </span>
        ))
      )}
      <span className="sp" />
      {last && !last.ok ? <span className="w">{last.name} 失败</span> : null}
      <span className="tg" onClick={onToggle} role="button" tabIndex={0} onKeyDown={(e) => e.key === 'Enter' && onToggle()}>
        {collapsed ? '⌃ 展开' : '⌄ 收起'}
      </span>
    </div>
  )
}

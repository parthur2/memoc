// AgentToolBar.jsx —— 对话页右上角的「Agent 工具栏」：主 Agent（红）+ 子 Agent（蓝）方框。
// 点方框 ⇒ 切换对话区当前显示哪个 Agent 的对话记录（见 Conv.jsx 的 selAgent）。
// 数据：subAgents = 当前最新一轮的子 Agent 字典（App.jsx 已过滤掉已结束的旧轮）。
import { useMemo } from 'react'
import AgentBoxIcon from './AgentBoxIcon'
import { isRunningAgent } from '../../../lib/subAgents'

// 圈号 ①…⑳（与日志页 lib/logBoxes.js 的 circledNo 同口径）。
const CIRCLED = ['①', '②', '③', '④', '⑤', '⑥', '⑦', '⑧', '⑨', '⑩',
  '⑪', '⑫', '⑬', '⑭', '⑮', '⑯', '⑰', '⑱', '⑲', '⑳']

// 序号 → 圈号（1 起；超出 20 用 (n) 兜底）。
function circledNo(n) {
  const i = Math.floor(Number(n) || 0)
  if (i < 1) return ''
  return i <= CIRCLED.length ? CIRCLED[i - 1] : `(${i})`
}

// 一个方框（主 Agent 或子 Agent）。
function Box({ cls, running, sel, title, onClick, no }) {
  return (
    <button
      className={`agbx ${cls}${running ? ' running' : ''}${sel ? ' sel' : ''}`}
      title={title}
      aria-label={title}
      aria-pressed={!!sel}
      onClick={onClick}
    >
      <AgentBoxIcon running={running} />
      {no ? <span className="agbx-no">{no}</span> : null}
    </button>
  )
}

// 工具栏本体：主 Agent 方框 + 分隔线 + 各子 Agent 方框。
export default function AgentToolBar({ subAgents, selAgent, onSelect }) {
  // 子 Agent 按 subid 升序（与日志页 subAgentsOf 的排序一致 ⇒ 两处编号对齐）。
  const subs = useMemo(() => {
    const map = subAgents && typeof subAgents === 'object' ? subAgents : {}
    return Object.keys(map)
      .map((k) => map[k])
      .filter((sa) => sa && Number(sa.subid))
      .sort((a, b) => (Number(a.subid) || 0) - (Number(b.subid) || 0))
  }, [subAgents])

  if (!subs.length) return null

  const mainSel = !selAgent || selAgent === 'main'
  return (
    <div className="agbar" role="toolbar" aria-label="Agent 列表">
      <Box
        cls="main"
        running={false}
        sel={mainSel}
        title="主 Agent · 点击查看主对话"
        onClick={() => onSelect('main')}
      />
      <span className="agbar-sep" />
      {subs.map((sa, i) => {
        const subid = Number(sa.subid) || 0
        const running = isRunningAgent(sa)
        const name = sa.title || `子 Agent #${subid}`
        const st = String(sa.status || '')
        return (
          <Box
            key={subid}
            cls="sub"
            running={running}
            sel={selAgent === String(subid)}
            no={circledNo(i + 1)}
            title={`${name}${running ? '（运行中）' : (st ? `（${st}）` : '')}`}
            onClick={() => onSelect(String(subid))}
          />
        )
      })}
    </div>
  )
}

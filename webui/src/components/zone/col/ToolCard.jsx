// ToolCard.jsx —— 对话区的工具卡片（取代旧的一行工具摘要 .tsum）；带：Z3L（对话区）
// 样式真源 = doc/mockups/toolcard-showcase.html（按该稿的 .tc-* 语义移植到 memoc 的 CSS 变量体系）；数据 = uipc tool 事件行 + uipc diff 逐行块。
// 交互：hover 变色 / 点卡头切换展开收缩 / 展开体画逐行增删（± 行数在卡头）；🔴 只画真有的数据 —— 没有 diff 不画 diff 块，± 行数无真值（dl=0）就不显示。
import { useState } from 'react'
import { Icon } from '../shared/icons'
import LongText from '../../shared/LongText'
import { toolHeadSummary, fmtCount } from '../../../lib/logclassify'
import { isSchedulerTool, subStatOf } from '../../../lib/subAgents'

// 工具名 → 域（只用于选图标；卡左侧色条统一中性色，不按工具类别分色）。
const DOMAIN_OF = {
  file_read: 'file', file_write: 'file', file_edit: 'file',
  shell: 'process',
  proc_run: 'process', proc_kill: 'process', proc_status: 'process', proc_list: 'process',
  sleep: 'env',
}
const ICON_OF = {
  file: 'file', process: 'terminal', env: 'clock',
}
// 命令类工具（输出是终端文本，头部显示命令本身）。
const SHELL_TOOLS = new Set(['shell', 'proc_run'])

// 输出块的行数与字节数（卡尾那行统计）。
function outStat(text) {
  const s = String(text || '')
  const lines = s ? s.split('\n').length : 0
  const bytes = s.length
  const kb = bytes < 1024 ? `${bytes} B` : `${(bytes / 1024).toFixed(1)} KB`
  return `${lines} 行 · ${kb}`
}

// diff 的一行：' ' 上下文 / '-' 删除 / '+' 新增。
function diffLineCls(k) {
  if (k === '+') return ' tc-diff-line-added'
  if (k === '-') return ' tc-diff-line-removed'
  return ''
}

// ±行数：**从逐行块现算**，不另取一个可能对不上的数字。
function countDiffLines(hunks) {
  let added = 0
  let removed = 0
  for (const h of hunks || []) {
    for (const l of h.lines || []) {
      const k = typeof l.k === 'string' ? (l.k.charAt(0) || ' ') : ' '
      if (k === '+') added += 1
      else if (k === '-') removed += 1
    }
  }
  return { added, removed }
}

// 🔴 逐行块的**行文本字段名 = `text`**（真源 = lib/runmodel.js 的 normHunks 产出）。
//   这里曾读 `l.t` ⇒ 逐行文本永远渲染不出来（气泡里只剩行号），已修。改名前先看 normHunks 的产出字段。
function DiffBlock({ diff }) {
  const stat = countDiffLines(diff.hunks)
  const lines = []
  let idx = 0
  for (const h of diff.hunks || []) {
    for (const l of h.lines || []) {
      const k = typeof l.k === 'string' ? (l.k.charAt(0) || ' ') : ' '
      const no = Number(l.n) || 0
      const oo = Number(l.o) || 0
      const ln = k === '+' ? no : (k === '-' ? oo : (no || oo))
      const prefix = k === '+' ? '+' : (k === '-' ? '-' : ' ')
      lines.push(
        <div key={`d${idx}`} className={`tc-diff-line${diffLineCls(k)}`}>
          <span className="tc-diff-lineno">{ln || ''}</span>
          <span className="tc-diff-prefix">{prefix}</span>
          <span className="tc-diff-text">{l.text || ''}</span>
        </div>,
      )
      idx += 1
    }
  }
  if (!lines.length) return null
  return (
    <div className="tc-diff">
      <div className="tc-diff-head">
        <span className="tc-diff-op">修改</span>
        <span className="tc-diff-name" title={diff.file || ''}>{diff.file || ''}</span>
        <span className="tc-diff-stat">
          <span className="tc-diff-added">+{stat.added}</span>
          <span className="tc-diff-removed">−{stat.removed}</span>
          {diff.truncated ? <span className="tc-diff-size">已截断</span> : null}
        </span>
      </div>
      <div className="tc-diff-body">
        <div className="tc-diff-pre">{lines}</div>
      </div>
    </div>
  )
}
// 工具卡头（点击展开 / 收缩 + 摘要 + ±行数 + 状态徽标）。
// 卡上挂着子 Agent 时额外在耗时左侧挂三枚徽标：轮数 / 合计 token / 输出速度。
function ToolCardHead(props) {
  const { row, open, onToggle, headSummary, hasDelta, domain, subs } = props
  // 🔴 徽标按**数据**算（这张卡上挂着的子 Agent）：spawns_subagent 标志只说「这工具会不会派生」，
  //    不说「这张卡上挂了谁」⇒ 按标志算会把轮数/token 徽标抹掉。
  const stat = subStatOf(subs)
  return (
      <button
        type="button"
        className="tc-head"
        onClick={onToggle}
        aria-expanded={open}
        title={open ? '收起工具卡片' : '展开工具卡片'}
      >
        <span className="tc-head-icon"><Icon name={ICON_OF[domain] || 'terminal'} size={13} /></span>
        <span className="tc-head-name">{row.name}</span>
        <span className="tc-head-summary" title={row.note || ''}>{headSummary}</span>
        {hasDelta ? (
          <span className="tc-delta">
            {row.plus ? <span className="tc-diff-added">+{row.plus.replace('+', '')}</span> : null}
            {row.minus ? <span className="tc-diff-removed">−{row.minus.replace('−', '')}</span> : null}
          </span>
        ) : null}
        {row.running ? <span className="tc-badge tc-badge-running">运行中</span> : null}
        {!row.ok && !row.running ? <span className="tc-badge tc-badge-failed">失败</span> : null}
        {stat.rounds > 0 ? <span className="tc-rounds">(r{stat.rounds})</span> : null}
        {stat.tokens > 0 ? <span className="tc-tokens">{fmtCount(stat.tokens)} tok</span> : null}
        {stat.tps > 0 ? <span className="tc-tps">{stat.tps.toFixed(1)} tok/s</span> : null}
        {row.ms ? <span className="tc-time">{row.ms}</span> : null}
        <span className="tc-head-toggle"><Icon name="chev" size={12} /></span>
      </button>
  )
}

// 「展开全部 / 收起全部」按钮：一次展开全部工具卡（并让子 Agent 即时内容流式显示）。
function ExpandAllToggle({ expandAll, onExpandAll }) {
  return (
    <div className="tc-expandall">
      <button
        type="button"
        className="tc-expandall-btn"
        onClick={() => onExpandAll(!expandAll)}
        title={expandAll ? '收起全部工具卡' : '展开全部工具卡，并流式显示子 Agent 即时内容'}
      >
        {expandAll ? '收起全部' : '展开全部'}
      </button>
    </div>
  )
}

// 工具卡展开体：失败原因 / 子 Agent 对话 / diff / 输出 / 入参。
// 调度工具（agent_invoke / agent_spawn）不显示「入参」与返回 JSON —— 那两段是机器读的
// 协议数据，用户要看的是卡里的子 Agent 对话（hideDetails）。
function ToolCardBody(props) {
  const { row, diff, errText, hasDiff, isShell, out, argsText, subNode, expandAll, onExpandAll, hideDetails, subs } = props
  return (
    <div className="tc-body">
      <div className="tc-body-inner">
        {errText ? (
          <div className="tc-expandable">
            <LongText text={errText} className="tc-text-block tc-err-block" />
          </div>
        ) : null}
        {subNode}
        {hasDiff ? <DiffBlock diff={diff} /> : null}
        {out && !hideDetails ? (
          isShell ? (
            <div className="tc-shell">
              <div className="tc-shell-head">
                <span className="tc-shell-head-icon"><Icon name="terminal" size={13} /></span>
                <span className="tc-shell-cmd" title={row.target || ''}>{row.target || row.name}</span>
              </div>
              <div className="tc-shell-body"><LongText text={out} className="tc-shell-pre" pre /></div>
              <div className="tc-meter"><span className="tc-meter-text">{outStat(out)}</span></div>
            </div>
          ) : (
            <div className="tc-expandable">
              <LongText text={out} className="tc-text-block" />
              <div className="tc-meter"><span className="tc-meter-text">{outStat(out)}</span></div>
            </div>
          )
        ) : null}

        {onExpandAll && (isSchedulerTool(row) || subs.length > 0) ? (
          <ExpandAllToggle expandAll={expandAll} onExpandAll={onExpandAll} />
        ) : null}
      </div>
    </div>
  )
}
// 工具卡的派生视图数据（域 / 输出 / 失败原因 / diff / 入参 / 卡头摘要）。
// 卡头摘要的唯一口径 = lib/logclassify.js::toolHeadSummary。
function deriveCardView(row, diff) {
  // 🔴 失败原因（row.err）：失败的工具常常「没有输出但有原因」，没它展开后只剩空白。
  const errText = row.err || ''
  return {
    domain: DOMAIN_OF[row.name] || 'env',
    isShell: SHELL_TOOLS.has(row.name),
    out: row.out || '',
    errText,
    hasDiff: !!(diff && (diff.hunks || []).length),
    hasDelta: !!(row.plus || row.minus),
    argsText: (row.params || []).join('\n'),
    headSummary: toolHeadSummary(row),
    // 调度工具隐藏「入参 / 返回 JSON」（它们是协议数据，用户要看子 Agent 对话）。
    hideDetails: isSchedulerTool(row),
  }
}

export default function ToolCard({ row, diff, subNode, expandAll, onExpandAll, subs = [] }) {
  const [open, setOpen] = useState(false)
  if (!row) return null
  const view = deriveCardView(row, diff)
  const isOpen = expandAll || open
  const cls = [
    'tc',
    isOpen ? 'tc-open' : '',
    row.running ? 'tc-running' : '',
    row.ok ? '' : 'tc-failed',
  ].filter(Boolean).join(' ')
  return (
    <div className={cls}>
      <ToolCardHead
        row={row}
        open={isOpen}
        onToggle={() => setOpen((s) => !s)}
        headSummary={view.headSummary}
        hasDelta={view.hasDelta}
        domain={view.domain}
        subs={subs}
      />
      {isOpen ? (
        <ToolCardBody
          row={row}
          diff={diff}
          errText={view.errText}
          hasDiff={view.hasDiff}
          isShell={view.isShell}
          out={view.out}
          argsText={view.argsText}
          hideDetails={view.hideDetails}
          subNode={subNode}
          subs={subs}
          expandAll={expandAll}
          onExpandAll={onExpandAll}
        />
      ) : null}
    </div>
  )
}

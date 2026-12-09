// StatusBar.jsx — Z1 StatusBar（高 var(--crumb-h) = 38px）
// 类名取设计稿 .ae-topbar 段；数据真源 = ui_event.h（r / max / exit / ok / ms、content 的 tps）+ 会话行（list_projects 直出：title / agent_name）。
// 🔴 2026-10-22 用户要求：去掉「中断本轮」按钮与 conversationid / projectid 药丸、加「每秒 x token」；中断能力**没去掉**（跑时发送按钮即中断，Esc 也在）。
import { fmtCount, fmtMs } from '../../../lib/logclassify'

// 运行状态点（设计稿 .ae-dot / .running / .failed）
function dotOf(model, busy) {
  if (busy || model.active) return { cls: 'running', label: '运行中' }
  if (model.finished && !model.ok) return { cls: 'failed', label: '失败' }
  return { cls: '', label: '待命' }
}

// progress（ui_event.h::encodeProgress）→ 一行文案。
// 🔴 total==0 表示**不确定进度**：只显示 label，**不许**拿 cur/total 除（分母 0）。
function progressText(p) {
  if (!p) return ''
  const label = p.label || ''
  if (!p.total) return label || '进行中…'
  return `${label ? label + ' ' : ''}${p.cur}/${p.total}`
}

// 模式名（ui_event.h::encodeMode）：空串 = 无模式，按缺省渲染（不显示成 unknown）。目前无发射方，
// 收到才显示 —— 收到前不占位、不谎称有模式。
function modeLabel(mode) {
  const s = String(mode || '').trim()
  return s || ''
}

export default function StatusBar({ session, model, elapsed, busy, agentName }) {
  const dot = dotOf(model, busy)
  const title = model?.meta?.title || session?.title || '未命名会话'
  const prog = model?.progress
  const mode = modeLabel(model?.mode)
  // meta 串：只放有真源的量
  const meta = [
    model.model || '未发起请求',
    `r${model.round || 0}${model.maxRounds ? '/' + model.maxRounds : ''}`,
    `${fmtCount(model.feed.length)} 步`,
    `${fmtCount(model.chars)} 字`,
    // 每秒 token（真源 = content 事件的 tps；>0 才有值 ⇒ 没值就不显示，绝不拿字符数冒充）
    model.tps > 0 ? `${model.tps.toFixed(1)} tok/s` : null,
    // 长任务进度：与 tok/s **各占一格**（一个是任务进度，一个是模型吞吐，不是同一件事）
    prog ? progressText(prog) : null,
    elapsed ? fmtMs(elapsed) : '0 ms',
  ].filter(Boolean)

  return (
    <div className="ae-topbar" aria-label="Z1 StatusBar">
      <span className={`ae-dot ${dot.cls}`.trim()} title={dot.label} aria-label={dot.label} />
      <span className="ae-title" title={title}>{title}</span>
      {mode ? <span className="ae-chip" title="当前模式（mode 事件）">{mode}</span> : null}
      {agentName ? <span className="ae-chip">{agentName}</span> : null}
      <span className="ae-meta" title={meta.join(' · ')}>{meta.join(' · ')}</span>
    </div>
  )
}

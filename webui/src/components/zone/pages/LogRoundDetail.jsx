// LogRoundDetail.jsx —— 日志页下半部：选中某个轮的详情（错误 / 系统提示 / 输入上下文 / 压缩上下文 / 思考 / 正文 / 工具 / 用量）。
// 左侧标签**点击即把右侧内容复制到剪贴板**；标签只有中文，不再显示库列名。
import React from 'react'
import { fmtTokens, parseCompress } from '../../../lib/roundUsage'
import { toolCallsText } from '../../../lib/logDetail'
import { copyText } from '../../../lib/clipboard'

// 压缩标签行的统计摘要：素材占比 → 摘要占比（字节口径，相对压缩前上下文）。
// 没有 compress 段 / 缺数字 ⇒ 只说「压缩上下文」，**不编数**。
function compressStatText(raw) {
  const c = parseCompress(raw)
  if (!c || !c.known) return '压缩上下文'
  const pct = (v) => (v > 0 ? `${v.toFixed(1)}%` : '?')
  return `压缩上下文 ${pct(c.materialPct)} -> ${pct(c.summaryPct)} · 素材 ${fmtTokens(c.materialBytes)}B → 摘要 ${fmtTokens(c.summaryBytes)}B`
}

// 一个明细格：左标签（点一下复制右边的内容）+ 右内容（空则显示「（空）」）。
function Cell({ label, text, bad }) {
  const [copied, setCopied] = React.useState(false)
  const timer = React.useRef(null)
  React.useEffect(() => () => { if (timer.current) clearTimeout(timer.current) }, [])
  const onCopy = async () => {
    const ok = await copyText(text)
    if (!ok) return
    setCopied(true)
    if (timer.current) clearTimeout(timer.current)
    timer.current = setTimeout(() => setCopied(false), 1200)
  }
  const s = text == null ? '' : String(text)
  return (
    <>
      <div
        className={`lgr-k${copied ? ' ok' : ''}`}
        onClick={onCopy}
        onKeyDown={(e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); onCopy() } }}
        role="button"
        tabIndex={0}
        title="点击复制这一格的内容到剪贴板"
      >
        {label}{copied ? ' ✓' : ''}
      </div>
      <div className={`lgr-v${bad ? ' err' : ''}`}>{s || '（空）'}</div>
    </>
  )
}

// 轮次详情区。参数：box = 选中的轮次方框（buildBoxes 的元素）；msgId = 当前消息 id。
export default function LogRoundDetail({ box, msgId }) {
  if (!box) {
    return (
      <div className="lgr">
        <div className="lgr-h">
          <b>轮次详情</b>
          <span className="lgr-kv">点上方方框选一个轮次</span>
        </div>
        <div className="lgr-b rempty">还没有选中轮次</div>
      </div>
    )
  }
  const r = box.raw || {}
  const tools = Array.isArray(r.tools) ? r.tools : []
  const toolText = toolCallsText(tools)
  const owner = box.owner === 'agent' ? `子 Agent #${box.subid}` : '主会话'
  return (
    <div className="lgr">
      <div className="lgr-h">
        <b>轮次详情 · {box.no}</b>
        <span className="lgr-kv">{owner} · 第 {box.roundNo} 轮</span>
        <span className="lgr-kv">
          msg_id={msgId || 0} · subid={box.subid} · usage_tokens={fmtTokens(box.tokens)}
        </span>
      </div>
      <div className="lgr-b">
        <div className="lgr-grid">
          {box.kind === 'compress' ? <Cell label="压缩统计" text={compressStatText(r.usage)} /> : null}
          <Cell label="错误" text={r.error} bad={!!r.error} />
          <Cell label="系统提示" text={r.systemmsg} />
          <Cell label="输入上下文" text={r.usermsg} />
          <Cell label="压缩上下文" text={r.compressed_ctx} />
          <Cell label="思考" text={r.think} />
          <Cell label="正文" text={r.content} />
          <Cell label="工具" text={toolText} />
          <Cell label="用量" text={r.usage} />
        </div>
      </div>
    </div>
  )
}

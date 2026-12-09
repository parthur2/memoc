// RoundCtx.jsx —— 轮次徽标（r*）旁的「本轮上下文占用」chip + 悬浮明细表。
//
// 数据源：轮块的 usage（roundlist.usage 的 JSON 原文）
import { useMemo, useRef, useState } from 'react'
import { parseUsage, contextUsage, ctxBadgeText, usageRows } from '../../../lib/roundUsage'

const POP_W = 320        // 面板宽（与样式 .ctx-pop 的 width 一致）
const POP_H = 400        // 面板实际高度约 400px（决定放上方还是下方；略大于实际 ⇒ 判断偏保守，不会溢出视口下缘）
// 悬浮面板的锚点计算：优先放在徽标下方；下方放不下翻到上方；两侧都放不下就贴视口顶部。
function useCtxAnchor(chipRef) {
  const [anchor, setAnchor] = useState(null)
  // 悬浮：优先放在徽标下方；下方放不下翻到上方；两侧都放不下就贴视口顶部（面板内部滚动）。
  const open = () => {
    const el = chipRef.current
    if (!el) return
    const r = el.getBoundingClientRect()
    const left = Math.max(8, Math.min(r.left, window.innerWidth - POP_W - 8))
    if (r.bottom + 8 + POP_H <= window.innerHeight) {
      setAnchor({ left, top: r.bottom + 8, below: true })
    } else if (r.top - 8 - POP_H >= 0) {
      setAnchor({ left, top: r.top - 8, below: false })
    } else {
      setAnchor({ left, top: 8, below: true })
    }
  }
  const close = () => setAnchor(null)
  return { anchor, open, close }
}

// 把明细行按 group 归并（保持原顺序）。
function groupUsageRows(rows) {
  const groups = []
  for (const r of rows) {
    let g = groups.find((x) => x.name === r.group)
    if (!g) { g = { name: r.group, rows: [] }; groups.push(g) }
    g.rows.push(r)
  }
  return groups
}

// 悬浮明细面板（fixed 定位：对话区 .scroll 是 overflow-y:auto ⇒ 绝对定位会被滚动容器裁掉）。
function CtxPopover(props) {
  const { anchor, round, groups } = props
  return (
        <span
          className="ctx-pop"
          style={{ left: `${anchor.left}px`, top: `${anchor.top}px`, transform: anchor.below ? 'none' : 'translateY(-100%)' }}
          role="tooltip"
        >
          <span className="ctx-pop-h">第 {round} 轮 · 上下文占用</span>
          {groups.map((g) => (
            <span className="ctx-pop-g" key={g.name}>
              <span className="ctx-pop-gt">{g.name}</span>
              {g.rows.map((r) => (
                <span className="ctx-pop-r" key={`${g.name}-${r.label}`}>
                  <span className="ctx-pop-l">
                    {r.label}
                    {r.sub ? <span className="ctx-pop-s">{r.sub}</span> : null}
                  </span>
                  <span className="ctx-pop-v">{r.value}</span>
                  {r.pct ? <span className="ctx-pop-p">{r.pct}</span> : null}
                </span>
              ))}
            </span>
          ))}
          <span className="ctx-pop-f">上限 = 模型配置（models.context_window）· 数据源 roundlist.usage</span>
        </span>
  )
}
export default function RoundCtx({ usage, round }) {
  const u = useMemo(() => parseUsage(usage), [usage])
  const chipRef = useRef(null)
  const { anchor, open, close } = useCtxAnchor(chipRef)
  const c = contextUsage(u)
  const text = ctxBadgeText(u)
  const groups = groupUsageRows(useMemo(() => usageRows(u), [u]))
  return (
    <span
      className="rblk-ctx-wrap"
      data-open={anchor ? '1' : undefined}
      ref={chipRef}
      onMouseEnter={open}
      onMouseLeave={close}
      title="本轮上下文占用（鼠标移上去看明细）"
    >
      <span className="rblk-no">r{round}</span>
      {text ? (
        <span className="rblk-ctx">
          <span className="rblk-ctx-t">{text}</span>
          <span className="rblk-ctx-bar">
            <i style={{ width: `${Math.min(100, (c.ratio || 0) * 100).toFixed(2)}%` }} />
          </span>
        </span>
      ) : null}
      {anchor ? <CtxPopover anchor={anchor} round={round} groups={groups} /> : null}
    </span>
  )
}

//   · 历史轮：load_session_history 回包 rounds[].usage；
//   · 实时轮：uipc round 事件（phase=end）带的 usage 字段。
//
// 占比口径：实际占用 actual.context ÷ 模型上下文上限 limits.context。
//   limits.context = **模型配置**（models.context_window）的快照，后端写 usage 时取的；
//   0 = 模型库没填 = 未知 ⇒ 只显示实际占用、占比显示「—」，**不编默认上限**。
//
// 悬浮面板用 fixed 定位：对话区 .scroll 是 overflow-y:auto ⇒ 绝对定位会被滚动容器裁掉。
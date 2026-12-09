// ToolFeed.jsx — Z3R1 ToolFeed
// 🔴 v1.34.2：① 按 round 分组、round 升序（旧版按工具类别分组 ⇒ 看不出「这一轮做了什么」）；② 组件复用对话区 ToolCard（zone/col/ToolCard.jsx）；③ 头部文案不再写「本轮」（数据是全会话累计）。
// 数据源：feed = runmodel.feed（实时 tool 事件 + 历史 toolcalls 回灌的行模型）；diffs = runmodel.stepDiffs（按「轮次-步号」索引的逐行块）。
import { Icon } from '../shared/icons'
import { groupCardsByRound } from '../../../lib/roundBlocks'
import ToolCard from '../col/ToolCard'

// 轮次分组 → [{ round, rows }]，轮号升序；轮号无效（0）的排在最后（兜底组）。
function groupByRound(feed) {
  const map = groupCardsByRound(feed)
  const rounds = [...map.keys()].sort((a, b) => {
    if (a === 0) return 1
    if (b === 0) return -1
    return a - b
  })
  return rounds.map((r) => ({ round: r, rows: map.get(r) || [] }))
}

export default function ToolFeed({ feed, count, diffs }) {
  const groups = groupByRound(feed || [])
  return (
    <div className="rpart" aria-label="Z3R1 ToolFeed">
      <div className="rpart-h">
        工具调用 <span className="b">{count}</span>
        <span className="sp" />
        <span style={{ fontWeight: 400, fontFamily: 'var(--mono)', fontSize: 10.5 }}>按轮次 · 点击展开</span>
      </div>
      <div className="rpart-b">
        {groups.length === 0 ? (
          <div className="rempty">
            <div className="ic"><Icon name="list" size={14} /></div>
            还没有工具调用
          </div>
        ) : (
          groups.map((g) => (
            <div key={`r${g.round}`}>
              <div className="rg">{g.round > 0 ? `第 ${g.round} 轮` : '未标轮次'}</div>
              {g.rows.map((r) => (
                <ToolCard
                  key={r.key}
                  row={r}
                  diff={diffs ? diffs[`${r.round}-${r.step}`] : null}
                />
              ))}
            </div>
          ))
        )}
      </div>
    </div>
  )
}

// LogMsgBoxes.jsx —— 日志页「方块区」：第一排（主方块 + 子 Agent 方块）/ 第二排（当前实体的轮次方块）。
// 数据 = lib/logBoxes.js 归一后的方框模型（归属 / token 合计 / 告警已由后端算好）；本组件只渲染。
// 视觉照 GitHub 贡献热力图：15×15 圆角小方块 + 深浅填充 = token 占用；第一排点谁，第二排就换成谁的轮次块。
import React from 'react'
import { boxTip } from '../../../lib/logBoxes'

// 方块是不是当前选中的**轮次**（只有第二轮的方块有选中态；第一排是「实体」，用 act 标当前展开的那个）。
// 🔴 压缩标签行（kind='compress'）也是第二轮的方块 ⇒ 同样可被选中。
function isSel(box, selKey) {
  if (!selKey) return false
  if (box.kind === 'round' || box.kind === 'compress') return selKey === box.key
  return false
}

// 一个方块：15px 圆角方块（告警时右上角挂红点）。全区域只留方块，文字一律进 hover 提示。
function Box({ box, selKey, onSelect, act }) {
  const cls = `lgb-bx ${box.kind} lv${box.level}${isSel(box, selKey) ? ' sel' : ''}${act ? ' act' : ''}${box.alert ? ' alert' : ''}`
  return (
    <div className="lgb-cell">
      <div
        className={cls}
        onClick={() => onSelect(box)}
        role="button"
        tabIndex={0}
        title={boxTip(box)}
        onKeyDown={(e) => {
          if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); onSelect(box) }
        }}
      />
      {box.alert ? <span className="lgb-dot" /> : null}
    </div>
  )
}

// 方块区整体：上半两排。第一排 = 实体（主 / 子 Agent）；第二排 = 当前实体的轮次方块（默认主方块那一组）。
// 参数：boxes = buildBoxes 的结果；selKey = 当前选中的轮次 key；onSelect = 点方块的回调；
//       onlyAlert = 只看告警（过滤掉没有告警的方块）；activeKey = 当前展开的实体（'main' 或子 Agent 的 key）。
export default function LogMsgBoxes({ boxes, selKey, onSelect, onlyAlert, activeKey }) {
  if (!boxes) return null
  const { message, agents, rounds } = boxes
  const keep = (b) => !onlyAlert || b.alert
  const active = activeKey === 'main' ? null : agents.find((a) => a.key === activeKey)
  const activeRounds = (active ? active.rounds : rounds).filter(keep)
  return (
    <div className="lgb">
      <div className="lgb-row">
        <div className="lgb-in">
          <Box box={message} selKey={selKey} onSelect={onSelect} act={activeKey === 'main'} />
          {agents.map((a) => (
            <Box key={a.key} box={a} selKey={selKey} onSelect={onSelect} act={activeKey === a.key} />
          ))}
        </div>
      </div>
      <div className="lgb-row">
        <div className="lgb-in">
          {activeRounds.map((r) => (
            <Box key={r.key} box={r} selKey={selKey} onSelect={onSelect} />
          ))}
        </div>
      </div>
    </div>
  )
}

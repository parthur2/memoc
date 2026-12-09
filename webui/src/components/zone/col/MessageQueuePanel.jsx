// webui/src/components/zone/col/MessageQueuePanel.jsx —— 会话级用户消息队列面板（挂在 composer 上方）。
// 只列「还没发出去」的待发项；已发生的、正在发生的不在列表里（不可删）。
// 每项四个动作：编辑（回填输入框，发送时覆盖原项）/ 插入（等当前轮结束后作为信息补充并入下一轮）/ 停止&插入（打断当前轮并用这一条跑一轮）/ 删除。
import { Icon } from '../shared/icons'

// 显示层截断长度（完整内容进 title，鼠标悬停可见全文）。
const MAX_TEXT = 120

// 队列项文本 → 显示用短文本（过长截断 + 省略号）。
function clipText(s) {
  const t = String(s == null ? '' : s)
  if (t.length <= MAX_TEXT) return t
  return `${t.slice(0, MAX_TEXT)}…`
}

export default function MessageQueuePanel({
  rows = [], editId = 0,
  onEdit, onInsert, onStopInsert, onDelete,
}) {
  // 没有待发项 ⇒ 整个面板不渲染（不占位）。
  if (!rows.length) return null
  return (
    <div className="mqueue" aria-label="待发消息队列">
      <div className="mqueue-h">
        <Icon name="list" size={12} />
        <span className="mqueue-ht">待发队列（{rows.length}）</span>
        <span className="mqueue-hint">按顺序逐条发送</span>
      </div>
      {rows.map((r, i) => (
        <div key={r.id} className={`mqueue-item${r.msgflag === 1 ? ' ins' : ''}`}>
          <span className="mqueue-no">{i + 1}</span>
          <span className="mqueue-t" title={r.message}>{clipText(r.message)}</span>
          {r.msgflag === 1 ? <span className="mqueue-badge">插入</span> : null}
          {editId === r.id ? <span className="mqueue-badge edit">编辑中</span> : null}
          <span className="mqueue-ops">
            <button className="mq-op" title="把这条的文本回填到输入框；改完发送会覆盖这一条" onClick={() => onEdit(r)}>编辑</button>
            <button className="mq-op" title="插入模式：等当前轮结束后，作为信息补充并入下一轮上下文" onClick={() => onInsert(r)}>插入</button>
            <button className="mq-op" title="打断当前轮，并用这一条作为新一轮的用户消息" onClick={() => onStopInsert(r)}>停止&amp;插入</button>
            <button className="mq-op danger" title="删掉这条待发消息" onClick={() => onDelete(r)}>删除</button>
          </span>
        </div>
      ))}
    </div>
  )
}

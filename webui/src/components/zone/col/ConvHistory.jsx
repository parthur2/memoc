// ConvHistory.jsx —— 对话区左缘的「对话历史」索引条（常驻 25px，横向刻度）
// 形态：一条**无边框、无特殊背景色**的常驻 25px 竖条；条内是**横杠刻度**（不是文字标签），每条**用户发送**的消息一根（用户要求：只要用户发送的信息）。
// 横杠默认 18px 宽、hover 平滑渐变到 25px、紧邻的上下两条 = 22px、当前所在那条深色加粗；命中区是 25×14 的透明按钮（横杠由 ::before 画）。
import { useEffect, useMemo, useRef } from 'react'
import { textOf } from '../../../lib/chunkText'

export default function ConvHistory({ messages = [], activeKey = '', onJump }) {
  // 只列**用户发送**的消息（用户要求：只要用户发的信息，不要 LLM 的信息）。
  const items = useMemo(
    () => messages.filter((m) => m.role === 'user' && textOf(m.content).trim()),
    [messages])
  const listRef = useRef(null)

  // 当前所在的那条要留在条的可见范围内（条内可滚时）—— 只改条自己的 scrollTop，
  // 绝不碰对话区的滚动。
  useEffect(() => {
    const h = listRef.current
    if (!h || !activeKey) return
    if (h.scrollHeight <= h.clientHeight) return
    const el = h.querySelector(`[data-hist-key="${activeKey}"]`)
    if (!el) return
    const top = el.offsetTop - (h.clientHeight - el.offsetHeight) / 2
    h.scrollTo({ top: Math.max(0, top), behavior: 'smooth' })
  }, [activeKey, items.length])

  if (!items.length) return null
  return (
    <div className="conv-hist" aria-label="对话历史" ref={listRef}>
      {items.map((m) => {
        const text = textOf(m.content).replace(/\s+/g, ' ').trim()
        return (
          <button
            key={m.id}
            type="button"
            data-hist-key={m.id}
            className={`conv-hist-item${m.id === activeKey ? ' on' : ''}`}
            title={text.slice(0, 120)}
            aria-label={text.slice(0, 60)}
            onClick={() => onJump && onJump(m.id)}
          />
        )
      })}
    </div>
  )
}

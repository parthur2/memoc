// shared/LongText.jsx —— 超长文本**按页展开**：默认只渲染第一页（全文不进 DOM），点开才一页页加。
// 背景：4.5 小时长会话把渲染进程撑到 2.8GB —— 「点一下展开全文」= 一次性把几十万字符灌进 DOM
//   ⇒ 渲染进程当场被 V8 打死 ⇒ 展开改成「一页一页加」（每页 8KB，用户要多少给多少）。
import { useEffect, useRef, useState } from 'react'
import { useMemGuard } from '../../lib/memGuard'

// 每页字符数（默认 8KB）。
export const PAGE_SIZE = 8192

// 长文本块：text 超过 page 时按页展开（每页 page 字符）。
//   text —— 全文；page —— 每页字符数；anchor='tail' 时窗口贴着末尾（流式输出中只看最新一段）。
export default function LongText({
  text, page = PAGE_SIZE, pre = false, className = '', btnClass = 'lt-more', anchor = 'head',
}) {
  const [pages, setPages] = useState(1)
  const prevRef = useRef('')
  const { high } = useMemGuard()
  const s = typeof text === 'string' ? text : ''
  // 渲染进程内存高水位 ⇒ 收回第一页（展开的全文是内存大头 ⇒ 先收掉它）。
  useEffect(() => {
    if (high) setPages(1)
  }, [high])
  // 内容被**换掉**（切会话/换消息，不是流式变长）⇒ 收回第一页，别沿用上一段的展开档位。
  if (!s.startsWith(prevRef.current) && pages !== 1) setPages(1)
  prevRef.current = s
  const Tag = pre ? 'pre' : 'div'
  if (!s) return null
  if (s.length <= page) return <Tag className={className}>{s}</Tag>
  const span = Math.min(s.length, pages * page)
  const from = anchor === 'tail' ? s.length - span : 0
  const all = span >= s.length
  return (
    <>
      <Tag className={className}>{s.slice(from, from + span)}</Tag>
      <div className="lt-actions">
        {all ? null : (
          <button type="button" className={btnClass} onClick={() => setPages((v) => v + 1)}>
            再显示 {page} 字符（共 {s.length}）
          </button>
        )}
        {all ? null : (
          <button type="button" className={btnClass} onClick={() => setPages(Math.ceil(s.length / page))}>
            全部展开（共 {s.length} 字符）
          </button>
        )}
        {pages > 1 ? (
          <button type="button" className={btnClass} onClick={() => setPages(1)}>收起</button>
        ) : null}
      </div>
    </>
  )
}

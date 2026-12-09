import { useEffect, useRef, useState } from 'react'
import { reply } from '../lib/chatAgent'

let idSeq = 0
const now = () => new Date().toLocaleTimeString('zh-CN', { hour12: false })

export default function ChatView() {
  const [messages, setMessages] = useState([{
    id: ++idSeq,
    role: 'assistant',
    content: '你好，我是聊天框架。输入 /help 查看可用命令。',
    time: now(),
  }])
  const [input, setInput] = useState('')
  const [typing, setTyping] = useState(false)
  const listRef = useRef(null)

  useEffect(() => {
    const el = listRef.current
    if (el) el.scrollTop = el.scrollHeight
  }, [messages, typing])

  async function send() {
    const text = input.trim()
    if (!text || typing) return
    setMessages((m) => [...m, { id: ++idSeq, role: 'user', content: text, time: now() }])
    setInput('')
    setTyping(true)
    const ans = await reply(text)
    setTyping(false)
    setMessages((m) => [...m, { id: ++idSeq, role: 'assistant', content: ans, time: now() }])
  }

  function onKeyDown(e) {
    if (e.key === 'Enter' && !e.shiftKey) { e.preventDefault(); send() }
  }

  return (
    <div className="chat flex flex-col h-full">
      <header className="px-6 py-4 border-b border-white/10">
        <h1 className="text-lg font-semibold text-white">聊天</h1>
        <p className="text-xs text-slate-400">React + Tailwind + SCSS 聊天框架 · /exec 可经 cppBridge 执行脚本</p>
      </header>

      <div ref={listRef} className="flex-1 overflow-y-auto px-6 py-4 space-y-4">
        {messages.map((m) => (
          <div key={m.id} className={`msg ${m.role}`}>
            <div className="msg-meta">{m.role === 'user' ? '你' : '助手'} · {m.time}</div>
            <div className="msg-bubble">{m.content}</div>
          </div>
        ))}
        {typing && (
          <div className="msg assistant">
            <div className="msg-meta">助手 · {now()}</div>
            <div className="msg-bubble typing">正在思考…</div>
          </div>
        )}
      </div>

      <form onSubmit={(e) => { e.preventDefault(); send() }}
        className="px-6 py-4 border-t border-white/10 flex gap-3 items-end">
        <textarea
          value={input}
          onChange={(e) => setInput(e.target.value)}
          onKeyDown={onKeyDown}
          rows={1}
          placeholder="输入消息，Enter 发送，Shift+Enter 换行；/help 查看命令"
          className="flex-1 resize-none rounded-xl bg-white/10 text-slate-100 placeholder-slate-500 px-4 py-2.5 text-sm outline-none focus:ring-2 focus:ring-indigo-500/60"
        />
        <button type="submit" disabled={!input.trim() || typing}
          className="px-5 py-2.5 rounded-xl bg-indigo-500 text-white text-sm font-semibold hover:bg-indigo-400 transition-colors disabled:opacity-40 disabled:cursor-not-allowed">
          发送
        </button>
      </form>
    </div>
  )
}

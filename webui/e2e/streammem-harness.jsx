// streammem-harness.jsx —— 流式增量的**内存**测量页（真 reducer + 真渲染）
// 🔴 版本无关（不 import lib/chunkText：修复前没这模块）⇒ textOf 本地兜底 ⇒ 同一份能跑新旧两棵树。
import React, { useReducer } from 'react'
import { createRoot } from 'react-dom/client'
import { sessionReducer, initialSessionState } from '../src/lib/sessions'
import ConvTimeline from '../src/components/shared/ConvTimeline'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

// 目的：同一份 harness 能在「修复前 / 修复后」两棵树上跑 ⇒ 才是真 A/B。
// 用法：window.__dispatch(action) 派真 reducer；window.__readText(v) 读文本。
const SID = 's1'

// 读文本：普通字符串原样；分块（{__chunkText:true, chunks:[...]}）join 起来。
function readText(v) {
  if (typeof v === 'string') return v
  if (v && v.__chunkText && Array.isArray(v.chunks)) return v.chunks.join('')
  return ''
}

function Harness() {
  const [state, dispatch] = useReducer(sessionReducer, initialSessionState)
  window.__dispatch = dispatch
  window.__state = state
  window.__readText = readText
  const s = state.sessions[SID]
  const messages = s ? s.messages : []
  return (
    <div className="z-shell" data-theme="dark" data-layout="studio">
      <div className="z-body">
        <div className="main">
          <div className="col">
            <ConvTimeline messages={messages} cards={new Map()} />
          </div>
        </div>
      </div>
    </div>
  )
}

createRoot(document.getElementById('root')).render(<Harness />)

// streamdelta-harness.jsx —— 流式增量落到**真组件**上的真 DOM 挂载页
// 用真 reducer（lib/sessions.js）+ 真对话渲染（components/shared/ConvTimeline.jsx）。
import React, { useReducer } from 'react'
import { createRoot } from 'react-dom/client'
import { sessionReducer, initialSessionState } from '../src/lib/sessions'
import { textOf } from '../src/lib/chunkText'
import ConvTimeline from '../src/components/shared/ConvTimeline'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

const SID = 's1'

function Harness() {
  const [state, dispatch] = useReducer(sessionReducer, initialSessionState)
  window.__dispatch = dispatch
  window.__state = state
  window.__textOf = textOf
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

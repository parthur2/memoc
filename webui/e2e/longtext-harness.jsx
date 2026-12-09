// longtext-harness.jsx —— 长文本「按页展开」的真 DOM 挂载页（思考块 / 工具调用块 / 工具输出三路）
// 挂**真组件** ConvTimeline 与 LongText（不复制渲染逻辑）；文本长度对齐真实事故量级。
import React from 'react'
import { createRoot } from 'react-dom/client'
import ConvTimeline from '../src/components/shared/ConvTimeline'
import LongText from '../src/components/shared/LongText'
import { TOOL_OPEN, TOOL_CLOSE } from '../src/lib/toolCallText'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

// 超长思考（真实事故里单条 reasoning 达 137KB ⇒ 这里给 8.8 万字符量级）。
export const LONG_THINK = '推理片段0123456789\n'.repeat(8000)
// 超长工具调用原文（协议 XML 段）。
export const LONG_TOOL = TOOL_OPEN + '<function=file_read>\n' + 'x'.repeat(60000) +
  '\n</function>\n' + TOOL_CLOSE
// 超长工具输出（直接走 LongText）。
export const LONG_OUT = '输出行0123456789\n'.repeat(6000)

const messages = [
  {
    id: 'm1',
    role: 'assistant',
    time: '12:00',
    rounds: [
      { round: 1, text: '正文第一行\n' + LONG_TOOL, reasoning: LONG_THINK, live: false, tools: [] },
    ],
  },
]

function Harness() {
  return (
    <div className="z-shell" data-theme="dark" data-layout="studio">
      <div className="z-body">
        <div className="main">
          <div className="col">
            <ConvTimeline messages={messages} cards={new Map()} />
            <div className="lt-direct">
              <LongText text={LONG_OUT} className="lt-direct-txt" />
            </div>
          </div>
        </div>
      </div>
    </div>
  )
}

createRoot(document.getElementById('root')).render(<Harness />)

// 把三份文本的真实长度给测试用（测试不必把构造抄一遍 —— 抄一遍就会漂）。
window.__lt = { think: LONG_THINK.length, tool: LONG_TOOL.length, out: LONG_OUT.length }

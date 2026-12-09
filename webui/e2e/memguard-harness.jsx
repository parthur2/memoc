// memguard-harness.jsx —— 内存高水位**降级**的真 DOM 挂载页（思考块 / 长文本 / 轮次窗口三路）
// 挂**真组件** ConvTimeline 与 LongText（不复制渲染逻辑）；轮次数取 20（> 常态窗口 12）。
import React from 'react'
import { createRoot } from 'react-dom/client'
import ConvTimeline from '../src/components/shared/ConvTimeline'
import LongText from '../src/components/shared/LongText'
import { installMemGuard } from '../src/lib/memGuard'
import { subscribeToast } from '../src/lib/toast'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

// 超长思考（真实事故里单条 reasoning 达 137KB ⇒ 这里给 8.8 万字符量级）。
export const LONG_THINK = '推理片段0123456789\n'.repeat(8000)
// 超长工具输出（直接走 LongText）。
export const LONG_OUT = '输出行0123456789\n'.repeat(6000)
// 轮次数（常态窗口 12 ⇒ 藏 8 轮；降级窗口 3 ⇒ 藏 17 轮）。
export const ROUND_COUNT = 20

const rounds = Array.from({ length: ROUND_COUNT }, (_, i) => ({
  round: i + 1,
  text: `正文第${i + 1}轮\n`,
  // 长思考挂在**最后一轮**（前 12 轮之外的轮次默认不渲染 ⇒ 挂前面测不到）。
  reasoning: i === ROUND_COUNT - 1 ? LONG_THINK : '',
  live: false,
  tools: [],
}))

const messages = [{ id: 'm1', role: 'assistant', time: '12:00', rounds }]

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

// 🔴 装接入口的位置必须与真程序一致（真程序在 main.jsx 里、render 之前装）。
installMemGuard()

createRoot(document.getElementById('root')).render(<Harness />)

// 收提示（真程序里提示只落库不显示 ⇒ 这里直接订阅消息，测「发没发」）。
window.__toasts = []
subscribeToast((m) => window.__toasts.push(String(m)))

// 把真实长度给测试用（测试不必把构造抄一遍 —— 抄一遍就会漂）。
window.__mg = { think: LONG_THINK.length, out: LONG_OUT.length, rounds: ROUND_COUNT }
